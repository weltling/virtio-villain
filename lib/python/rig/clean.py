# SPDX-License-Identifier: Apache-2.0
"""Remove generated paths without touching repository sources."""

import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]


def clean(outputs):
    paths = []
    for output in outputs:
        output = ROOT / output
        path = Path(os.path.abspath(output.parent.resolve() / output.name))
        if ROOT not in path.parents or ".git" in path.parts:
            raise ValueError(f"Refusing to clean protected path: {path}")
        if not path.is_symlink() and (path / ".git").exists():
            raise ValueError(f"Refusing to clean a Git checkout: {path}")
        paths.append(path)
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


def main(argv):
    try:
        clean(argv)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
