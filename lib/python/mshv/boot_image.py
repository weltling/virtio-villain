# SPDX-License-Identifier: Apache-2.0
"""Hyper-V boot policy on the shared Rig UEFI disk boot."""

import argparse
from pathlib import Path
import subprocess

from rig import appliance, boot
from rig.formats import validate_pe
from . import TAG

ROOT = Path(__file__).resolve().parents[3]
FIRMWARE = boot.CLOUD_HYPERVISOR_FIRMWARE
FIRMWARE_CACHE = Path("target/virtio-villain/firmware")
IMAGE_TOOLS = boot.IMAGE_TOOLS
LABEL = "MSHVBOOT"
TITLE = "MSHV nested Hyper-V appliance"
ESP_COMPONENTS = {
    "EFI/BOOT/BOOTX64.EFI": "EFI/BOOT/bootx64.efi",
    "EFI/BOOT/grubx64.efi": "EFI/BOOT/grubx64.efi",
    "EFI/BOOT/mmx64.efi": "EFI/BOOT/mmx64.efi",
    "HvLoader.efi": "HvLoader.efi",
    "lxhvloader.dll": "lxhvloader.dll",
    "Windows/System32/hvix64.exe": "Windows/System32/hvix64.exe",
    "Windows/System32/hvax64.exe": "Windows/System32/hvax64.exe",
    "Windows/System32/kdstub.dll": "Windows/System32/kdstub.dll",
}
SHARED_CMDLINE = (
    "console=ttyS0,115200 rdinit=/init panic=-1 loglevel=3 "
    f"{appliance.host_shutdown_option(TAG)} {appliance.smbios_selection_option(TAG)}")
# Boot progress uses the diagnostic tag so it never resembles a protocol record.
BOOT = f"{TAG}-boot"
BEFORE_LINUX = f"  echo {BOOT}-grub\n"
AFTER_LINUX = f"  echo {BOOT}-linux\n"
# Start Hyper-V through HvLoader, which returns to GRUB to boot Linux as the root partition.
HYPERV_CHAINLOAD = (
    "  search --no-floppy --set=root --file /HvLoader.efi\n"
    "  if chainloader /HvLoader.efi lxhvloader.dll "
    r"MSHV_ROOT=\\Windows MSHV_ENABLE=TRUE MSHV_SCHEDULER_TYPE=ROOT "
    "MSHV_X2APIC_POLICY=ENABLE "
    "MSHV_LOAD_OPTION=INCLUDETRACEMETADATA=1 MSHV_FORCE_NESTED=TRUE; then\n"
    "    if boot; then\n"
    f"      echo {BOOT}-hyperv-loader-success\n"
    "    else\n"
    f"      echo {BOOT}-error hyper-v-loader\n"
    "      halt\n"
    "    fi\n"
    "  else\n"
    f"    echo {BOOT}-error chainloader\n"
    "    halt\n"
    "  fi\n"
    f"  echo {BOOT}-hyperv-returned\n"
)


def _files(esp):
    return {name: esp / source for name, source in ESP_COMPONENTS.items()}


def _checks(esp):
    return [("x86-64 PE/COFF boot component", esp / name, validate_pe)
            for name in ESP_COMPONENTS.values()]


def grub_config(cmdline):
    return boot.grub_config(cmdline, title=TITLE, before_linux=BEFORE_LINUX + HYPERV_CHAINLOAD,
                            after_linux=AFTER_LINUX)


def validate_boot_inputs(kernel, initramfs, esp, firmware=FIRMWARE):
    boot.validate_inputs(kernel, initramfs, firmware, _checks(esp))


def resolve_firmware(firmware=None, *, offline=False):
    return boot.cloud_hypervisor_firmware(
        firmware, cache=ROOT / FIRMWARE_CACHE, offline=offline, installed=FIRMWARE)


def build_image(output, kernel, initramfs, cmdline, esp, firmware=FIRMWARE):
    return boot.build_image(
        output, kernel, initramfs, cmdline, firmware, files=_files(esp), label=LABEL,
        title=TITLE, before_linux=BEFORE_LINUX + HYPERV_CHAINLOAD,
        after_linux=AFTER_LINUX, checks=_checks(esp))


def prepare_image(cache, kernel, initramfs, esp, firmware):
    return boot.prepare_image(
        cache, kernel, initramfs, firmware, SHARED_CMDLINE, files=_files(esp), label=LABEL,
        title=TITLE, before_linux=BEFORE_LINUX + HYPERV_CHAINLOAD,
        after_linux=AFTER_LINUX, checks=_checks(esp))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True,
                        help="New output directory containing boot.img and firmware.fd")
    parser.add_argument("--kernel", type=Path, help="Override the recorded kernel image")
    parser.add_argument("--initramfs", type=Path, help="Override the suite initramfs")
    parser.add_argument("--build-dir", type=Path,
                        help="Suite output root containing the selected build artifacts")
    parser.add_argument("--cmdline", default=(
        "console=ttyS0,115200 rdinit=/init panic=-1 loglevel=7 "
        f"no5lvl intel_iommu=off amd_iommu=off {TAG}.run=image-probe {TAG}.tests=ML0001"))
    parser.add_argument("--esp", type=Path, required=True,
                        help="Directory containing extracted boot components")
    parser.add_argument("--firmware", type=Path,
                        help=f"Local firmware override (otherwise prefer {FIRMWARE})")
    parser.add_argument("--offline", action="store_true",
                        help="Use installed or cached firmware without network access")
    args = parser.parse_args()
    try:
        if args.kernel is None or args.initramfs is None:
            from mshv.build import create_build

            context = create_build(ROOT).context(args.build_dir)
            if args.kernel is None:
                args.kernel = context.kernel_image
                if args.kernel is None:
                    raise RuntimeError(
                        "No recorded kernel build result. Run make kernel "
                        "or select an existing image with --kernel PATH.")
            if args.initramfs is None:
                args.initramfs = context.initramfs
        firmware = resolve_firmware(args.firmware, offline=args.offline)
        disk = build_image(args.output.resolve(), args.kernel.resolve(),
                           args.initramfs.resolve(), args.cmdline,
                           args.esp.resolve(), firmware)
    except (OSError, RuntimeError, ValueError, ImportError, subprocess.SubprocessError) as error:
        parser.exit(2, f"Image construction failed: {error}\n")
    print(f"Guest boot disk: {disk}")
    print(f"Firmware: {disk.parent / 'firmware.fd'}")


if __name__ == "__main__":
    main()
