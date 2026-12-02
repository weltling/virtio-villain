# SPDX-License-Identifier: Apache-2.0
"""Virt Villain banner shown by the Virtio runner entry points."""

from pathlib import Path
from virtio import output_directory

import subprocess
import sys

INIT_BINARY = str(output_directory(Path(__file__).resolve().parents[3]) / "init")


def print_banner(f=sys.stderr, init_binary=INIT_BINARY):
    """Emit the Virt Villain banner from the guest binary when available."""
    try:
        out = subprocess.check_output([init_binary, "--banner"],
                                      stderr=subprocess.DEVNULL)
        f.write(out.decode())
        f.flush()
    except (FileNotFoundError, OSError, subprocess.CalledProcessError):
        pass
