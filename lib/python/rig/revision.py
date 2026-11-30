# SPDX-License-Identifier: Apache-2.0
"""Identify checkouts and compare the Rig in use with the one a build used."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
RECORD = "rig-revision.json"
STAMP = "REVISION"


def _git(root, *arguments):
    result = subprocess.run(["git", "-C", str(root), *arguments], capture_output=True,
                            text=True, check=False)
    return result.stdout.strip() if result.returncode == 0 else None


def identify(root):
    """Return the commit, the tracked file state and the path of a checkout.

    A tree exported without Git, such as a release, names its commit in a
    REVISION file. commit is "unknown" when neither identifies the tree.
    """
    root = Path(root)
    commit = _git(root, "rev-parse", "--verify", "HEAD^{commit}") \
        if (root / ".git").exists() else None
    if commit is None:
        try:
            stamp = (root / STAMP).read_text().strip()
        except OSError:
            stamp = ""
        if re.fullmatch(r"[0-9a-f]{40}", stamp):
            return {"commit": stamp, "dirty": False, "path": str(root)}
        return {"commit": "unknown", "dirty": None, "path": str(root)}
    status = _git(root, "status", "--porcelain", "--untracked-files=no")
    return {"commit": commit, "dirty": bool(status) if status is not None else None,
            "path": str(root)}


def current():
    """Return the identity of this Rig checkout."""
    return identify(ROOT)


def describe(revision):
    if revision["commit"] == "unknown":
        return f"unknown revision at {revision['path']}"
    return revision["commit"] + (" with local changes" if revision["dirty"] else "")


def record(directory):
    """Write the current revision next to the built guest, keeping an unchanged file."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / RECORD
    text = json.dumps(current(), indent=2) + "\n"
    try:
        if path.read_text() == text:
            return path
    except FileNotFoundError:
        pass
    with tempfile.NamedTemporaryFile("w", dir=directory, prefix=f".{RECORD}.",
                                     delete=False) as stream:
        stream.write(text)
    os.replace(stream.name, path)
    return path


def check(directory):
    """Raise RuntimeError when the build in directory used another Rig revision.

    Returns the current revision. A build without a record is accepted
    because artifacts from elsewhere carry none.
    """
    revision = current()
    try:
        built = json.loads((Path(directory) / RECORD).read_text())
    except FileNotFoundError:
        return revision
    except (OSError, ValueError) as error:
        raise RuntimeError(f"Unreadable Rig build record in {directory}: {error}") from error
    same = (built.get("commit") == revision["commit"]
            and (revision["commit"] != "unknown" or built.get("path") == revision["path"]))
    if not same:
        raise RuntimeError(
            f"The build in {directory} used Rig {describe(built)} but this run uses Rig "
            f"{describe(revision)}. Rebuild with make or select the Rig the build used.")
    return revision


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("record", "check", "show"))
    parser.add_argument("directory", nargs="?", type=Path)
    args = parser.parse_args(argv)
    if args.action == "show":
        print(json.dumps(current(), indent=2))
        return 0
    if args.directory is None:
        parser.error(f"{args.action} requires the build directory")
    try:
        if args.action == "record":
            record(args.directory)
        else:
            check(args.directory)
    except (OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
