# SPDX-License-Identifier: Apache-2.0
"""Pack a committed suite with its pinned rig embedded into a tarball.

The tarball holds the suite HEAD under SUITE-VERSION/ and the pinned rig
in its rig directory. Both trees carry a REVISION file with their commit,
so an unpacked release builds and runs without Git, network access or
RIG_DIR. The rig in use must be the pinned revision without local
changes, and the suite work tree must be clean.
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

from rig import revision, suite as contract

EMBEDDED = "rig"


def _git(root, *arguments):
    result = subprocess.run(["git", "-C", str(root), *arguments], capture_output=True,
                            text=True, check=False)
    if result.returncode:
        raise RuntimeError(f"git {' '.join(arguments)} in {root} failed: "
                           f"{result.stderr.strip()}")
    return result.stdout.strip()


def _export(root, commit, destination):
    """Write the tree of commit in the Git checkout root into destination."""
    archive = subprocess.Popen(["git", "-C", str(root), "archive", "--format=tar", commit],
                               stdout=subprocess.PIPE)
    try:
        with tarfile.open(fileobj=archive.stdout, mode="r|") as stream:
            stream.extractall(destination, filter="data")
    finally:
        archive.stdout.close()
        if archive.wait():
            raise RuntimeError(f"git archive {commit} in {root} failed")
    (destination / revision.STAMP).write_text(commit + "\n")


def build(root, output):
    """Write the release tarball of the suite at root into output and return its path."""
    if os.environ.get("RIG_DIR", "").strip():
        raise RuntimeError("A release embeds the pinned rig. Unset RIG_DIR.")
    suite = contract.load(Path(root).resolve())
    if not (suite.root / ".git").exists():
        raise RuntimeError(f"{suite.root} is not a Git checkout")
    if _git(suite.root, "status", "--porcelain"):
        raise RuntimeError(f"{suite.root} has uncommitted changes. Commit or remove them.")
    rig = revision.current()
    pinned = suite.core["revision"]
    if rig["commit"] != pinned or rig["dirty"] is not False:
        raise RuntimeError(f"rig {revision.describe(rig)} is not the pinned revision {pinned}. "
                           "Run make deps.")
    head = _git(suite.root, "rev-parse", "HEAD")
    name = f"{suite.id}-{_git(suite.root, 'describe', '--tags', '--always')}"
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    tarball = output / f"{name}.tar.gz"
    with tempfile.TemporaryDirectory(dir=output, prefix=".release-") as staging:
        tree = Path(staging) / name
        tree.mkdir()
        _export(suite.root, head, tree)
        (tree / EMBEDDED).mkdir()
        _export(Path(rig["path"]), pinned, tree / EMBEDDED)
        partial = Path(staging) / tarball.name
        with tarfile.open(partial, "w:gz") as stream:
            stream.add(tree, arcname=name)
        os.replace(partial, tarball)
    return tarball


def main(argv=None):
    parser = argparse.ArgumentParser(prog="python3 -m rig.release", description=__doc__)
    parser.add_argument("root", type=Path, help="suite root")
    parser.add_argument("output", type=Path, help="directory for the tarball")
    args = parser.parse_args(argv)
    try:
        print(build(args.root, args.output))
    except (OSError, RuntimeError, tarfile.TarError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
