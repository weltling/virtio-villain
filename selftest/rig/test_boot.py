#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""UEFI firmware boot disks, boot input checks and firmware selection."""

from concurrent.futures import ThreadPoolExecutor
import contextlib
import gzip
import hashlib
import io
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import artifacts, boot, images  # noqa: E402
from rig.artifacts import sha256  # noqa: E402
from rig.formats import validate_pe  # noqa: E402
from rig.initramfs import archive as initramfs_archive  # noqa: E402

CMDLINE = "console=ttyS0 rdinit=/init ex.shutdown=host ex.config=smbios"
LABEL = "RIGTEST"
TITLE = "Rig test appliance"
ESP = {"EFI/BOOT/BOOTX64.EFI": "bootx64.efi", "EFI/BOOT/grubx64.efi": "grubx64.efi"}


def pe_image():
    data = bytearray(512)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", data, 0x84, 0x8664, 1, 0, 0, 0, 240, 0x0002)
    struct.pack_into("<H", data, 0x98, 0x020B)
    struct.pack_into("<8sIIIIIIHHI", data, 0x188,
                     b".text", 64, 0x1000, 64, 448, 0, 0, 0, 0, 0x60000020)
    return bytes(data)


def firmware_volume():
    data = bytearray(512)
    struct.pack_into("<16s16sQIIHHHBB", data, 0, b"", b"fixture-fs-guid",
                     len(data), int.from_bytes(b"_FVH", "little"), 0, 72, 0, 0, 0, 2)
    struct.pack_into("<II", data, 56, 1, len(data))
    checksum = -sum(struct.unpack_from("<36H", data)) & 0xFFFF
    struct.pack_into("<H", data, 50, checksum)
    return bytes(data)


def elf_firmware(machine):
    volume = firmware_volume()
    data = bytearray(0x1000 + len(volume))
    struct.pack_into("<16sHHIQQQIHHHHHH", data, 0,
                     b"\x7fELF\x02\x01\x01", 2, machine, 1, 0x100000,
                     64, 0, 0, 64, 56, 1, 0, 0, 0)
    struct.pack_into("<IIQQQQQQ", data, 64, 1, 5, 0x1000, 0x100000,
                     0x100000, len(volume), len(volume), 0x1000)
    data[0x1000:] = volume
    return bytes(data)


def boot_inputs(root):
    esp = root / "esp"
    for name in ESP.values():
        path = esp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(pe_image())
    kernel = root / "bzImage"
    kernel.write_bytes(b"\0" * 0x1FE + b"\x55\xaa" + b"\0\0" + b"HdrS")
    elf = bytearray(64)
    elf[:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<HH", elf, 54, 56, 0)
    archive = root / "initramfs.cpio.gz"
    archive.write_bytes(initramfs_archive(elf))
    firmware = root / "firmware.fd"
    firmware.write_bytes(firmware_volume())
    return dict(kernel=kernel, initramfs=archive, esp=esp, firmware=firmware)


def layout(esp):
    return dict(
        files={name: esp / source for name, source in ESP.items()},
        checks=[("UEFI application", esp / source, validate_pe) for source in ESP.values()],
        label=LABEL, title=TITLE)


def validate(inputs):
    boot.validate_inputs(inputs["kernel"], inputs["initramfs"], inputs["firmware"],
                         layout(inputs["esp"])["checks"])


def build(output, inputs, cmdline="ex.run=token"):
    return boot.build_image(output, inputs["kernel"], inputs["initramfs"], cmdline,
                            inputs["firmware"], **layout(inputs["esp"]))


def prepare(cache, inputs, **options):
    return boot.prepare_image(cache, inputs["kernel"], inputs["initramfs"], inputs["firmware"],
                              options.pop("cmdline", CMDLINE),
                              **{**layout(inputs["esp"]), **options})


class GrubTests(unittest.TestCase):
    def test_caller_lines_surround_the_kernel_and_initramfs(self):
        config = boot.grub_config("ex.run=token 'quoted value'", title=TITLE,
                                  before_linux="  echo BEFORE\n", after_linux="  echo AFTER\n")
        self.assertIn(f"menuentry '{TITLE}' {{\n  echo BEFORE\n"
                      "  search --no-floppy --set=root --file /boot/vmlinuz\n", config)
        self.assertIn("linux /boot/vmlinuz ex.run=token 'quoted value'\n", config)
        self.assertIn("initrd /boot/initramfs.cpio.gz\n  echo AFTER\n}\n", config)
        self.assertIn(f"menuentry '{TITLE}' {{\n  search",
                      boot.grub_config("ex.run=token", title=TITLE))

    def test_reject_multiline_command_line_and_quoted_titles(self):
        for text in ("valid\nhalt", "valid\rhalt", "valid\0halt"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                boot.grub_config(text, title=TITLE)
        with self.assertRaises(ValueError):
            boot.grub_config("valid", title="it's")


@patch.object(boot.shutil, "which", return_value="/tool")
class PreflightTests(unittest.TestCase):
    def test_preflight_checks_valid_inputs_without_modifying_them(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs = boot_inputs(root)
            before = {path: path.read_bytes() for path in root.rglob("*") if path.is_file()}
            with patch.object(boot.subprocess, "run") as run:
                validate(inputs)
            run.assert_not_called()
            self.assertEqual(before, {
                path: path.read_bytes() for path in root.rglob("*") if path.is_file()})

    def test_preflight_runs_caller_checks_for_every_component(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            for name in ESP.values():
                with self.subTest(name=name):
                    path = inputs["esp"] / name
                    path.write_bytes(b"not PE")
                    with self.assertRaisesRegex(RuntimeError, str(path)):
                        validate(inputs)
                    path.write_bytes(pe_image())

    def test_preflight_rejects_invalid_pe_headers_and_sections(self, which):
        cases = (
            (0, b"NZ", "MZ"),
            (60, struct.pack("<I", 0xFFFF), "Truncated PE signature"),
            (0x80, b"PX\0\0", "PE/COFF signature"),
            (0x84, struct.pack("<H", 0xAA64), "AMD64"),
            (0x86, struct.pack("<H", 0), "section table"),
            (0x94, struct.pack("<H", 2), "optional header size"),
            (0x96, struct.pack("<H", 0), "EXECUTABLE_IMAGE"),
            (0x98, struct.pack("<H", 0x10B), "PE32\\+"),
            (0x188 + 20, struct.pack("<I", 512), "Truncated PE section"))
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            path = inputs["esp"] / "grubx64.efi"
            for offset, value, message in cases:
                with self.subTest(message=message):
                    data = bytearray(pe_image())
                    data[offset:offset + len(value)] = value
                    path.write_bytes(data)
                    with self.assertRaisesRegex(RuntimeError, message):
                        validate(inputs)

    def test_preflight_accepts_raw_and_x86_elf_firmware(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            for data in (firmware_volume(), elf_firmware(3), elf_firmware(62)):
                with self.subTest(prefix=data[:6]):
                    inputs["firmware"].write_bytes(data)
                    validate(inputs)

    def test_preflight_rejects_corrupt_or_wrong_architecture_firmware(self, which):
        volume = bytearray(firmware_volume())
        volume[50] ^= 1
        truncated_elf = bytearray(elf_firmware(62))
        struct.pack_into("<Q", truncated_elf, 64 + 32, len(truncated_elf) + 1)
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            for data, message in (
                    (b"not firmware", "UEFI firmware volume"),
                    (volume, "header checksum"),
                    (elf_firmware(183), "ELF64 firmware for x86"),
                    (truncated_elf, "Invalid ELF load segment")):
                with self.subTest(message=message):
                    inputs["firmware"].write_bytes(data)
                    with self.assertRaisesRegex(RuntimeError, message):
                        validate(inputs)

    def test_preflight_rejects_invalid_kernel_and_compressed_archive(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            originals = {name: inputs[name].read_bytes() for name in ("kernel", "initramfs")}
            bad_crc = bytearray(originals["initramfs"])
            bad_crc[-8] ^= 1
            for name, data in (
                    ("kernel", b"\x7fELF"), ("kernel", b"\0" * 0x202 + b"HdrS"),
                    ("initramfs", b"archive"), ("initramfs", gzip.compress(b"not newc")),
                    ("initramfs", originals["initramfs"][:-4]), ("initramfs", bad_crc)):
                with self.subTest(name=name, prefix=data[:8]):
                    inputs[name].write_bytes(data)
                    with self.assertRaisesRegex(RuntimeError, str(inputs[name])):
                        validate(inputs)
                    inputs[name].write_bytes(originals[name])

    def test_preflight_collects_missing_files_empty_files_and_missing_tools(self, which):
        which.side_effect = lambda tool: None if tool == "mcopy" else "/tool"
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            missing = inputs["esp"] / "bootx64.efi"
            empty = inputs["esp"] / "grubx64.efi"
            missing.unlink()
            empty.write_bytes(b"")
            inputs["firmware"].unlink()
            inputs["firmware"].mkdir()
            with self.assertRaises(RuntimeError) as caught:
                validate(inputs)
            for text in (str(missing), str(empty), str(inputs["firmware"]), "regular file",
                         "Missing image construction tool: mcopy"):
                self.assertIn(text, str(caught.exception))

    def test_preflight_reports_component_permission_errors_without_outputs(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs = boot_inputs(root)
            blocked = inputs["esp"] / "bootx64.efi"
            open_file = Path.open

            def readable(path, *args, **kwargs):
                if path == blocked:
                    raise PermissionError("Component is unreadable")
                return open_file(path, *args, **kwargs)

            with patch.object(Path, "open", readable), \
                 patch.object(boot.subprocess, "run") as run, \
                 self.assertRaisesRegex(RuntimeError, "Component is unreadable"):
                build(root / "image", inputs)
            run.assert_not_called()
            self.assertFalse((root / "image").exists())

    def test_reject_elf_kernel_before_creating_outputs(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs = boot_inputs(root)
            inputs["kernel"].write_bytes(b"\x7fELF")
            with self.assertRaisesRegex(RuntimeError, "bzImage"):
                build(root / "image", inputs)
            self.assertFalse((root / "image").exists())

    def test_component_copy_error_is_not_elevated(self, which):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs = boot_inputs(root)
            with patch.object(boot.subprocess, "run") as run, \
                 patch.object(boot.shutil, "copyfile",
                              side_effect=PermissionError("Component is unreadable")), \
                 self.assertRaisesRegex(PermissionError, "Component is unreadable"):
                build(root / "image", inputs)
            self.assertTrue(all(call.args[0][0] != "sudo" for call in run.call_args_list))
            self.assertEqual(list((root / "image").iterdir()), [])


@unittest.skipUnless(all(shutil.which(tool) for tool in (*boot.IMAGE_TOOLS, "mtype")),
                     "Disk image tools required")
class ImageTests(unittest.TestCase):
    def test_image_contents_and_temporary_workspace_cleanup(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs = boot_inputs(root)
            output = root / "image"
            with patch.object(images, "create_raw", wraps=images.create_raw) as create_raw:
                disk = build(output, inputs, "ex.run=token ex.tests=EX001")
            partition, whole_disk = create_raw.call_args_list
            self.assertEqual(partition.args[0].name, "esp.fat")
            self.assertEqual(partition.args[1], boot.ESP_SIZE)
            self.assertEqual(partition.kwargs, {"exclusive": True})
            self.assertEqual(whole_disk.args, (disk, boot.BOOT_DISK_SIZE))
            self.assertEqual(whole_disk.kwargs, {"exclusive": True})
            self.assertEqual(disk.stat().st_size, 130 * 1024 * 1024)
            table = json.loads(subprocess.check_output(["sfdisk", "--json", str(disk)]))[
                "partitiontable"]
            self.assertEqual(table["label"], "gpt")
            self.assertEqual(table["sectorsize"], 512)
            self.assertEqual(len(table["partitions"]), 1)
            esp = table["partitions"][0]
            self.assertEqual((esp["start"], esp["size"], esp["name"]), (2048, 262144, LABEL))
            self.assertEqual(esp["type"].upper(), "C12A7328-F81F-11D2-BA4B-00A0C93EC93B")
            manifest = json.loads((output / "manifest.json").read_text())
            self.assertEqual(manifest["disk_sha256"], sha256(disk))
            self.assertEqual(set(manifest["files"]), {*ESP, boot.KERNEL, boot.INITRAMFS})
            self.assertEqual((output / "firmware.fd").read_bytes(), inputs["firmware"].read_bytes())
            for name, metadata in manifest["files"].items():
                source = Path(metadata["source"])
                self.assertEqual(metadata["sha256"], sha256(source))
                contents = subprocess.check_output([
                    "mtype", "-i", f"{disk}@@{boot.ESP_OFFSET}", f"::/{name}"])
                self.assertEqual(contents, source.read_bytes())
            for name in boot.GRUB_CONFIGS:
                contents = subprocess.check_output([
                    "mtype", "-i", f"{disk}@@{boot.ESP_OFFSET}", f"::/{name}"])
                self.assertEqual(contents, (output / "grub.cfg").read_bytes())
            self.assertEqual({path.name for path in output.iterdir()},
                             {"boot.img", "firmware.fd", "grub.cfg", "manifest.json"})


class SharedImageTests(unittest.TestCase):
    @staticmethod
    def build_fixture(output, kernel, initramfs, cmdline, firmware, *, files, label, title,
                      before_linux="", after_linux="", checks=()):
        output.mkdir()
        disk = output / "boot.img"
        disk.write_bytes(b"shared boot disk fixture")
        shutil.copyfile(firmware, output / "firmware.fd")
        (output / "grub.cfg").write_text(
            boot.grub_config(cmdline, title=title, before_linux=before_linux,
                             after_linux=after_linux))
        sources = {**files, boot.KERNEL: kernel, boot.INITRAMFS: initramfs}
        (output / "manifest.json").write_text(json.dumps({
            "cmdline": cmdline,
            "files": {name: {"source": str(path), "sha256": sha256(path)}
                      for name, path in sources.items()},
            "firmware_source": str(firmware),
            "firmware_sha256": sha256(firmware),
            "disk_sha256": sha256(disk),
        }))
        return disk

    def builder(self, side_effect=None):
        return patch.object(boot, "build_image", side_effect=side_effect or self.build_fixture)

    def test_identical_inputs_reuse_one_unchanged_image(self):
        with tempfile.TemporaryDirectory() as work, self.builder() as builder:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            cache = root / "boot"
            disk = prepare(cache, inputs)
            original = (disk.read_bytes(), disk.stat().st_mtime_ns)
            self.assertEqual(prepare(cache, inputs), disk)
            self.assertEqual((disk.read_bytes(), disk.stat().st_mtime_ns), original)
            self.assertEqual(builder.call_count, 1)
            self.assertEqual(builder.call_args.args[0].parent.parent, cache)
            self.assertEqual(builder.call_args.args[1:], (
                inputs["kernel"], inputs["initramfs"], CMDLINE, inputs["firmware"]))
            self.assertEqual(len(disk.parent.name), 64)
            self.assertEqual({path.name for path in cache.iterdir()}, {".lock", disk.parent.name})

    def test_concurrent_preparation_builds_once(self):
        with tempfile.TemporaryDirectory() as work, self.builder() as builder:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            barrier = threading.Barrier(8)

            def run(_):
                barrier.wait(timeout=20)
                return prepare(root / "boot", inputs)

            with ThreadPoolExecutor(max_workers=8) as executor:
                disks = list(executor.map(run, range(8)))
            self.assertEqual(len(set(disks)), 1)
            self.assertEqual(builder.call_count, 1)
            self.assertEqual(list((root / "boot").glob("*/boot.img")), [disks[0]])

    def test_every_boot_input_change_gets_a_new_immutable_image(self):
        with tempfile.TemporaryDirectory() as work, self.builder() as builder:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            cache = root / "boot"
            original = prepare(cache, inputs)
            disks = {original}
            sources = [inputs["kernel"], inputs["initramfs"], inputs["firmware"],
                       *(inputs["esp"] / name for name in ESP.values())]
            for path in sources:
                with self.subTest(path=path):
                    data = path.read_bytes()
                    path.write_bytes(data + b"\0")
                    disk = prepare(cache, inputs)
                    self.assertNotIn(disk, disks)
                    disks.add(disk)
                    path.write_bytes(data)
            self.assertEqual(prepare(cache, inputs), original)
            self.assertEqual(builder.call_count, len(sources) + 1)
            self.assertTrue(all(disk.is_file() for disk in disks))

    def test_changed_boot_configuration_gets_a_new_image(self):
        with tempfile.TemporaryDirectory() as work, self.builder():
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            cache = root / "boot"
            original = prepare(cache, inputs)
            for options in ({"cmdline": CMDLINE + " quiet"}, {"label": "OTHER"},
                            {"title": "Other appliance"}, {"before_linux": "  echo X\n"}):
                with self.subTest(options=options):
                    self.assertNotEqual(prepare(cache, inputs, **options), original)
            self.assertEqual(prepare(cache, inputs), original)

    def test_identical_bytes_at_different_source_paths_reuse_the_image(self):
        with tempfile.TemporaryDirectory() as work, self.builder() as builder:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            copied = root / "copied"
            shutil.copytree(root / "inputs", copied)
            copies = {name: copied / path.relative_to(root / "inputs")
                      for name, path in inputs.items()}
            disk = prepare(root / "boot", inputs)
            self.assertEqual(prepare(root / "boot", copies), disk)
            self.assertEqual(builder.call_count, 1)

    def test_corrupt_or_missing_cache_files_fail_without_rebuilding(self):
        for name in ("boot.img", "firmware.fd", "grub.cfg", "manifest.json"):
            for missing in (False, True):
                with self.subTest(name=name, missing=missing), \
                     tempfile.TemporaryDirectory() as work, self.builder() as builder:
                    root = Path(work)
                    inputs = boot_inputs(root / "inputs")
                    disk = prepare(root / "boot", inputs)
                    path = disk.parent / name
                    if missing:
                        path.unlink()
                    else:
                        path.write_bytes(b"corrupt")
                    with self.assertRaisesRegex(RuntimeError, "boot image"):
                        prepare(root / "boot", inputs)
                    self.assertEqual(builder.call_count, 1)

    def test_invalid_manifest_shapes_fail_explicitly(self):
        with tempfile.TemporaryDirectory() as work, self.builder() as builder:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            disk = prepare(root / "boot", inputs)
            for data in (None, [], {}, {"files": []}, {"files": {"boot/vmlinuz": None}}):
                with self.subTest(data=data):
                    (disk.parent / "manifest.json").write_text(json.dumps(data))
                    with self.assertRaisesRegex(RuntimeError, "Cannot verify shared boot image"):
                        prepare(root / "boot", inputs)
            self.assertEqual(builder.call_count, 1)

    def test_failed_construction_cleans_staging_and_allows_retry(self):
        def fail(output, *args, **kwargs):
            output.mkdir()
            (output / "boot.img").write_bytes(b"partial image")
            raise RuntimeError("Image construction failed")

        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            cache = root / "boot"
            with self.builder(fail), self.assertRaisesRegex(RuntimeError, "construction failed"):
                prepare(cache, inputs)
            self.assertEqual({path.name for path in cache.iterdir()}, {".lock"})
            with self.builder():
                self.assertTrue(prepare(cache, inputs).is_file())

    def test_input_changes_during_construction_are_not_published(self):
        for name in ("kernel", "firmware"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                inputs = boot_inputs(root / "inputs")
                cache = root / "boot"

                def mutate(*args, **kwargs):
                    disk = self.build_fixture(*args, **kwargs)
                    inputs[name].write_bytes(b"changed input")
                    return disk

                with self.builder(mutate), \
                     self.assertRaisesRegex(RuntimeError, "Boot inputs changed"):
                    prepare(cache, inputs)
                self.assertEqual({path.name for path in cache.iterdir()}, {".lock"})

    def test_unverified_construction_is_not_published(self):
        def corrupt(*args, **kwargs):
            disk = self.build_fixture(*args, **kwargs)
            disk.write_bytes(b"corrupt disk")
            return disk

        with tempfile.TemporaryDirectory() as work, self.builder(corrupt):
            root = Path(work)
            inputs = boot_inputs(root / "inputs")
            cache = root / "boot"
            with self.assertRaisesRegex(RuntimeError, "Shared boot image verification failed"):
                prepare(cache, inputs)
            self.assertEqual({path.name for path in cache.iterdir()}, {".lock"})


class CloudHypervisorFirmwareTests(unittest.TestCase):
    def test_installed_firmware_prevents_network_and_cache_access(self):
        with tempfile.TemporaryDirectory() as work:
            installed = Path(work) / "installed.fd"
            installed.write_bytes(firmware_volume())
            with patch.object(artifacts, "github_release_asset") as fetch:
                for offline in (False, True):
                    self.assertEqual(boot.cloud_hypervisor_firmware(
                        cache=Path(work) / "cache", offline=offline, installed=installed),
                        installed)
            fetch.assert_not_called()

    def test_explicit_override_does_not_fall_back_when_missing(self):
        missing = Path("/nonexistent/explicit/firmware.fd")
        with patch.object(artifacts, "github_release_asset") as fetch:
            self.assertEqual(boot.cloud_hypervisor_firmware(missing, cache=Path("/unused")),
                             missing)
        fetch.assert_not_called()

    def test_absent_installed_firmware_uses_the_latest_verified_release(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            selected = root / "cached.fd"
            for offline in (False, True):
                with self.subTest(offline=offline), \
                     patch.object(artifacts, "github_release_asset",
                                  return_value=selected) as fetch:
                    self.assertEqual(boot.cloud_hypervisor_firmware(
                        cache=root / "cache", offline=offline, installed=root / "missing.fd"),
                        selected)
                    fetch.assert_called_once_with(
                        "cloud-hypervisor/edk2", "CLOUDHV.fd", root / "cache", offline=offline)

    def test_unreadable_installed_firmware_does_not_trigger_download(self):
        with patch.object(Path, "lstat", side_effect=PermissionError("Unreadable firmware")), \
             patch.object(artifacts, "github_release_asset") as fetch, \
             self.assertRaisesRegex(PermissionError, "Unreadable firmware"):
            boot.cloud_hypervisor_firmware(cache=Path("/unused"))
        fetch.assert_not_called()


def firmware_archive(data, name="./FV/MSVM.fd", kind=tarfile.REGTYPE):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w:gz") as archive:
        member = tarfile.TarInfo(name)
        member.type = kind
        member.size = len(data)
        archive.addfile(member, io.BytesIO(data))
    return buffer.getvalue()


class OpenVmmFirmwareTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name) / "firmware"
        self.image = firmware_volume()
        self.archive = firmware_archive(self.image)
        patches = (
            ("image_digest", patch.object(boot, "OPENVMM_FIRMWARE_SHA256",
                                          hashlib.sha256(self.image).hexdigest())),
            ("archive_digest", patch.object(boot, "OPENVMM_ARCHIVE_SHA256",
                                            hashlib.sha256(self.archive).hexdigest())),
            ("network", patch.object(artifacts, "urlopen", side_effect=self.response)),
        )
        for name, patcher in patches:
            setattr(self, name, patcher.start())
            self.addCleanup(patcher.stop)

    def response(self, request, timeout):
        self.assertEqual(request.full_url, boot.OPENVMM_ARCHIVE_URL)
        self.assertEqual(timeout, 30)
        return io.BytesIO(self.archive)

    def pin_archive(self):
        return patch.object(boot, "OPENVMM_ARCHIVE_SHA256",
                            hashlib.sha256(self.archive).hexdigest())

    def fetch(self):
        with contextlib.redirect_stdout(io.StringIO()):
            return boot.openvmm_firmware(self.output)

    def test_downloads_and_extracts_the_pinned_public_firmware(self):
        selected = self.fetch()
        self.assertEqual(selected, self.output / "MSVM.fd")
        self.assertEqual(selected.read_bytes(), self.image)
        self.assertEqual((self.output / boot.OPENVMM_ARCHIVE_NAME).read_bytes(), self.archive)
        self.network.assert_called_once()
        self.assertFalse(list(self.output.glob(".download-*")))
        self.assertFalse(list(self.output.glob(".extract-*")))

    def test_verified_firmware_is_reused_without_network_access(self):
        selected = self.fetch()
        self.network.reset_mock()
        self.network.side_effect = AssertionError("Cache reuse must not download")
        self.assertEqual(self.fetch(), selected)
        self.network.assert_not_called()

    def test_verified_archive_can_restore_missing_firmware_without_downloading(self):
        self.fetch().unlink()
        self.network.reset_mock()
        self.assertEqual(self.fetch().read_bytes(), self.image)
        self.network.assert_not_called()

    def test_corrupted_download_is_not_cached_or_published(self):
        self.archive = b"corrupted"
        with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
            self.fetch()
        self.assertFalse((self.output / boot.OPENVMM_ARCHIVE_NAME).exists())
        self.assertFalse((self.output / "MSVM.fd").exists())
        self.assertFalse(list(self.output.glob(".download-*")))

    def test_corrupted_cached_archive_is_not_silently_replaced(self):
        self.output.mkdir()
        (self.output / boot.OPENVMM_ARCHIVE_NAME).write_bytes(b"corrupted")
        with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
            self.fetch()
        self.network.assert_not_called()
        self.assertFalse((self.output / "MSVM.fd").exists())

    def test_existing_firmware_is_verified_and_not_overwritten(self):
        selected = self.fetch()
        selected.write_bytes(b"existing file")
        self.network.reset_mock()
        with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
            self.fetch()
        self.assertEqual(selected.read_bytes(), b"existing file")
        self.network.assert_not_called()

    def test_network_failure_does_not_publish_partial_firmware(self):
        self.network.side_effect = OSError("Network unavailable")
        with self.assertRaisesRegex(OSError, "Network unavailable"):
            self.fetch()
        self.assertFalse((self.output / boot.OPENVMM_ARCHIVE_NAME).exists())
        self.assertFalse((self.output / "MSVM.fd").exists())
        self.assertFalse(list(self.output.glob(".download-*")))

    def test_missing_firmware_member_is_an_error(self):
        self.archive = firmware_archive(self.image, name="other-file")
        with self.pin_archive(), self.assertRaises(KeyError):
            self.fetch()
        self.assertFalse((self.output / "MSVM.fd").exists())
        self.assertFalse(list(self.output.glob(".extract-*")))

    def test_firmware_link_is_not_followed(self):
        self.archive = firmware_archive(b"", kind=tarfile.SYMTYPE)
        with self.pin_archive(), \
             self.assertRaisesRegex(RuntimeError, "Expected a regular firmware file"):
            self.fetch()
        self.assertFalse((self.output / "MSVM.fd").exists())

    def test_invalid_firmware_format_is_not_published(self):
        image = b"invalid firmware"
        self.archive = firmware_archive(image)
        with self.pin_archive(), \
             patch.object(boot, "OPENVMM_FIRMWARE_SHA256", hashlib.sha256(image).hexdigest()), \
             self.assertRaises(ValueError):
            self.fetch()
        self.assertFalse((self.output / "MSVM.fd").exists())

    def test_extracted_firmware_digest_must_match_the_pin(self):
        self.archive = firmware_archive(b"wrong firmware")
        with self.pin_archive(), self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
            self.fetch()
        self.assertFalse((self.output / "MSVM.fd").exists())


if __name__ == "__main__":
    unittest.main()
