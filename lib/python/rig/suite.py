# SPDX-License-Identifier: Apache-2.0
"""Discover and dispatch the suites in this repository."""

from dataclasses import dataclass
import importlib
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
MODES = ("run", "fuzz", "perf", "kernel")


@dataclass(frozen=True)
class Context:
    root: Path
    name: str
    mode: str

    @property
    def target(self):
        return (self.root / os.environ.get("TARGET", "target") / self.name).resolve()


def discover(mode):
    """Return mode handlers from packages immediately under lib/python."""
    handlers = {}
    for package in sorted((ROOT / "lib/python").iterdir()):
        if (package.name == "rig" or not package.name.isidentifier()
                or not (package / "__init__.py").is_file()
                or not (package / "suite.py").is_file()):
            continue
        handler = getattr(importlib.import_module(f"{package.name}.suite"), mode, None)
        if callable(handler):
            handlers[package.name] = handler
    return handlers


def main(mode, argv):
    """Dispatch an entry point with its full argument list."""
    argv = list(argv)
    try:
        if mode not in MODES:
            raise RuntimeError(f"Unknown mode: {mode}")
        handlers = discover(mode)
        if not argv or argv[0].startswith("-") or argv[0] not in handlers:
            stream = sys.stdout if argv and argv[0] in ("-h", "--help") else sys.stderr
            print(f"Usage: {Path(sys.argv[0]).name} SUITE [arguments]", file=stream)
            print(f"Suites for {mode}: {', '.join(handlers) or 'none'}", file=stream)
            return 0 if argv and argv[0] in ("-h", "--help") else 2
        name = argv[0]
        package = importlib.import_module(name)
        if not all(isinstance(getattr(package, key, None), str)
                   and getattr(package, key) for key in ("TAG", "PROTOCOL_PREFIX")):
            raise RuntimeError(f"Suite {name} must define TAG and PROTOCOL_PREFIX")
    except (ImportError, OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    # Usage lines and help derive the program name from argv[0].
    sys.argv[0] = f"{Path(sys.argv[0]).name} {name}"
    return handlers[name](Context(ROOT, name, mode), argv[1:])
