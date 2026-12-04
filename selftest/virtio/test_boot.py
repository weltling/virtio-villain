# SPDX-License-Identifier: Apache-2.0
"""UEFI preparation and MSHV selection for the Virtio appliance."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from virtio import boot, vmm

ROOT = Path(__file__).resolve().parents[2]


class BootTests(unittest.TestCase):
    def test_qemu_and_ch_uefi_keep_boot_storage_out_of_test_fixtures(self):
        for backend in (vmm.Qemu("/qemu"), vmm.CloudHypervisor("/ch")):
            for device in ("blk", "rng"):
                with self.subTest(backend=backend.name, device=device), \
                     tempfile.TemporaryDirectory() as work:
                    esp = Path(work)
                    (esp / "EFI/BOOT").mkdir(parents=True)
                    (esp / "EFI/BOOT/BOOTX64.EFI").write_bytes(b"loader")
                    options = {"boot": "uefi", "firmware": "/firmware", "esp": str(esp),
                               "fuzz_device": device, "vsock_enabled": False}
                    cmdline = "console=ttyS0 vv.test=B0001,B0002"
                    with patch.object(boot.platform, "machine", return_value="x86_64"), \
                         patch.object(boot.boot, "build_image",
                                      return_value=esp / "boot.img") as build:
                        with boot.prepare(backend, "/kernel", "/archive",
                                          cmdline, options) as launch:
                            command = backend.build_cmd(
                                "/kernel", "/archive", "/test.raw", cmdline, launch)
                    self.assertNotIn("/kernel", command)
                    self.assertNotIn("/archive", command)
                    if backend.name == "qemu":
                        self.assertIn("-bios", command)
                        self.assertIn("qemu-xhci,id=vvboot-usb", command)
                        self.assertIn(
                            "usb-storage,drive=vvboot,bus=vvboot-usb.0,bootindex=0", command)
                        self.assertEqual(build.call_args.args[3], cmdline)
                        fixtures = [arg for arg in command if arg.startswith("virtio-blk")]
                        self.assertEqual(len(fixtures), int(device == "blk"))
                    else:
                        self.assertIn("--firmware", command)
                        self.assertEqual(command.count("--disk"), 1)
                        self.assertIn(f"path={esp / 'boot.img'},image_type=raw,"
                                      "readonly=on,id=vvboot,pci_device_id=31", command)
                        fixtures = [arg for arg in command if arg.startswith("path=/test.raw,")]
                        self.assertEqual(len(fixtures), int(device == "blk"))
                        if fixtures:
                            self.assertTrue(fixtures[0].endswith(",id=_disk0"))
                        self.assertEqual(build.call_args.args[3],
                                         "vv.boot_pci=0000:00:1f.0 " + cmdline)

    def test_uefi_keeps_selection_and_test_disk_separate_and_cleans_up(self):
        for accelerator in ("kvm", "mshv"):
            with self.subTest(accelerator=accelerator), tempfile.TemporaryDirectory() as work:
                esp = Path(work) / "esp"
                (esp / "EFI/BOOT").mkdir(parents=True)
                loader = esp / "EFI/BOOT/BOOTX64.EFI"
                loader.write_bytes(b"loader")
                options = {"boot": "uefi", "firmware": "/firmware", "esp": str(esp),
                           "accel": accelerator, "fuzz_device": "blk"}
                backend = vmm.OpenVmm("/openvmm")
                command_line = "console=ttyS0 vv.test=B0001,B0002 vv.wait_scale=2"
                image_path = None

                def build(output, *args, **kwargs):
                    output.mkdir()
                    (output / "boot.img").write_bytes(b"image")
                    return output / "boot.img"

                with patch.object(boot.platform, "machine", return_value="x86_64"), \
                     patch.object(boot.boot, "build_image", side_effect=build) as prepare:
                    with boot.prepare(backend, "/kernel", "/archive",
                                      command_line, options) as launch:
                        image_path = Path(launch["boot_disk"])
                        self.assertTrue(image_path.exists())
                        command = backend.build_cmd(
                            "/kernel", "/archive", "/test.raw", command_line, launch)
                        self.assertEqual(command[command.index("--hypervisor") + 1], accelerator)
                        self.assertIn(f"file:{image_path},ro", command)
                        self.assertIn("file:/test.raw,pcie_port=disk", command)
                        self.assertTrue(any(value.startswith("firmware=") for value in command))
                        for flag in ("-k", "-r", "-c"):
                            self.assertNotIn(flag, command)
                        self.assertEqual(prepare.call_args.args[3], command_line)
                        self.assertEqual(prepare.call_args.kwargs["files"],
                                         {"EFI/BOOT/BOOTX64.EFI": loader})
                self.assertFalse(image_path.parent.exists())
                self.assertNotIn("boot_disk", options)

    def test_failed_image_preparation_cleans_its_directory(self):
        with tempfile.TemporaryDirectory() as work:
            esp = Path(work)
            (esp / "EFI/BOOT").mkdir(parents=True)
            (esp / "EFI/BOOT/BOOTX64.EFI").write_bytes(b"loader")
            options = {"boot": "uefi", "firmware": "/firmware", "esp": str(esp)}
            with patch.object(boot.platform, "machine", return_value="x86_64"), \
                 patch.object(boot.boot, "build_image",
                              side_effect=RuntimeError("failed")) as build:
                with self.assertRaisesRegex(RuntimeError, "failed"):
                    with boot.prepare(vmm.OpenVmm("/vmm"), "/kernel", "/archive", "", options):
                        self.fail("A failed image must not launch")
                self.assertFalse(build.call_args.args[0].parent.exists())

    def test_invalid_boot_combinations_fail_before_building(self):
        for backend, options in (
                (vmm.OpenVmm("/vmm"), {"accel": "mshv"}),
                (vmm.OpenVmm("/vmm"), {"boot": "uefi"}),
                (vmm.OpenVmm("/vmm"), {"firmware": "/firmware"}),
                (vmm.QemuMicrovm("/vmm"), {"boot": "uefi", "firmware": "/firmware", "esp": "/esp"}),
                (vmm.Qemu("/vmm"),
                 {"boot": "uefi", "firmware": "/firmware",
                  "esp": "/esp", "accel": "mshv"})):
            with self.subTest(backend=backend.name, options=options):
                with self.assertRaises(ValueError):
                    boot.validate_options(backend, options)


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class BootPciTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.build.cleanup)
        cls.binary = Path(cls.build.name) / "test"
        subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections",
             "-I", str(ROOT / "include"), '-DRIG_TAG="vv"',
             "-Wl,--gc-sections,--wrap=fopen,--wrap=opendir",
             "-o", str(cls.binary), str(ROOT / "selftest/virtio/test_boot_pci.c"),
             str(ROOT / "lib/virtio/virtio_pci.c"), str(ROOT / "lib/rig/pci.c")],
            check=True, capture_output=True, text=True)

    def discover(self, cmdline, devices, expected, skip="-"):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "cmdline").write_text(cmdline + "\n")
            for bdf in devices:
                device = root / bdf
                device.mkdir()
                (device / "vendor").write_text("0x1af4\n")
                (device / "device").write_text("0x1042\n")
            return subprocess.run(
                [str(self.binary), str(root), expected, skip],
                capture_output=True, text=True, timeout=10)

    def test_boot_device_is_never_a_normal_or_hotplug_fixture(self):
        boot = "0000:00:1f.0"
        fixture = "0000:00:02.0"
        added = "0000:00:03.0"
        cases = [
            ("", [boot], boot, "-"),
            (f"vv.boot_pci={boot}", [boot], "-", "-"),
            (f"vv.boot_pci={boot}", [boot, fixture], fixture, "-"),
            (f"vv.boot_pci={boot}", [boot, fixture], "-", fixture),
            (f"vv.boot_pci={boot}", [boot, fixture, added], added, fixture),
        ]
        for cmdline, devices, expected, skip in cases:
            with self.subTest(cmdline=cmdline, devices=devices, skip=skip):
                result = self.discover(cmdline, devices, expected, skip)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_invalid_boot_address_fails_explicitly(self):
        result = self.discover("vv.boot_pci=invalid", ["0000:00:1f.0"], "-")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Invalid vv.boot_pci", result.stderr)
