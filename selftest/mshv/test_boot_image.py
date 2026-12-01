#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Hyper-V boot policy on the shared Rig boot disk."""

import contextlib
import importlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "lib/python"))
from mshv import bootstrap  # noqa: E402
RIG = bootstrap.resolve()
bootstrap.load()
from rig import appliance, boot  # noqa: E402
from rig.artifacts import sha256  # noqa: E402
from rig.initramfs import archive as initramfs_archive  # noqa: E402
from mshv.suite import create  # noqa: E402

from mshv import PROTOCOL_PREFIX, boot_image  # noqa: E402


def load_policy(root):
    """Load a copied mshv package under a new name so imports use the copy."""
    name = f"mshv_policy_{uuid.uuid4().hex}"
    package = root / "lib/python/mshv"
    spec = importlib.util.spec_from_file_location(
        name, package / "__init__.py", submodule_search_locations=[str(package)])
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return importlib.import_module(f"{name}.suite").create()


EXPECTED_BOOT_DISK_SIZE = 130 * 1024 * 1024
EXPECTED_ESP_SIZE = 128 * 1024 * 1024
EXPECTED_ESP_OFFSET = 1024 * 1024
EXPECTED_SECTOR_SIZE = 512
EXPECTED_ESP_START_SECTOR = 2048
EXPECTED_ESP_SECTOR_COUNT = 262144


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


def boot_inputs(root):
    esp = root / "esp"
    for name in boot_image.ESP_COMPONENTS.values():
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


class FirmwareTests(unittest.TestCase):
    def test_standalone_builder_requires_explicit_esp(self):
        errors = io.StringIO()
        with patch.object(sys, "argv", [
                 "boot_image.py", "--output", "/output", "--kernel", "/kernel",
                 "--initramfs", "/archive", "--firmware", "/firmware"]), \
             patch.object(boot_image, "resolve_firmware") as resolve, \
             patch.object(boot_image, "build_image",
                          return_value=Path("/output/boot.img")) as build, \
             contextlib.redirect_stdout(io.StringIO()), \
             contextlib.redirect_stderr(errors), \
             self.assertRaises(SystemExit) as exit:
            boot_image.main()
        self.assertEqual(exit.exception.code, 2)
        self.assertIn("--esp", errors.getvalue())
        resolve.assert_not_called()
        build.assert_not_called()

    def test_absent_installed_firmware_uses_shared_latest_asset_cache(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            selected = root / "cached.fd"
            for offline in (False, True):
                with self.subTest(offline=offline), \
                     patch.object(boot_image, "FIRMWARE", root / "missing.fd"), \
                     patch.object(boot_image, "ROOT", root), \
                     patch("rig.artifacts.github_release_asset",
                           return_value=selected) as fetch:
                    self.assertEqual(boot_image.resolve_firmware(offline=offline), selected)
                    fetch.assert_called_once_with(
                        "cloud-hypervisor/edk2", "CLOUDHV.fd",
                        root / "target/virtio-villain/firmware", offline=offline)

    def test_standalone_builder_passes_override_and_offline_policy(self):
        with tempfile.TemporaryDirectory() as work:
            output = Path(work) / "output"
            firmware = Path(work) / "selected.fd"
            with patch.object(sys, "argv", [
                    "boot_image.py", "--output", str(output), "--offline",
                    "--kernel", "/kernel", "--initramfs", "/archive",
                    "--esp", "/components", "--firmware", str(firmware)]), \
                 patch.object(boot_image, "resolve_firmware", return_value=firmware) as resolve, \
                 patch.object(boot_image, "build_image",
                              return_value=output / "boot.img") as build, \
                 contextlib.redirect_stdout(io.StringIO()):
                boot_image.main()
            resolve.assert_called_once_with(firmware, offline=True)
            self.assertEqual(build.call_args.args[-2], Path("/components"))
            self.assertEqual(build.call_args.args[-1], firmware)

    def test_standalone_builder_uses_recorded_kernel_and_matching_archive(self):
        with tempfile.TemporaryDirectory() as work:
            target = Path(work) / "custom-output"
            target.mkdir()
            kernel = Path(work) / "elsewhere/custom-kernel"
            (target / "kernel-result.json").write_text(json.dumps({
                "image": str(kernel), "arch": "x86_64", "format": "bzImage"}))
            output = Path(work) / "disk"
            firmware = Path(work) / "firmware"
            with patch.object(sys, "argv", [
                    "boot_image.py", "--output", str(output),
                    "--build-dir", str(target), "--esp", "/components",
                    "--firmware", str(firmware)]), \
                 patch.object(boot_image, "build_image",
                              return_value=output / "boot.img") as build, \
                 contextlib.redirect_stdout(io.StringIO()):
                boot_image.main()
            self.assertEqual(build.call_args.args[1], kernel)
            self.assertEqual(build.call_args.args[2], target / "initramfs.cpio.gz")


class BootImageTests(unittest.TestCase):
    def validate(self, inputs):
        with patch.object(boot.shutil, "which", return_value="/tool"):
            boot_image.validate_boot_inputs(**inputs)

    def test_preflight_checks_every_pe_component(self):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = boot_inputs(Path(temporary))
            for name in boot_image.ESP_COMPONENTS.values():
                with self.subTest(name=name):
                    path = inputs["esp"] / name
                    path.write_bytes(b"not PE")
                    with self.assertRaisesRegex(RuntimeError, str(path)):
                        self.validate(inputs)
                    path.write_bytes(pe_image())

    def test_suite_attaches_the_shared_boot_disk_without_copying_it(self):
        suite = create()
        module = sys.modules[type(suite).__module__]
        with tempfile.TemporaryDirectory() as work, \
             patch.object(module, "prepare_image") as prepare, \
             patch.object(module.os, "execvp") as execute, \
             contextlib.redirect_stdout(io.StringIO()):
            output = Path(work) / "boot"
            suite.execute([
                "--vmm", "/vmm", "--image", "/shared/boot.img",
                "--firmware", "/shared/firmware.fd", "--tests", "ML001,MR001",
                "--run-id", "launcher-test", "--output", str(output)])
            self.assertEqual({path.name for path in output.iterdir()}, {"launch.json"})
            self.assertEqual(json.loads((output / "launch.json").read_text()), {
                "image": "/shared/boot.img", "firmware": "/shared/firmware.fd",
                "image_manifest": "/shared/manifest.json",
                "run_id": "launcher-test", "tests": ["ML001", "MR001"],
            })
        prepare.assert_not_called()
        command = execute.call_args.args[1]
        self.assertEqual(execute.call_args.args[0], "/vmm")
        self.assertEqual(command, [
            "/vmm", "--firmware", "/shared/firmware.fd",
            "--cpus", "boot=2,nested=on", "--memory", "size=2G",
            "--serial", "tty", "--console", "off",
            "--disk", "path=/shared/boot.img,image_type=raw,readonly=on",
            "--platform",
            "system_serial_number=launcher-test,system_version=mshv:,"
            "system_sku_number=ML001+MR001"])

    def test_grub_chain_and_command_line(self):
        config = boot_image.grub_config("mshv.run=token mshv.tests=ML001 rdinit=/init")
        self.assertIn("chainloader /HvLoader.efi lxhvloader.dll", config)
        self.assertIn(r"MSHV_ROOT=\\Windows", config)
        self.assertIn("MSHV_FORCE_NESTED=TRUE", config)
        self.assertIn("if boot; then", config)
        self.assertIn("mshv-boot-error hyper-v-loader", config)
        echoed = [line.split("echo ", 1)[1] for line in config.splitlines() if "echo " in line]
        self.assertTrue(echoed)
        self.assertFalse([line for line in echoed if line.startswith(PROTOCOL_PREFIX + "-")])
        self.assertIn("linux /boot/vmlinuz mshv.run=token mshv.tests=ML001 rdinit=/init", config)
        self.assertIn("initrd /boot/initramfs.cpio.gz", config)

    @unittest.skipUnless(all(shutil.which(tool) for tool in boot_image.IMAGE_TOOLS),
                         "Disk image tools required")
    def test_run_artifacts_follow_default_build_and_explicit_output_directories(self):
        with tempfile.TemporaryDirectory() as temporary, \
             patch.object(boot, "build_image", wraps=boot.build_image) as build:
            root = Path(temporary)
            inputs = boot_inputs(root)
            source = root / "suite"
            private = source / "lib/python/mshv"
            private.mkdir(parents=True)
            for name in ("__init__.py", "suite.py", "boot_image.py", "build.py", "sources.py",
                         "launch.py"):
                shutil.copyfile(ROOT / "lib/python/mshv" / name, private / name)
            vmm = root / "fixture-vmm"
            vmm.write_text(
                f"#!{sys.executable}\n"
                "import signal, sys\n"
                "from pathlib import Path\n"
                "firmware = Path(sys.argv[sys.argv.index('--firmware') + 1])\n"
                "assert sys.argv[sys.argv.index('--disk') + 1] == "
                "f'path={firmware.parent / \"boot.img\"},image_type=raw,readonly=on'\n"
                "platform = sys.argv[sys.argv.index('--platform') + 1]\n"
                "options = dict(word.split('=', 1) for word in platform.split(','))\n"
                "assert options['system_version'].startswith('mshv:')\n"
                "token = (options['system_serial_number']\n"
                "         + options['system_version'].split(':', 1)[1])\n"
                "name = options['system_sku_number'].replace('+', ',')\n"
                "print(f'MSHV-BEGIN {token} mshv-uapi-v1')\n"
                "print(f'MSHV-RUN {token} {name}')\n"
                "print(f'MSHV-RESULT {token} {name} PASS')\n"
                "print(f'MSHV-SUMMARY {token} 1 0 0 0')\n"
                "print(f'MSHV-END {token} 0')\n"
                "print(f'mshv-appliance-stop {token}', flush=True)\n"
                "signal.pause()\n")
            vmm.chmod(0o755)
            for mode in ("default", "build-dir", "output"):
                with self.subTest(mode=mode), \
                     patch.dict(os.environ, {"TARGET": "target"}):
                    suite = load_policy(source)
                    options = [] if mode == "default" else ["--build-dir", "selected-build"]
                    if mode == "output":
                        options.extend(["--output", str(root / "selected diagnostics")])
                    args = appliance.parse_args(suite, [
                        "--kernel", str(inputs["kernel"]),
                        "--initramfs", str(inputs["initramfs"]),
                        "--esp", str(inputs["esp"]),
                        "--firmware", str(inputs["firmware"]),
                        "--vmm", str(vmm), "--jobs", "8", "--repeat", "2", *options])
                    target = source / ("target" if mode == "default" else "selected-build")
                    args.boot_image = boot_image.prepare_image(target / "boot", **inputs)
                    original = (sha256(args.boot_image),
                                args.boot_image.stat().st_mtime_ns)
                    with contextlib.redirect_stdout(io.StringIO()) as captured:
                        status = appliance.launch(suite, args, ["ML001", "MR001"])
                    self.assertEqual(status, 0, captured.getvalue())
                    directory = (root / "selected diagnostics" if mode == "output" else
                                 next((target / "results").iterdir()))
                    report = json.loads((directory / "results.json").read_text())
                    self.assertEqual(len(report["runs"]), 4)
                    self.assertEqual(len({run["run_id"] for run in report["runs"]}), 4)
                    for run in report["runs"]:
                        workspace = directory / f"artifacts/{run['iteration']}-{run['test']}"
                        self.assertEqual(Path(run["workspace"]), workspace)
                        self.assertEqual(Path(run["console"]).parent, directory)
                        self.assertTrue(run["host_shutdown"])
                        output = workspace / "boot"
                        self.assertEqual({path.name for path in output.iterdir()}, {"launch.json"})
                        launch = json.loads((output / "launch.json").read_text())
                        self.assertEqual(launch["run_id"], run["run_id"])
                        self.assertEqual(launch["tests"], [run["test"]])
                        self.assertEqual(launch["image"], str(args.boot_image))
                    self.assertEqual(
                        (sha256(args.boot_image), args.boot_image.stat().st_mtime_ns),
                        original)
                    self.assertEqual(list((target / "boot").glob("*/boot.img")), [args.boot_image])
                    self.assertFalse(list(directory.rglob("boot.img")))
                    self.assertFalse(list(directory.rglob("firmware.fd")))
                    self.assertEqual(report["kernel_sha256"],
                                     sha256(inputs["kernel"]))
                    self.assertEqual(report["initramfs_sha256"],
                                     sha256(inputs["initramfs"]))
                    self.assertFalse((source / "target/nested-hyperv").exists())
                    self.assertFalse((source / "target/image-work").exists())
                    self.assertFalse((target / "mshv").exists())
            self.assertEqual(build.call_count, 2)
