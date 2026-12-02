# SPDX-License-Identifier: Apache-2.0
"""Shared source selection for compilation and test discovery."""

import argparse
from pathlib import Path


def test_sources(root):
    return sorted(root.glob("tests/mshv/*/*.c"))


def build_sources(root):
    return [*(root / name for name in (
        "bin/mshv/mshv.c", "lib/mshv/appliance.c", "lib/mshv/lifecycle.c", "lib/mshv/registers.c",
        "lib/mshv/translation.c", "lib/rig/io.c")),
        *test_sources(root)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="Suite source directory")
    root = parser.parse_args().root
    print(" ".join(map(str, build_sources(root))))


if __name__ == "__main__":
    main()
