# SPDX-License-Identifier: Apache-2.0
"""Virtio guest boot policy on the shared Rig UEFI image builder."""

from contextlib import contextmanager
from pathlib import Path
import platform
import subprocess
import tempfile

from rig import boot
from rig.formats import validate_pe


def validate_options(backend, options):
    mode = options.get("boot", "direct")
    if mode == "direct":
        if options.get("firmware") or options.get("esp"):
            raise ValueError("--firmware and --esp require --boot uefi")
        if options.get("accel") == "mshv":
            raise ValueError("--accel mshv requires --boot uefi")
        return
    if mode != "uefi":
        raise ValueError(f"Unknown guest boot mode: {mode}")
    if backend.name not in ("qemu", "ch", "openvmm"):
        raise ValueError(f"Virtio UEFI boot is not supported by {backend.name}")
    if options.get("accel") == "mshv" and backend.name != "openvmm":
        raise ValueError("--accel mshv requires OpenVMM")
    if platform.machine() != "x86_64":
        raise ValueError("Virtio UEFI boot currently requires x86_64")
    if not options.get("firmware") or not options.get("esp"):
        raise ValueError("--boot uefi requires --firmware and --esp")


@contextmanager
def prepare(backend, kernel, initramfs, cmdline, options):
    validate_options(backend, options)
    if options.get("boot", "direct") == "direct":
        yield options
        return
    if backend.name == "ch":
        cmdline = f"vv.boot_pci=0000:00:{backend.boot_pci_slot:02x}.0 {cmdline}"
    esp = Path(options["esp"])
    files = {path.relative_to(esp).as_posix(): path
             for path in esp.rglob("*") if path.is_file()}
    if not any(name.upper() == "EFI/BOOT/BOOTX64.EFI" for name in files):
        raise RuntimeError(f"No EFI/BOOT/BOOTX64.EFI bootloader in {esp}")
    checks = [("x86-64 PE/COFF bootloader", path, validate_pe)
              for name, path in files.items() if name.lower().endswith(".efi")]
    with tempfile.TemporaryDirectory(prefix="vv-uefi-") as directory:
        with (Path(directory) / "build.log").open("w+") as log:
            try:
                image = boot.build_image(
                    Path(directory) / "image", Path(kernel), Path(initramfs), cmdline,
                    Path(options["firmware"]), files=files, label="VIRTIOBOOT",
                    title="Virtio suite", checks=checks, log=log)
            except subprocess.CalledProcessError as error:
                log.seek(0)
                raise RuntimeError(
                    f"UEFI image preparation failed: {error}\n{log.read()}") from error
        yield {**options, "boot_disk": str(image),
               "firmware": str(image.parent / "firmware.fd")}
