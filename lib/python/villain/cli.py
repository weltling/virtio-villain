# SPDX-License-Identifier: Apache-2.0
"""Virtio Villain banner shown by the runner entry points."""

from pathlib import Path
import subprocess
import sys

INIT_BINARY = str(Path(__file__).resolve().parents[3] / "target/init")


def print_banner(f=sys.stderr, init_binary=INIT_BINARY):
    """Emit the virtio-villain banner. Sourced from target/init
    --banner when available so the artwork lives in one place."""
    try:
        out = subprocess.check_output([init_binary, "--banner"],
                                      stderr=subprocess.DEVNULL)
        f.write(out.decode())
        f.flush()
    except (FileNotFoundError, OSError, subprocess.CalledProcessError):
        pass
