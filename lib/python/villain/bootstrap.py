# SPDX-License-Identifier: Apache-2.0
"""Resolve, provision and verify the Rig revision pinned in suite.toml.

This module and the package __init__.py and __main__.py never import rig,
because they run before it is provisioned. RIG_DIR
selects a developer checkout that is used as it is and never modified.
Without it a release uses the rig directory it embeds, and a Git checkout
uses the pinned revision from .deps/rig/REVISION. Only the
deps action fetches. It fetches the declared revision alone and publishes
a verified checkout atomically, so concurrent builds never see a partial
one. clean and clean-deps work without Rig.
"""

import fcntl
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
CONFIG = ROOT / "suite.toml"
CACHE = ROOT / ".deps" / "rig"
EMBEDDED = ROOT / "rig"


class Unavailable(RuntimeError):
    """Rig cannot be used. The message names the input and the remedy."""


def pin():
    """Return the repository and revision of the [core] table in suite.toml."""
    try:
        import tomllib
    except ImportError:
        raise Unavailable(f"Reading {CONFIG} requires Python 3.11 or newer") from None
    try:
        with CONFIG.open("rb") as stream:
            core = tomllib.load(stream)["core"]
        name, repository, revision = core["name"], core["repository"], core["revision"]
    except (OSError, tomllib.TOMLDecodeError, KeyError, TypeError) as error:
        raise Unavailable(f"Invalid [core] dependency in {CONFIG}: {error}") from None
    if name != "rig" or not isinstance(repository, str) or not repository:
        raise Unavailable(f"{CONFIG} must declare the rig core and its repository")
    if not isinstance(revision, str) or not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise Unavailable(f"The rig revision in {CONFIG} must be a full commit ID")
    return repository, revision


def _git(*arguments, cwd):
    result = subprocess.run(["git", *arguments], cwd=cwd, capture_output=True, text=True,
                            check=False, env={**os.environ, "GIT_TERMINAL_PROMPT": "0"})
    if result.returncode:
        raise Unavailable(f"git {' '.join(arguments)} failed: {result.stderr.strip()}")
    return result.stdout.strip()


def _package(path):
    if not (path / "lib/python/rig/__init__.py").is_file():
        raise Unavailable(f"{path} does not contain the rig package")
    return path


def verify(path, revision):
    """Return path when it is a checkout of revision without tracked changes."""
    remedy = "Run make clean-deps and make deps."
    if not (path / ".git").is_dir():
        raise Unavailable(f"{path} is not a Git checkout. {remedy}")
    head = _git("rev-parse", "--verify", "HEAD^{commit}", cwd=path)
    if head != revision:
        raise Unavailable(f"{path} holds rig {head} instead of {revision}. {remedy}")
    if _git("status", "--porcelain", "--untracked-files=no", cwd=path):
        raise Unavailable(f"{path} has modified files. {remedy}")
    return _package(path)


def embedded(revision):
    """Return the rig a release embeds, or None outside a release."""
    if not EMBEDDED.exists():
        return None
    try:
        stamp = (EMBEDDED / "REVISION").read_text().strip()
    except OSError:
        stamp = "missing"
    if stamp != revision:
        raise Unavailable(f"{EMBEDDED} holds rig {stamp} instead of {revision}. "
                          "Unpack the release again.")
    return _package(EMBEDDED)


def override(value=None):
    """Return the RIG_DIR checkout, relative paths resolving from the suite root."""
    value = os.environ.get("RIG_DIR", "") if value is None else value
    return _package((ROOT / value).resolve()) if value.strip() else None


def resolve(value=None):
    """Return the rig directory without fetching anything."""
    path = override(value)
    if path is not None:
        return path
    _, revision = pin()
    path = embedded(revision)
    if path is not None:
        return path
    path = CACHE / revision
    if not path.exists():
        raise Unavailable(
            f"rig {revision} is not provisioned in {path}. Run make deps or set RIG_DIR "
            "to a rig checkout.")
    return verify(path, revision)


def provision(offline=False):
    """Validate the pinned revision and fetch it first unless offline."""
    repository, revision = pin()
    path = embedded(revision)
    if path is not None:
        return path
    path = CACHE / revision
    if offline:
        if not path.exists():
            raise Unavailable(f"rig {revision} is not provisioned in {path} and "
                              "OFFLINE is set. Run make deps with network access.")
        return verify(path, revision)
    CACHE.mkdir(parents=True, exist_ok=True)
    with open(CACHE / ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if path.exists():
            return verify(path, revision)
        for stale in CACHE.glob(".partial-*"):
            shutil.rmtree(stale, ignore_errors=True)
        print(f"Fetching rig {revision} from {repository}", file=sys.stderr)
        staging = Path(tempfile.mkdtemp(prefix=".partial-", dir=CACHE))
        try:
            _git("init", "-q", cwd=staging)
            _git("remote", "add", "origin", repository, cwd=staging)
            _git("fetch", "-q", "--depth", "1", "origin", revision, cwd=staging)
            _git("-c", "advice.detachedHead=false", "checkout", "-q", revision, cwd=staging)
            verify(staging, revision)
            staging.rename(path)
        except Unavailable as error:
            raise Unavailable(
                f"Cannot provision rig {revision} from {repository}: {error}") from None
        finally:
            shutil.rmtree(staging, ignore_errors=True)
    return path


def clean(outputs):
    """Remove generated outputs inside the suite without touching sources.

    The suite root, its parents, Git checkouts, tracked files, the managed
    dependency cache, an embedded rig and a RIG_DIR checkout are refused.
    """
    protected = {ROOT, Path.home().resolve(), CACHE.parent.resolve(), EMBEDDED}
    try:
        developer = override()
    except Unavailable:
        developer = None
    if developer is not None:
        protected.add(developer)
    paths = []
    for output in outputs:
        output = ROOT / output
        path = Path(os.path.abspath(output.parent.resolve() / output.name))
        if (ROOT not in path.parents
                or any(path == entry or path in entry.parents for entry in protected)
                or ".git" in path.parts):
            raise ValueError(f"Refusing to clean protected path: {path}")
        if not path.is_symlink() and (path / ".git").exists():
            raise ValueError(f"Refusing to clean a Git checkout: {path}")
        paths.append(path)
    sources = []
    if (ROOT / ".git").exists():
        tracked = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z"], check=True,
                                 stdout=subprocess.PIPE, text=True).stdout
        sources = [ROOT / name for name in tracked.split("\0") if name]
    for path in paths:
        if any(path == source or path in source.parents for source in sources):
            raise ValueError(f"Refusing to clean tracked sources: {path}")
    for path in paths:
        if path.is_symlink():
            path.unlink()
        elif path.is_dir():
            shutil.rmtree(path)
        elif path.exists():
            path.unlink()


def clean_deps():
    """Remove the managed cache. A RIG_DIR checkout is never touched."""
    if CACHE.is_symlink():
        CACHE.unlink()
    elif CACHE.exists():
        shutil.rmtree(CACHE)
    try:
        CACHE.parent.rmdir()
    except OSError:
        pass


def load():
    """Put the resolved rig on the import path and import it."""
    path = resolve()
    sys.path.insert(0, str(path / "lib/python"))
    import rig
    if Path(rig.__file__).resolve().parent != path / "lib/python/rig":
        raise Unavailable(f"Imported rig from {rig.__file__} instead of {path}")
    return rig


def execute(mode, argv):
    """Run a suite mode through rig, reporting a missing rig as status 2."""
    try:
        load()
        from rig import suite
    except (ImportError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return suite.main(ROOT, mode, argv, override=override())
