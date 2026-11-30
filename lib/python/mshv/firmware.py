# SPDX-License-Identifier: Apache-2.0
"""Prepare pinned public MSVM firmware for OpenVMM."""

import argparse
from http.client import HTTPException
from pathlib import Path
import tarfile

from rig import boot


def fetch(output):
    return boot.openvmm_firmware(output)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True,
                        help="Directory containing the firmware archive and MSVM.fd")
    args = parser.parse_args(argv)
    try:
        firmware = fetch(args.output)
    except (OSError, RuntimeError, ValueError, KeyError, tarfile.TarError, HTTPException) as error:
        parser.exit(2, f"OpenVMM firmware preparation failed: {error}\n")
    print(f"OpenVMM firmware: {firmware}")


if __name__ == "__main__":
    main()
