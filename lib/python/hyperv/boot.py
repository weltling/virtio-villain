# SPDX-License-Identifier: Apache-2.0
"""Hyper-V loader components and GRUB chainload policy."""

from rig.formats import validate_pe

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


def files(esp):
    return {name: esp / source for name, source in ESP_COMPONENTS.items()}


def checks(esp):
    return [("x86-64 PE/COFF boot component", esp / name, validate_pe)
            for name in ESP_COMPONENTS.values()]


def chainload(prefix):
    return (
        "  search --no-floppy --set=root --file /HvLoader.efi\n"
        "  if chainloader /HvLoader.efi lxhvloader.dll "
        r"MSHV_ROOT=\\Windows MSHV_ENABLE=TRUE MSHV_SCHEDULER_TYPE=ROOT "
        "MSHV_X2APIC_POLICY=ENABLE "
        "MSHV_LOAD_OPTION=INCLUDETRACEMETADATA=1 MSHV_FORCE_NESTED=TRUE; then\n"
        "    if boot; then\n"
        f"      echo {prefix}-hyperv-loader-success\n"
        "    else\n"
        f"      echo {prefix}-error hyper-v-loader\n"
        "      halt\n"
        "    fi\n"
        "  else\n"
        f"    echo {prefix}-error chainloader\n"
        "    halt\n"
        "  fi\n"
        f"  echo {prefix}-hyperv-returned\n"
    )
