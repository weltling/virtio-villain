# SPDX-License-Identifier: Apache-2.0
"""UEFI firmware boot from a read only GPT disk with one FAT EFI system partition.

The firmware loads the bootloader supplied by the caller from the ESP. Rig adds
a GRUB configuration that loads the kernel and initramfs with a fixed command
line. Callers can insert their own GRUB commands before Linux is loaded.
Per test selection uses the SMBIOS identity, so one image serves every test.
"""

import fcntl
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import tarfile
import tempfile

from rig import artifacts, images
from rig.artifacts import sha256
from rig.formats import (
    check_files, validate_bzimage, validate_firmware, validate_initramfs)

IMAGE_TOOLS = ("sfdisk", "mkfs.vfat", "mmd", "mcopy", "mdir")
BOOT_DISK_SIZE = 130 * 1024 * 1024
ESP_SIZE = 128 * 1024 * 1024
ESP_OFFSET = 1024 * 1024
SECTOR_SIZE = 512
ESP_START_SECTOR = ESP_OFFSET // SECTOR_SIZE
ESP_SECTOR_COUNT = ESP_SIZE // SECTOR_SIZE
KERNEL = "boot/vmlinuz"
INITRAMFS = "boot/initramfs.cpio.gz"
GRUB_CONFIGS = ("boot/grub2/grub.cfg", "EFI/BOOT/grub.cfg", "grub.cfg")

CLOUD_HYPERVISOR_FIRMWARE = Path("/usr/share/cloud-hypervisor/CLOUDHV_EFI.fd")
CLOUD_HYPERVISOR_REPOSITORY = "cloud-hypervisor/edk2"
CLOUD_HYPERVISOR_ASSET = "CLOUDHV.fd"

OPENVMM_ARCHIVE_NAME = "RELEASE-X64-VS2022-artifacts.tar.gz"
OPENVMM_ARCHIVE_URL = (
    "https://github.com/microsoft/mu_msvm/releases/download/v26.0.22/" + OPENVMM_ARCHIVE_NAME)
OPENVMM_ARCHIVE_SHA256 = "e5a2477ee3e730a7310b24a43068f89129e9b82b183f0a5901fcc1d206c577b7"
OPENVMM_FIRMWARE_SHA256 = "660899fafe7fb955de6ebe5ed2135430dffd845841c6e07ad19774ccf273e9a3"


def grub_config(cmdline, *, title, before_linux="", after_linux=""):
    """Return a GRUB configuration that boots KERNEL and INITRAMFS with cmdline.

    before_linux holds complete GRUB lines that run first, for example
    progress output or a chainloaded hypervisor loader that returns to GRUB.
    after_linux holds complete GRUB lines that run after the kernel and
    initramfs are loaded.
    """
    if any(char in cmdline for char in "\r\n\0"):
        raise ValueError("Kernel command line must be a single line")
    if "'" in title:
        raise ValueError("GRUB menu title must not contain a single quote")
    arguments = " ".join(shlex.quote(arg) for arg in shlex.split(cmdline))
    return (
        "terminal_input console\n"
        "terminal_output console\n"
        "set timeout=0\n"
        "set default=0\n"
        f"menuentry '{title}' {{\n"
        f"{before_linux}"
        f"  search --no-floppy --set=root --file /{KERNEL}\n"
        f"  linux /{KERNEL} {arguments}\n"
        f"  initrd /{INITRAMFS}\n"
        f"{after_linux}"
        "}\n"
    )


def validate_inputs(kernel, initramfs, firmware, checks=()):
    """Check the generic boot inputs, extra checks and image tools before any output."""
    errors = check_files([
        ("bzImage kernel", kernel, validate_bzimage),
        ("gzip/newc initramfs", initramfs, validate_initramfs),
        ("UEFI firmware", firmware, validate_firmware),
        *checks,
    ])
    for tool in IMAGE_TOOLS:
        if not shutil.which(tool):
            errors.append(f"Missing image construction tool: {tool}")
    if errors:
        raise RuntimeError("Boot input preflight failed:\n  " + "\n  ".join(errors))


def _directories(names):
    directories = set()
    for name in names:
        directories.update(str(parent) for parent in Path(name).parents if str(parent) != ".")
    # Sorting places every parent before its children.
    return sorted(directories)


def build_image(output, kernel, initramfs, cmdline, firmware, *, files, label, title,
                before_linux="", after_linux="", checks=(), log=None):
    """Assemble boot.img, firmware.fd, grub.cfg and manifest.json in a new directory.

    files maps ESP paths to caller supplied sources, including the UEFI
    bootloader at EFI/BOOT/BOOTX64.EFI.
    """
    validate_inputs(kernel, initramfs, firmware, checks)
    config = grub_config(cmdline, title=title, before_linux=before_linux,
                         after_linux=after_linux)
    output.mkdir(parents=True, exist_ok=False)
    sources = {**files, KERNEL: kernel, INITRAMFS: initramfs}
    manifest = {"cmdline": cmdline, "files": {}, "firmware_source": str(firmware)}
    streams = {"stdout": log, "stderr": subprocess.STDOUT} if log is not None else {}
    with tempfile.TemporaryDirectory(prefix="assemble-", dir=output) as temporary:
        scratch = Path(temporary)
        partition = scratch / "esp.fat"
        images.create_raw(partition, ESP_SIZE, exclusive=True)
        subprocess.run(["mkfs.vfat", "-F", "32", "-n", label, str(partition)],
                       check=True, **streams)
        subprocess.run(["mmd", "-i", str(partition), *(
            f"::/{name}" for name in _directories([*sources, *GRUB_CONFIGS]))],
                       check=True, **streams)
        for index, (name, source) in enumerate(sources.items()):
            staged = scratch / f"component-{index}"
            shutil.copyfile(source, staged)
            manifest["files"][name] = {"source": str(source), "sha256": sha256(staged)}
            subprocess.run(["mcopy", "-i", str(partition), str(staged), f"::/{name}"],
                           check=True, **streams)
        config_path = output / "grub.cfg"
        config_path.write_text(config)
        for name in GRUB_CONFIGS:
            subprocess.run(["mcopy", "-i", str(partition), str(config_path), f"::/{name}"],
                           check=True, **streams)
        disk = output / "boot.img"
        images.create_raw(disk, BOOT_DISK_SIZE, exclusive=True)
        subprocess.run(["sfdisk", str(disk)], input=(
            "label: gpt\nunit: sectors\n"
            f"start={ESP_START_SECTOR},size={ESP_SECTOR_COUNT},type=U,name=\"{label}\"\n"
        ), text=True, check=True, **streams)
        with disk.open("r+b") as destination, partition.open("rb") as source:
            destination.seek(ESP_OFFSET)
            shutil.copyfileobj(source, destination)
        subprocess.run(["mdir", "-i", f"{disk}@@{ESP_OFFSET}", "::/EFI/BOOT"],
                       check=True, **streams)
    shutil.copyfile(firmware, output / "firmware.fd")
    manifest["firmware_sha256"] = sha256(output / "firmware.fd")
    manifest["disk_sha256"] = sha256(disk)
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return disk


def _verify_shared_image(output, expected):
    try:
        manifest = json.loads((output / "manifest.json").read_text())
        actual = {name: metadata["sha256"] for name, metadata in manifest["files"].items()}
        valid = (
            manifest["cmdline"] == expected["cmdline"] and actual == expected["files"]
            and manifest["firmware_sha256"] == expected["firmware_sha256"]
            and (output / "grub.cfg").read_text() == expected["grub"]
            and sha256(output / "firmware.fd") == expected["firmware_sha256"]
            and sha256(output / "boot.img") == manifest["disk_sha256"])
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        raise RuntimeError(f"Cannot verify shared boot image {output}: {error}") from error
    if not valid:
        raise RuntimeError(f"Shared boot image verification failed: {output}")


def prepare_image(cache, kernel, initramfs, firmware, cmdline, *, files, label, title,
                  before_linux="", after_linux="", checks=()):
    """Return a verified read only boot.img shared by every run with the same inputs.

    Images are keyed by the content of every input and the boot configuration.
    Concurrent callers build one image. A cached image is verified before reuse
    and never rebuilt or replaced.
    """
    sources = {**files, KERNEL: kernel, INITRAMFS: initramfs}
    expected = {
        "cmdline": cmdline,
        "grub": grub_config(cmdline, title=title, before_linux=before_linux,
                            after_linux=after_linux),
        "label": label,
        "files": {name: sha256(path) for name, path in sources.items()},
        "firmware_sha256": sha256(firmware),
    }
    key = hashlib.sha256(json.dumps(expected, sort_keys=True).encode()).hexdigest()
    cache.mkdir(parents=True, exist_ok=True)
    output = cache / key
    with (cache / ".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not output.exists():
            with tempfile.TemporaryDirectory(prefix=".prepare-", dir=cache) as temporary:
                prepared = Path(temporary) / "image"
                build_image(prepared, kernel, initramfs, cmdline, firmware, files=files,
                            label=label, title=title, before_linux=before_linux,
                            after_linux=after_linux, checks=checks)
                if ({name: sha256(path) for name, path in sources.items()} != expected["files"]
                        or sha256(firmware) != expected["firmware_sha256"]):
                    raise RuntimeError("Boot inputs changed during shared image preparation")
                _verify_shared_image(prepared, expected)
                prepared.rename(output)
        else:
            _verify_shared_image(output, expected)
    return output / "boot.img"


def cloud_hypervisor_firmware(firmware=None, *, cache, offline=False,
                              installed=CLOUD_HYPERVISOR_FIRMWARE):
    """Select Cloud Hypervisor UEFI firmware.

    An explicit path is used as given. Otherwise the installed firmware is
    preferred. Without it, the latest cloud-hypervisor/edk2 release asset is
    verified against its published SHA256 and cached. An unreadable installed
    file is an error, not a download trigger.
    """
    if firmware is not None:
        return Path(firmware).resolve()
    try:
        installed.lstat()
    except FileNotFoundError:
        return artifacts.github_release_asset(
            CLOUD_HYPERVISOR_REPOSITORY, CLOUD_HYPERVISOR_ASSET, cache,
            offline=offline).resolve()
    return installed


def openvmm_firmware(output):
    """Return MSVM.fd from the pinned public mu_msvm release, verified and cached."""
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    firmware = output / "MSVM.fd"
    with (output / ".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if firmware.exists():
            artifacts.verify(firmware, OPENVMM_FIRMWARE_SHA256)
            return firmware
        package = output / OPENVMM_ARCHIVE_NAME
        if package.exists():
            artifacts.verify(package, OPENVMM_ARCHIVE_SHA256)
        else:
            print(f"Downloading {OPENVMM_ARCHIVE_NAME}", flush=True)
            artifacts.download(OPENVMM_ARCHIVE_URL, package, expected=OPENVMM_ARCHIVE_SHA256)
        with tempfile.TemporaryDirectory(prefix=".extract-", dir=output) as temporary:
            staged = Path(temporary) / "MSVM.fd"
            with tarfile.open(package, "r:gz") as archive:
                member = archive.getmember("./FV/MSVM.fd")
                if not member.isfile():
                    raise RuntimeError(
                        f"Expected a regular firmware file in {package}: FV/MSVM.fd")
                source = archive.extractfile(member)
                if source is None:
                    raise RuntimeError(f"Cannot read firmware from {package}: FV/MSVM.fd")
                with source, staged.open("wb") as stream:
                    shutil.copyfileobj(source, stream)
            artifacts.verify(staged, OPENVMM_FIRMWARE_SHA256)
            with staged.open("rb") as stream:
                validate_firmware(stream, staged.stat().st_size)
            staged.replace(firmware)
    return firmware
