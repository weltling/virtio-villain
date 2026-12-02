# SPDX-License-Identifier: Apache-2.0
"""Fetch and extract pinned Azure Linux boot components without installation."""

import argparse
from http.client import HTTPException
from pathlib import Path
import shutil
import subprocess
from rig import packages
from rig.artifacts import sha256  # noqa: F401
from rig.formats import validate_pe
from .boot import ESP_COMPONENTS

PACKAGE_URL = "https://packages.microsoft.com/azurelinux/3.0/prod/"
PACKAGES = {
    "base/x86_64/Packages/s/shim-15.8-6.azl3.x86_64.rpm":
        "192f18a34eb5be85d6cbba278824e2fbaf7e3af8df3d40c56a24df7256eb5205",
    "base/x86_64/Packages/g/grub2-efi-binary-2.06-27.azl3.x86_64.rpm":
        "c47d6e5becf63971609dd198035f8bc30fac9271d3a0367d01380b466601303d",
    "base/x86_64/Packages/h/hvloader-1.0.1-5.azl3.x86_64.rpm":
        "5363ff63b0774db99fa8ddf1a5ab4f5387fbe628e6f23a8ba713d104748e7400",
    "ms-non-oss/x86_64/Packages/m/mshv-26100.9444.2609032029.1-1.azl3.x86_64.rpm":
        "95a95671546fc29488ffd8b61c00d9869928ceca25005f5c1ca3beaaf83d9385",
    "ms-non-oss/x86_64/Packages/m/"
    "mshv-bootloader-lx-26100.9444.2609032029.1-1.azl3.x86_64.rpm":
        "cf75cc2633df5d35484ea75aacea7d308a1b18f4064c0e159d99e0e20c48df63",
}
FILES = (
    *ESP_COMPONENTS.values(),
    "licenses/hvloader/LICENSE",
    "licenses/mshv/EULA.txt",
    "licenses/mshv-bootloader-lx/EULA.txt",
)


def download(name, expected, cache, *, url=None):
    return packages.download(
        name, expected, cache, url=PACKAGE_URL + name if url is None else url)


def _populate(root):
    prepared = root / "boot/efi"
    for name in ESP_COMPONENTS.values():
        path = prepared / name
        with path.open("rb") as stream:
            validate_pe(stream, path.stat().st_size)
    shutil.copytree(root / "usr/share/licenses", prepared / "licenses")
    return prepared


def fetch(output):
    return packages.prepare(
        output, "esp", PACKAGES, FILES, download=download, populate=_populate,
        required=ESP_COMPONENTS.values(), cache_name="rpms")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True,
                        help="Directory containing cached RPMs and extracted ESP files")
    args = parser.parse_args(argv)
    print("MSHV use requires an active Microsoft Azure agreement. Review the package EULAs.",
          flush=True)
    try:
        esp = fetch(args.output)
    except (OSError, RuntimeError, ValueError, HTTPException, subprocess.SubprocessError) as error:
        parser.exit(2, f"Boot component preparation failed: {error}\n")
    print(f"Boot components: {esp}")


if __name__ == "__main__":
    main()
