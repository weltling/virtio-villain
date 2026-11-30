# SPDX-License-Identifier: Apache-2.0
"""The contract between rig and a suite.

A suite declares its identity, its module and its modes in suite.toml at
its root. The suite bootstrap passes the absolute suite root and the mode.
rig validates the suite and calls the module function named after the
mode.
"""

from dataclasses import dataclass
import importlib
import os
from pathlib import Path
import re
import sys

from rig import revision

FILE = "suite.toml"
SCHEMA_VERSION = 1
LAYOUT = ("suite.toml", "run", "Makefile", "include", "lib", "lib/python", "bin", "tests",
          "kernel", "selftest")
PACKAGE = ("__init__.py", "bootstrap.py", "__main__.py")


@dataclass(frozen=True)
class Suite:
    root: Path
    id: str
    module: str
    modes: tuple
    core: dict

    @property
    def target(self):
        """The build output directory, TARGET relative to the root by default."""
        return (self.root / os.environ.get("TARGET", "target")).resolve()


@dataclass(frozen=True)
class Context:
    """What a mode function receives besides its command line."""

    suite: Suite
    mode: str
    rig: dict
    revision: dict
    override: Path = None


def _check_keys(table, allowed, where, path):
    unknown = sorted(set(table) - set(allowed))
    if unknown:
        raise RuntimeError(f"{path} has unknown entries in {where}: {', '.join(unknown)}")


def _table(data, key, allowed, path):
    table = data.get(key)
    if not isinstance(table, dict):
        raise RuntimeError(f"{path} needs a [{key}] table")
    _check_keys(table, allowed, f"[{key}]", path)
    return table


def parse(data, root, path):
    """Validate decoded suite.toml data. Unknown entries are errors."""
    _check_keys(data, ("schema_version", "core", "suite"), "the top level", path)
    if data.get("schema_version") != SCHEMA_VERSION:
        raise RuntimeError(f"{path} must set schema_version = {SCHEMA_VERSION}")
    core = _table(data, "core", ("name", "repository", "revision"), path)
    if core.get("name") != "rig" or not isinstance(core.get("repository"), str) \
            or not re.fullmatch(r"[0-9a-f]{40}", str(core.get("revision"))):
        raise RuntimeError(f"{path} must pin the rig core by repository and full revision")
    suite = _table(data, "suite", ("id", "module", "modes"), path)
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]*", str(suite.get("id"))):
        raise RuntimeError(f"{path} has an invalid suite id")
    if not re.fullmatch(r"[A-Za-z_]\w*(\.[A-Za-z_]\w*)*", str(suite.get("module"))):
        raise RuntimeError(f"{path} has an invalid suite module name")
    modes = suite.get("modes")
    if not isinstance(modes, list) or not modes or len(set(modes)) != len(modes) \
            or not all(isinstance(mode, str) and re.fullmatch(r"[a-z]+", mode)
                       for mode in modes):
        raise RuntimeError(f"{path} must list the suite modes")
    return Suite(Path(root), suite["id"], suite["module"], tuple(modes), dict(core))


def load(root):
    """Read and validate suite.toml in the absolute suite root."""
    try:
        import tomllib
    except ImportError:
        raise RuntimeError(f"Reading {FILE} requires Python 3.11 or newer") from None
    root = Path(root)
    if not root.is_absolute():
        raise RuntimeError(f"The suite root must be absolute: {root}")
    path = root / FILE
    try:
        with path.open("rb") as stream:
            data = tomllib.load(stream)
    except FileNotFoundError:
        raise RuntimeError(f"Missing {path}") from None
    except tomllib.TOMLDecodeError as error:
        raise RuntimeError(f"Invalid TOML in {path}: {error}") from None
    return parse(data, root, path)


def conformance(root):
    """Return the ways a suite departs from the shared repository layout."""
    root = Path(root)
    problems = [f"missing {name}" for name in LAYOUT if not (root / name).exists()]
    try:
        suite = load(root)
    except RuntimeError as error:
        return [*problems, str(error)]
    package = root / "lib/python" / suite.module.split(".")[0]
    problems += [f"missing {path.relative_to(root)}" for path in
                 (package / name for name in PACKAGE) if not path.is_file()]
    if "run" not in suite.modes:
        problems.append("the modes must include run")
    for mode in suite.modes:
        entry = root / ("run" if mode == "run" else f"run-{mode}")
        if not entry.is_file():
            problems.append(f"missing {entry.name}")
        elif not os.access(entry, os.X_OK):
            problems.append(f"{entry.name} is not executable")
    return problems


def prepare(root, mode, override=None):
    """Validate the suite and the mode and return the mode context.

    A build in target that recorded another rig revision is reported.
    Launches refuse such a build themselves.
    """
    suite = load(root)
    if mode not in suite.modes:
        raise RuntimeError(f"Suite {suite.id} has no {mode} mode. Modes: "
                           f"{', '.join(suite.modes)}")
    try:
        rig = revision.check(suite.target)
    except RuntimeError as error:
        print(f"warning: {error}", file=sys.stderr)
        rig = revision.current()
    if override is not None:
        print(f"Using rig override {override} at {revision.describe(rig)}", file=sys.stderr)
    elif rig["commit"] != suite.core["revision"]:
        raise RuntimeError(f"rig {revision.describe(rig)} is not the pinned revision "
                           f"{suite.core['revision']}. Run make deps.")
    return Context(suite, mode, rig, revision.identify(suite.root), override)


def main(root, mode, argv, override=None):
    """Run a suite mode and return its exit status. Setup failures return 2."""
    try:
        context = prepare(root, mode, override)
        handler = getattr(importlib.import_module(context.suite.module), mode, None)
        if not callable(handler):
            raise RuntimeError(f"Module {context.suite.module} does not implement {mode}")
    except (ImportError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return handler(context, list(argv))
