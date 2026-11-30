#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Runner entry points and virtio launch fixtures without VM prerequisites."""

import io
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "lib/python"))
from villain import bootstrap  # noqa: E402
bootstrap.load()
from villain import cli, vmm  # noqa: E402


class ModuleTests(unittest.TestCase):
    def test_entry_points_import_shared_helpers_without_loading_other_executables(self):
        check = (
            "import importlib, sys\n"
            "from unittest.mock import patch\n"
            f"sys.path.insert(0, {str(ROOT / 'lib/python')!r})\n"
            "from villain import bootstrap\n"
            "bootstrap.load()\n"
            "module = {'run': 'runner', 'run-fuzz': 'fuzz', 'run-perf': 'perf'}[sys.argv[1]]\n"
            "entry = vars(importlib.import_module('villain.' + module))\n"
            "from rig import cli as shared, console, execution, images, initramfs, process\n"
            "from villain import cli, vmm\n"
            "assert not any(name.startswith('vv_run') for name in sys.modules)\n"
            "assert entry['images'] is images\n"
            "assert entry['process'] is process\n"
            "if sys.argv[1] == 'run':\n"
            "    assert entry['detect_vmm'] is vmm.detect_vmm\n"
            "    assert entry['print_banner'] is cli.print_banner\n"
            "    assert entry['_canonicalize_tests'] is shared.canonicalize_tests\n"
            "    assert entry['drain_stream'] is console.drain_stream\n"
            "    assert entry['execution'] is execution\n"
            "elif sys.argv[1] == 'run-fuzz':\n"
            "    assert entry['print_banner'] is cli.print_banner\n"
            "    assert entry['execution'] is execution\n"
            "    with patch.object(initramfs, 'build') as build:\n"
            "        entry['build_initramfs']('fuzz', 'archive')\n"
            "        build.assert_called_once_with('fuzz', 'archive', "
            "strip='strip', compresslevel=1)\n"
            "    with patch.object(vmm, 'fetch_kernel', return_value='/cache/kernel') as fetch:\n"
            "        with patch.object(entry['subprocess'], 'run', "
            "side_effect=AssertionError('Another runner must not be executed')):\n"
            "            assert entry['_fetch_kernel']() == '/cache/kernel'\n"
            "        fetch.assert_called_once_with()\n"
            "    with patch.object(vmm, 'fetch_kernel', "
            "side_effect=RuntimeError('Bad checksum')):\n"
            "        try: entry['_fetch_kernel']()\n"
            "        except SystemExit as error: assert str(error) == 'Bad checksum'\n"
            "        else: raise AssertionError('Acquisition error was ignored')\n"
            "    with patch.object(vmm.CloudHypervisor, 'build_launch_cmd', "
            "return_value=['/vmm']) as launch:\n"
            "        command = entry['_fuzz_vmm_cmd']("
            "'/vmm', '/kernel', '/initramfs', '/disk', '/pmem', '/work', 2, '128M')\n"
            "        launch.assert_called_once_with(\n"
            "            vmm.LaunchConfig(cpus=2, memory='128M',\n"
            "                kernel='/kernel', initramfs='/initramfs',\n"
            "                cmdline='console=hvc0 initcall_blacklist=virtio_blk_init'),\n"
            "            memory_hotplug_size='256M', memory_hotplug_method='virtio-mem',\n"
            "            serial='off', console='null', seccomp=False)\n"
            "        assert command[0] == '/vmm' and '--disk' in command\n"
            "else:\n"
            "    assert entry['run_guest'].__defaults__ == (vmm,)\n")
        for entry in ("run", "run-fuzz", "run-perf"):
            with self.subTest(entry=entry):
                result = subprocess.run(
                    [sys.executable, "-c", check, entry],
                    cwd="/", capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_fetch_kernel_utility_prints_only_a_path_or_an_explicit_error(self):
        check = (
            "import sys\n"
            "from unittest.mock import patch\n"
            f"sys.path.insert(0, {str(ROOT / 'lib/python')!r})\n"
            "from villain import bootstrap\n"
            "bootstrap.load()\n"
            "from villain import runner\n"
            "mode = sys.argv[2]\n"
            "options = ({'return_value': '/cache/verified/kernel'} if mode == 'pass' else\n"
            "           {'side_effect': RuntimeError('Kernel checksum failed')})\n"
            "with patch.object(runner, 'fetch_kernel', **options):\n"
            "    sys.exit(runner.entry(['fetch-kernel']))\n")
        for mode in ("pass", "fail"):
            with self.subTest(mode=mode):
                result = subprocess.run(
                    [sys.executable, "-c", check, str(ROOT / "run"), mode],
                    cwd="/", capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0 if mode == "pass" else 1)
                self.assertEqual(result.stdout,
                                 "/cache/verified/kernel\n" if mode == "pass" else "")
                self.assertEqual(result.stderr,
                                 "" if mode == "pass" else "Kernel checksum failed\n")

    def test_sidecar_helpers_import_without_loading_runner_entry_points(self):
        check = (
            "import sys\n"
            "sys.path.insert(0, sys.argv[1] + '/lib/python')\n"
            "from villain import msix_host, scsi_helpers, sidecar_helpers\n"
            "assert msix_host.qmp is sidecar_helpers.qmp\n"
            "assert scsi_helpers.qmp is sidecar_helpers.qmp\n"
            "assert not any(name.startswith('vv_run') for name in sys.modules)\n")
        result = subprocess.run(
            [sys.executable, "-I", "-c", check, str(ROOT)],
            cwd="/", capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_sidecar_loading_does_not_change_module_search_paths(self):
        check = (
            "from pathlib import Path\n"
            "import sys\n"
            "root = Path(sys.argv[1])\n"
            "sys.path.insert(0, str(root / 'lib/python'))\n"
            "from villain import bootstrap\n"
            "bootstrap.load()\n"
            "from villain import runner\n"
            "entry = vars(runner)\n"
            "search_path = list(sys.path)\n"
            "sidecars = sorted((root / 'tests').glob('*/*.py'))\n"
            "assert sidecars\n"
            "for sidecar in sidecars:\n"
            "    entry['_load_sidecar'](str(sidecar))\n"
            "    assert sys.path == search_path, str(sidecar)\n")
        result = subprocess.run(
            [sys.executable, "-I", "-c", check, str(ROOT)],
            cwd="/", capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_backend_detection_is_owned_by_the_shared_module(self):
        for name, backend in (
                ("cloud-hypervisor", vmm.CloudHypervisor),
                ("qemu-system-x86_64", vmm.Qemu),
                ("openvmm", vmm.OpenVmm)):
            with self.subTest(name=name):
                self.assertIs(type(vmm.detect_vmm(name)), backend)
                self.assertEqual(backend.__module__, "villain.vmm")

    def test_banner_uses_the_checkout_binary_without_changing_output(self):
        destination = io.StringIO()
        with patch.object(cli.subprocess, "check_output", return_value=b"banner\n") as run:
            cli.print_banner(destination)
        self.assertEqual(destination.getvalue(), "banner\n")
        run.assert_called_once_with(
            [str(ROOT / "target/init"), "--banner"], stderr=subprocess.DEVNULL)


class LaunchCommandTests(unittest.TestCase):
    def test_qemu_launch_adapters_preserve_explicit_aarch64_platform_options(self):
        config = vmm.LaunchConfig(
            cpus=2, memory="256M", kernel=Path("/kernel"), initramfs=Path("/initramfs"))
        for backend_type in (vmm.Qemu, vmm.QemuMicrovm):
            with self.subTest(backend=backend_type.name), \
                 patch.object(vmm.platform, "machine", return_value="aarch64"):
                command = backend_type("/vmm").build_launch_cmd(
                    config, kvm=True, nographic=True, no_reboot=True)
                expected = ["/vmm", "-M", "virt", "-cpu", "host"]
                if backend_type is vmm.QemuMicrovm:
                    expected += ["-global", "virtio-mmio.force-legacy=false"]
                expected += [
                    "-enable-kvm", "-kernel", "/kernel", "-initrd", "/initramfs",
                    "-nographic", "-no-reboot", "-m", "256M", "-smp", "2"]
                self.assertEqual(command, expected)

    def test_all_virtio_builders_delegate_boot_and_resource_configuration(self):
        for backend_type in (vmm.CloudHypervisor, vmm.Qemu, vmm.QemuMicrovm, vmm.OpenVmm):
            with self.subTest(backend=backend_type.name), \
                 patch.object(vmm.platform, "machine", return_value="x86_64"):
                backend = backend_type("/vmm")
                with patch.object(backend, "build_launch_cmd", return_value=["/vmm"]) as launch:
                    command = backend.build_cmd(
                        "/kernel", "/initramfs", "/disk.raw", "console=ttyS0",
                        {"cpus": 2, "memory": "128M", "fuzz_device": "rng", "mmio_device": "rng"})
                launch.assert_called_once()
                self.assertEqual(launch.call_args.args, (vmm.LaunchConfig(
                    cpus=1 if backend_type is vmm.QemuMicrovm else 2, memory="128M",
                    kernel="/kernel", initramfs="/initramfs", cmdline="console=ttyS0"),))
                for flag in ("--kernel", "--cpus", "--memory", "-kernel", "-m", "-smp", "-k", "-p"):
                    self.assertNotIn(flag, command)

    def test_ch_virtio_builder_enables_acpi_on_aarch64(self):
        for arch in ("x86_64", "aarch64"):
            for cmdline in ("console=ttyAMA0 vv.transport=pci vv.test=B0201", "", None):
                with self.subTest(arch=arch, cmdline=cmdline), \
                     patch.object(vmm.platform, "machine", return_value=arch):
                    command = vmm.CloudHypervisor("/vmm").build_cmd(
                        "/kernel", "/initramfs", "/disk.raw", cmdline, {"fuzz_device": "rng"})
                    actual = (command[command.index("--cmdline") + 1]
                              if "--cmdline" in command else None)
                    expected = cmdline
                    if arch == "aarch64":
                        expected = f"{cmdline} acpi=on" if cmdline else "acpi=on"
                    self.assertEqual(actual, expected)

    def test_ch_virtio_builder_preserves_explicit_acpi_arguments(self):
        for cmdline in ("acpi=off console=ttyAMA0", "console=ttyAMA0 acpi=force",
                        "console=ttyAMA0\tacpi=on vv.test=probe"):
            with self.subTest(cmdline=cmdline), \
                 patch.object(vmm.platform, "machine", return_value="aarch64"):
                command = vmm.CloudHypervisor("/vmm").build_cmd(
                    "/kernel", "/initramfs", "/disk.raw", cmdline, {"fuzz_device": "rng"})
                self.assertEqual(command[command.index("--cmdline") + 1], cmdline)

    def test_virtio_builder_preserves_queue_limits_and_fixture_configuration(self):
        backend = vmm.CloudHypervisor("/vmm")
        options = {
            "cpus": 1, "memory": "256M", "blk_queues": 8, "net_queues": 4,
            "pmem_path": "/pmem", "fs_socket": "/fs", "api_socket": "/api"}
        with patch.dict(os.environ, {"VV_CH_DEBUG": ""}), \
             patch.object(backend, "_next_cid", return_value=23):
            command = backend.build_cmd(
                "/kernel", "/initramfs", "/disk.raw", "console=ttyS0", options)
        self.assertEqual(command, [
            "/vmm", "--kernel", "/kernel", "--initramfs", "/initramfs",
            "--cmdline", "console=ttyS0", "--cpus", "boot=8",
            "--memory", "size=256M,shared=on,hotplug_size=256M,hotplug_method=virtio-mem",
            "--serial", "tty", "--console", "null", "--seccomp", "false",
            "--disk", "path=/disk.raw,image_type=raw,num_queues=8,iommu=virtio",
            "--net", "tap=,num_queues=4", "--vsock", "cid=23,socket=/disk.vsock",
            "--balloon", "size=0", "--watchdog", "--rng", "src=/dev/urandom",
            "--pmem", "file=/pmem,size=128M,discard_writes=on",
            "--fs", "tag=vvfs,socket=/fs,num_queues=1,queue_size=128",
            "--api-socket", "path=/api"])
        self.assertEqual(options["cpus"], 1)


if __name__ == "__main__":
    unittest.main()
