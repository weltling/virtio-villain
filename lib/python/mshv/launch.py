# SPDX-License-Identifier: Apache-2.0
"""Prepare one appliance boot in the process supervised by Rig."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]

if __name__ == "__main__":
    sys.path[:0] = [sys.argv[1], str(ROOT / "lib/python")]
    from mshv.suite import create
    from rig.appliance import execute_main
    sys.exit(execute_main(create(), sys.argv[2:]))
