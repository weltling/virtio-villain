#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Shared runner primitives and launch arguments without VM prerequisites."""

import io
from concurrent.futures import Future, ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "lib/python"))
from rig import cli, console, execution, images, process, vmm  # noqa: E402

TEST_IMAGE_SIZE = 16 * 1024 * 1024


class CliTests(unittest.TestCase):
    def test_test_ids_resolve_to_registered_spelling_in_request_order(self):
        self.assertEqual(
            cli.canonicalize_tests(["ex002", "EX001", "missing", "eX002"],
                                   ["Ex001", "EX002"]),
            (["EX002", "Ex001", "EX002"], ["missing"]))

    def test_memory_sizes_use_single_uppercase_units(self):
        for value, expected in (("512m", "512M"), ("256MB", "256M"), (" 1GiB ", "1G"),
                                ("2048", "2048")):
            with self.subTest(value=value):
                self.assertEqual(cli.normalize_memory(value), expected)


class LaunchCommandTests(unittest.TestCase):
    def test_portable_direct_boot_configuration_works_across_all_backends(self):
        config = vmm.LaunchConfig(
            cpus=2, memory="256M", kernel=Path("/kernel"),
            initramfs=Path("/initramfs"), cmdline="console=ttyS0")
        expected = (
            (vmm.CloudHypervisor, [
                "/vmm", "--kernel", "/kernel", "--initramfs", "/initramfs",
                "--cmdline", "console=ttyS0", "--cpus", "boot=2", "--memory", "size=256M"]),
            (vmm.Qemu, [
                "/vmm", "-kernel", "/kernel", "-initrd", "/initramfs",
                "-append", "console=ttyS0", "-m", "256M", "-smp", "2"]),
            (vmm.QemuMicrovm, [
                "/vmm", "-M", "microvm,rtc=off",
                "-kernel", "/kernel", "-initrd", "/initramfs",
                "-append", "console=ttyS0", "-m", "256M", "-smp", "2"]),
            (vmm.OpenVmm, [
                "/vmm", "-k", "/kernel", "-r", "/initramfs",
                "-c", "console=ttyS0", "-m", "256M", "-p", "2"]))
        for backend_type, command in expected:
            with self.subTest(backend=backend_type.name), \
                 patch.object(vmm.platform, "machine", return_value="x86_64"):
                self.assertEqual(backend_type("/vmm").build_launch_cmd(config), command)

    def test_portable_settings_reject_backend_cpu_syntax_and_invalid_resources(self):
        for cpus in ("boot=2", 0, -1, True):
            with self.subTest(cpus=cpus), self.assertRaisesRegex(ValueError, "CPU count"):
                vmm.LaunchConfig(cpus=cpus, memory="256M")
        for memory in ("", " ", None):
            with self.subTest(memory=memory), self.assertRaisesRegex(ValueError, "Memory size"):
                vmm.LaunchConfig(cpus=2, memory=memory)

    def test_backend_launch_support_must_be_explicit(self):
        config = vmm.LaunchConfig(cpus=2, memory="256M")
        with self.assertRaisesRegex(NotImplementedError, "launch command building"):
            vmm.VmmBackend("/unknown-vmm").build_launch_cmd(config)
        config = vmm.LaunchConfig(cpus=2, memory="256M", firmware=Path("/firmware"),
                                  boot_disk=Path("/disk"))
        with patch.object(vmm.platform, "machine", return_value="x86_64"), \
             self.assertRaisesRegex(ValueError, "qemu-mmio firmware is not supported"):
            vmm.QemuMicrovm("/vmm").build_launch_cmd(config)

    def test_firmware_boot_disk_and_smbios_identity_on_every_firmware_backend(self):
        identity = vmm.SmbiosIdentity("serial", "ex:rest", "EX001+EX002")
        config = vmm.LaunchConfig(cpus=2, memory="2G", firmware=Path("/firmware.fd"),
                                  boot_disk=Path("/boot.img"), smbios=identity)
        with patch.object(vmm.platform, "machine", return_value="x86_64"):
            self.assertEqual(vmm.CloudHypervisor("/vmm").build_launch_cmd(
                config, nested=True, serial="tty", console="off"), [
                "/vmm", "--firmware", "/firmware.fd", "--cpus", "boot=2,nested=on",
                "--memory", "size=2G", "--serial", "tty", "--console", "off",
                "--disk", "path=/boot.img,image_type=raw,readonly=on",
                "--platform", "system_serial_number=serial,system_version=ex:rest,"
                "system_sku_number=EX001+EX002"])
            self.assertEqual(vmm.Qemu("/vmm").build_launch_cmd(config), [
                "/vmm", "-bios", "/firmware.fd", "-m", "2G", "-smp", "2",
                "-drive", "file=/boot.img,format=raw,if=virtio,readonly=on",
                "-smbios", "type=1,serial=serial,version=ex:rest,sku=EX001+EX002"])
            self.assertEqual(vmm.OpenVmm("/vmm").build_launch_cmd(
                config, hypervisor="kvm", serial="stderr", exit_on_guest_end=True,
                crash_exit_code=1), [
                "/vmm", "--hypervisor", "kvm", "-m", "2G", "-p", "2", "--com1", "stderr",
                "--uefi", "firmware=/firmware.fd,console=com1", "--disk", "file:/boot.img,ro",
                "--smbios", "type=1,serial=serial,version=ex:rest,sku=EX001+EX002",
                "--guest-shutdown-action", "exit", "--guest-reset-action", "exit",
                "--guest-crash-action", "exit:1"])

    def test_boot_modes_and_smbios_strings_are_validated(self):
        with self.assertRaisesRegex(ValueError, "either direct kernel boot or firmware"):
            vmm.LaunchConfig(cpus=1, memory="1G", kernel="/kernel", firmware="/firmware")
        with self.assertRaisesRegex(ValueError, "SmbiosIdentity"):
            vmm.LaunchConfig(cpus=1, memory="1G", smbios=("serial", "version", "sku"))
        for value in ("a,b", "a=b", "a\nb", "a\0b", 1):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "SMBIOS"):
                vmm.SmbiosIdentity(value, "version", "sku")

    def test_backend_detection_from_executable_names(self):
        for binary, name in (
                ("/opt/cloud-hypervisor", "ch"), ("ch", "ch"),
                ("qemu-system-x86_64", "qemu"), ("/build/openvmm", "openvmm"),
                ("/usr/bin/unknown", None)):
            with self.subTest(binary=binary):
                self.assertEqual(vmm.detect(binary), name)
                if name is not None:
                    self.assertEqual(vmm.BACKENDS[name].name, name)

    def test_qemu_firmware_launch_has_no_direct_boot_or_virtio_fixtures(self):
        config = vmm.LaunchConfig(cpus=2, memory="256M", firmware=Path("/firmware"))
        with patch.object(vmm.platform, "machine", return_value="x86_64"):
            command = vmm.Qemu("/vmm").build_launch_cmd(config)
        self.assertEqual(command, [
            "/vmm", "-bios", "/firmware", "-m", "256M", "-smp", "2"])

    def test_firmware_launch_has_no_implicit_virtio_fixtures_or_host_policy(self):
        backend = vmm.CloudHypervisor("/vmm")
        command = backend.build_launch_cmd(
            vmm.LaunchConfig(cpus=2, memory="2G", firmware=Path("/boot/firmware.fd")),
            nested=True, serial="tty", console="off")
        self.assertEqual(command, [
            "/vmm", "--firmware", "/boot/firmware.fd",
            "--cpus", "boot=2,nested=on", "--memory", "size=2G",
            "--serial", "tty", "--console", "off"])

    def test_direct_boot_and_optional_debug_and_seccomp_are_explicit(self):
        backend = vmm.CloudHypervisor("/vmm")
        for seccomp in (False, True):
            with self.subTest(seccomp=seccomp):
                command = backend.build_launch_cmd(
                    vmm.LaunchConfig(
                        cpus=1, memory="128M", kernel=Path("/kernel"),
                        initramfs=Path("/initramfs"), cmdline="console=ttyS0"),
                    serial="off", console="null", seccomp=seccomp, debug=True)
                self.assertEqual(command, [
                    "/vmm", "-vv", "--kernel", "/kernel", "--initramfs", "/initramfs",
                    "--cmdline", "console=ttyS0", "--cpus", "boot=1",
                    "--memory", "size=128M", "--serial", "off", "--console", "null",
                    "--seccomp", "true" if seccomp else "false"])
                self.assertTrue(all(isinstance(argument, str) for argument in command))


class ImageTests(unittest.TestCase):
    def test_raw_creation_has_exact_size_and_zero_contents_without_external_tools(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "disk.raw"
            for size in (0, 1, TEST_IMAGE_SIZE):
                with self.subTest(size=size), patch.object(images.subprocess, "run") as run:
                    self.assertIsNone(images.create(path, size))
                    self.assertEqual(path.stat().st_size, size)
                    with path.open("rb") as stream:
                        self.assertEqual(stream.read(4096), bytes(min(size, 4096)))
                        stream.seek(max(0, size - 4096))
                        self.assertEqual(stream.read(), bytes(min(size, 4096)))
                    run.assert_not_called()

    def test_raw_replacement_does_not_retain_old_bytes(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "disk.raw"
            path.write_bytes(b"old contents")
            images.create_raw(path, 8)
            self.assertEqual(path.read_bytes(), bytes(8))

    def test_exclusive_raw_creation_preserves_existing_files(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "disk.raw"
            images.create_raw(path, 8, exclusive=True)
            path.write_bytes(b"retained contents")
            with self.assertRaises(FileExistsError):
                images.create_raw(path, 16, exclusive=True)
            self.assertEqual(path.read_bytes(), b"retained contents")

    def test_invalid_sizes_and_formats_fail_before_modifying_files(self):
        with tempfile.TemporaryDirectory() as work, \
             patch.object(images.subprocess, "run") as run:
            path = Path(work) / "disk.raw"
            path.write_bytes(b"retained contents")
            for size in (-1, 1.5, True):
                for image_format in images.FORMATS:
                    with self.subTest(size=size, image_format=image_format), \
                         self.assertRaisesRegex(ValueError, "Image size"):
                        images.create(path, size, image_format)
            with self.assertRaisesRegex(ValueError, "Unsupported disk image format"):
                images.create(path, 16, "unknown")
            self.assertEqual(path.read_bytes(), b"retained contents")
            run.assert_not_called()

    def test_container_commands_preserve_formats_sizes_and_fixed_vhd(self):
        for image_format, qemu_format in (("qcow2", "qcow2"), ("vhd", "vpc"), ("vhdx", "vhdx")):
            with self.subTest(image_format=image_format), \
                 patch.object(images.subprocess, "run") as run:
                path = Path(f"disk.{image_format}")
                images.create(path, TEST_IMAGE_SIZE, image_format)
                command = ["qemu-img", "create", "-f", qemu_format]
                if image_format == "vhd":
                    command += ["-o", "subformat=fixed"]
                command += [str(path), str(TEST_IMAGE_SIZE)]
                run.assert_called_once_with(command, check=True, capture_output=True)

    def test_filesystem_and_external_tool_errors_are_not_hidden(self):
        denied = PermissionError("Image is not writable")
        with patch("builtins.open", side_effect=denied), \
             self.assertRaises(PermissionError) as caught:
            images.create_raw("/disk.raw", 16)
        self.assertIs(caught.exception, denied)
        for error in (FileNotFoundError("qemu-img is missing"),
                      subprocess.CalledProcessError(1, ["qemu-img"], stderr=b"Disk error")):
            with self.subTest(error=type(error).__name__), \
                 patch.object(images.subprocess, "run", side_effect=error), \
                 self.assertRaises(type(error)) as caught:
                images.create("/disk.qcow2", 16, "qcow2")
            self.assertIs(caught.exception, error)

    @unittest.skipUnless(shutil.which("qemu-img"), "qemu-img required")
    def test_native_formats_preserve_capacity_and_subformats(self):
        with tempfile.TemporaryDirectory() as work:
            for image_format, qemu_format in (
                    ("raw", "raw"), ("qcow2", "qcow2"), ("vhd", "vpc"), ("vhdx", "vhdx")):
                with self.subTest(image_format=image_format):
                    path = Path(work) / f"disk.{image_format}"
                    reference = Path(work) / f"reference.{image_format}"
                    size = TEST_IMAGE_SIZE
                    images.create(path, size, image_format)
                    if image_format == "raw":
                        with reference.open("wb") as stream:
                            stream.truncate(size)
                    else:
                        command = ["qemu-img", "create", "-f", qemu_format]
                        if image_format == "vhd":
                            command += ["-o", "subformat=fixed"]
                        subprocess.run(command + [str(reference), str(size)],
                                       check=True, capture_output=True)
                    info = json.loads(subprocess.check_output([
                        "qemu-img", "info", "-f", qemu_format, "--output=json", str(path)]))
                    expected = json.loads(subprocess.check_output([
                        "qemu-img", "info", "-f", qemu_format, "--output=json", str(reference)]))
                    self.assertEqual(info["format"], qemu_format)
                    self.assertEqual(info["virtual-size"], expected["virtual-size"])
                    self.assertEqual(path.stat().st_size, reference.stat().st_size)
                    if image_format == "vhd":
                        with path.open("rb") as stream:
                            stream.seek(-512, os.SEEK_END)
                            footer = stream.read(512)
                        self.assertEqual(footer[:8], b"conectix")
                        self.assertEqual(struct.unpack_from(">I", footer, 60)[0], 2)


class ConsoleTests(unittest.TestCase):
    def test_redirected_output_leaves_the_input_terminal_untouched(self):
        with patch.object(console.sys, "stdout", io.StringIO()), \
             patch.object(console.termios, "tcgetattr") as get_attributes, \
             patch.object(console.termios, "tcsetattr") as set_attributes:
            console.restore_terminal(console.save_terminal())
        get_attributes.assert_not_called()
        set_attributes.assert_not_called()

    def test_terminal_restoration_does_not_wait_for_output_to_drain(self):
        saved = [1, 2, 3, 4, 5, 6, []]
        restored = []

        def set_attributes(fd, action, attributes):
            if action != console.termios.TCSANOW:
                raise TimeoutError("Terminal output is blocked")
            restored.append((fd, attributes))

        with patch.object(console.sys, "stdin") as stdin, \
             patch.object(console.sys, "stdout") as stdout, \
             patch.object(console.termios, "tcgetattr", return_value=saved), \
             patch.object(console.termios, "tcsetattr", side_effect=set_attributes):
            stdin.fileno.return_value = 10
            stdout.isatty.return_value = True
            console.restore_terminal(console.save_terminal())
        self.assertEqual(restored, [(10, saved)])

    def test_file_following_retains_split_utf8_and_the_final_bytes(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "console"
            path.write_bytes(b"First \xe2")
            destination = io.StringIO()
            follower = console.FileFollower(path, destination)
            follower.pump()
            self.assertEqual(destination.getvalue(), "First ")
            with path.open("ab") as stream:
                stream.write(b"\x82\xac\nLast \xff")
            follower.close()
            self.assertEqual(destination.getvalue(), "First \u20ac\nLast \ufffd")
            self.assertTrue(follower.stream.closed)
            self.assertEqual(path.read_bytes(), b"First \xe2\x82\xac\nLast \xff")

    def test_file_following_preserves_raw_console_bytes(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "console"
            content = b"Guest \xff\x00\n" * 1000
            path.write_bytes(content)
            destination = Mock()
            destination.buffer = io.BytesIO()
            follower = console.FileFollower(path, destination)
            follower.pump()
            follower.close()
            self.assertEqual(destination.buffer.getvalue(), content)
            destination.write.assert_not_called()

    def test_file_follower_closes_the_log_when_output_fails(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "console"
            path.write_bytes(b"Guest output\n")

            class BrokenOutput(io.StringIO):
                def write(self, text):
                    raise OSError("Console sink failed")

            follower = console.FileFollower(path, BrokenOutput())
            with self.assertRaisesRegex(OSError, "Console sink failed"):
                follower.close()
            self.assertTrue(follower.stream.closed)
            self.assertEqual(path.read_bytes(), b"Guest output\n")

    def test_drain_retains_bytes_and_streams_diagnostics_without_rewriting(self):
        content = b"diagnostic\xff\n" * 600
        captured = []
        live = io.BytesIO()
        with patch.object(console.sys, "stderr") as stderr:
            stderr.buffer = live
            console.drain_stream(io.BytesIO(content), captured, True)
        self.assertEqual(b"".join(captured), content)
        self.assertEqual(live.getvalue(), content)
        self.assertEqual(
            console.merge_streams("EX-RESULT token EX001 PASS\n", captured),
            "EX-RESULT token EX001 PASS\n\n" + content.decode(errors="replace"))

    def test_separate_capture_keeps_guest_markers_intact(self):
        guest = b"EX-RESULT token EX001 PASS\n" * 1000
        diagnostic = b"VMM diagnostic\n" * 1000
        command = [
            sys.executable, "-c",
            "import os\n"
            "for _ in range(1000):\n"
            "    os.write(1, b'EX-RESULT token EX001 PASS\\n')\n"
            "    os.write(2, b'VMM diagnostic\\n')\n"]
        with subprocess.Popen(
                command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, start_new_session=True) as child:
            errors = []
            reader = threading.Thread(
                target=console.drain_stream, args=(child.stderr, errors, False))
            reader.start()
            try:
                output = child.stdout.read()
                child.wait(timeout=5)
            finally:
                if child.poll() is None:
                    process.kill_process(child)
                reader.join(timeout=5)
            self.assertFalse(reader.is_alive())
            self.assertEqual(output, guest)
            self.assertEqual(b"".join(errors), diagnostic)


class ProcessTests(unittest.TestCase):
    def watched(self, script, timeout, enough=b"done"):
        proc = subprocess.Popen([sys.executable, "-c", script], stdout=subprocess.PIPE)
        self.addCleanup(proc.stdout.close)
        seen, kills = [], []

        def on_chunk(chunk):
            seen.append(chunk)
            return enough in b"".join(seen)

        def kill(target):
            kills.append(target.pid)
            target.kill()

        start = time.monotonic()
        timed_out = process.watch(proc, timeout, on_chunk, kill)
        return timed_out, b"".join(seen), kills, time.monotonic() - start

    def test_watch_stops_once_the_caller_has_enough(self):
        timed_out, output, kills, elapsed = self.watched(
            "import sys, time; print('done', flush=True); time.sleep(30)", 30)
        self.assertFalse(timed_out)
        self.assertEqual(output, b"done\n")
        self.assertEqual(len(kills), 1)
        self.assertLess(elapsed, 10)

    def test_watch_reports_the_deadline(self):
        timed_out, output, kills, _ = self.watched(
            "import time; print('partial', flush=True); time.sleep(30)", 0.3)
        self.assertTrue(timed_out)
        self.assertEqual(output, b"partial\n")
        self.assertEqual(len(kills), 1)

    def test_watch_lets_a_process_exit_on_its_own(self):
        timed_out, output, kills, _ = self.watched("print('bye')", 30)
        self.assertEqual((timed_out, output, kills), (False, b"bye\n", []))

    def test_capture_preserves_streams_exit_status_and_an_isolated_session(self):
        command = [
            sys.executable, "-c",
            "import os\n"
            "os.write(1, b'guest\\xff\\n' * 20000)\n"
            "os.write(2, b'diagnostic\\xfe\\n' * 20000)\n"
            "print(os.getsid(0) == os.getpid(), flush=True)\n"
            "raise SystemExit(3)\n"]
        result = process.capture(command, timeout=5)
        self.assertEqual(result.args, command)
        self.assertEqual(result.returncode, 3)
        self.assertEqual(result.stdout, b"guest\xff\n" * 20000 + b"True\n")
        self.assertEqual(result.stderr, b"diagnostic\xfe\n" * 20000)

    def test_capture_timeout_retains_both_streams_and_reaps_the_process_group(self):
        script = (
            "import ctypes, os, signal, subprocess, sys\n"
            "from rig import process\n"
            "PR_SET_CHILD_SUBREAPER = 36\n"
            "assert ctypes.CDLL(None, use_errno=True).prctl("
            "PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0\n"
            "code = (\n"
            "    'import os, signal, subprocess, sys\\n'\n"
            "    'child = subprocess.Popen([sys.executable, \"-c\", '\n"
            "    '\"import signal\\\\nsignal.pause()\\\\n\"])\\n'\n"
            "    'print(child.pid, flush=True)\\n'\n"
            "    'os.write(2, b\"diagnostic before timeout\\\\n\")\\n'\n"
            "    'signal.pause()\\n')\n"
            "try:\n"
            "    process.capture([sys.executable, '-u', '-c', code], timeout=1)\n"
            "except subprocess.TimeoutExpired as error:\n"
            "    pid = int(error.stdout)\n"
            "    assert error.stderr == b'diagnostic before timeout\\n'\n"
            "    reaped, status = os.waitpid(pid, 0)\n"
            "    assert reaped == pid and os.waitstatus_to_exitcode(status) == -signal.SIGKILL\n"
            "    assert not process._live_procs\n"
            "else:\n"
            "    raise AssertionError('The deadline was ignored')\n")
        environment = dict(os.environ, PYTHONPATH=str(ROOT / "lib/python"))
        result = subprocess.run(
            [sys.executable, "-c", script], env=environment,
            capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_private_terminal_is_owned_by_the_child_and_parent_descriptors_close(self):
        descriptors = []
        openpty = process.pty.openpty

        def terminal():
            pair = openpty()
            descriptors.extend(pair)
            return pair

        command = [
            sys.executable, "-c",
            "import os\n"
            "with open('/dev/tty', 'rb') as terminal:\n"
            "    print(os.isatty(0), os.isatty(terminal.fileno()))\n"]
        with patch.object(process.pty, "openpty", side_effect=terminal):
            result = process.capture(command, terminal=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"True True\n")
        self.assertEqual(len(descriptors), 2)
        for descriptor in descriptors:
            with self.assertRaises(OSError):
                os.fstat(descriptor)

    def test_spawn_failure_closes_private_terminal_descriptors(self):
        descriptors = []
        openpty = process.pty.openpty

        def terminal():
            pair = openpty()
            descriptors.extend(pair)
            return pair

        with patch.object(process.pty, "openpty", side_effect=terminal), \
             self.assertRaises(FileNotFoundError):
            process.capture(["/nonexistent-villain-executable"], terminal=True)
        self.assertEqual(len(descriptors), 2)
        for descriptor in descriptors:
            with self.assertRaises(OSError):
                os.fstat(descriptor)

    def test_capture_interrupt_and_read_error_kill_and_unregister_the_child(self):
        popen = subprocess.Popen
        for error in (KeyboardInterrupt(), OSError("Capture failed")):
            children = []

            def launch(*args, **kwargs):
                child = popen(*args, **kwargs)
                children.append(child)
                return child

            with self.subTest(error=type(error).__name__), \
                 patch.object(process.subprocess, "Popen", side_effect=launch), \
                 patch.object(popen, "communicate", side_effect=error), \
                 self.assertRaises(type(error)):
                process.capture([sys.executable, "-c", "import signal\nsignal.pause()\n"])
            self.assertEqual(len(children), 1)
            child = children[0]
            self.assertEqual(child.poll(), -signal.SIGKILL)
            self.assertNotIn(child, process._live_procs)
            self.assertTrue(child.stdout.closed)
            self.assertTrue(child.stderr.closed)

    def test_stopped_work_never_spawns_a_process_or_terminal(self):
        stop = threading.Event()
        stop.set()
        with patch.object(process.subprocess, "Popen") as popen, \
             patch.object(process.pty, "openpty") as openpty, \
             self.assertRaises(KeyboardInterrupt):
            process.capture(["unused"], terminal=True, stop=stop)
        popen.assert_not_called()
        openpty.assert_not_called()

    def test_stop_during_spawn_reaps_the_child_before_yielding(self):
        stop = threading.Event()
        children = []
        register = process.register_process

        def registered(child, **kwargs):
            register(child, **kwargs)
            children.append(child)
            stop.set()

        with patch.object(process, "register_process", side_effect=registered), \
             self.assertRaises(KeyboardInterrupt):
            process.capture(
                [sys.executable, "-c", "import signal\nsignal.pause()\n"], stop=stop)
        self.assertEqual(len(children), 1)
        self.assertEqual(children[0].poll(), -signal.SIGKILL)
        self.assertNotIn(children[0], process._live_procs)

    def test_inherited_session_cleanup_never_signals_the_parent_process_group(self):
        with patch.object(process.os, "killpg") as killpg:
            with process.spawn(
                    [sys.executable, "-c", "import signal\nsignal.pause()\n"],
                    start_new_session=False) as (child, master):
                self.assertIsNone(master)
                process.kill_all_processes()
                self.assertEqual(child.poll(), -signal.SIGKILL)
            killpg.assert_not_called()
        self.assertNotIn(child, process._live_procs)

    def test_registered_processes_are_killed_and_reaped(self):
        child = subprocess.Popen(
            [sys.executable, "-c", "import time; time.sleep(60)"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL, start_new_session=True)
        process.register_process(child)
        try:
            process.kill_all_processes()
            self.assertEqual(child.poll(), -signal.SIGKILL)
        finally:
            process.unregister_process(child)
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5)

    def test_killing_an_already_reaped_process_remains_safe(self):
        child = subprocess.Popen(
            [sys.executable, "-c", "pass"], start_new_session=True,
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL)
        child.wait(timeout=5)
        process.kill_process(child)
        self.assertEqual(child.returncode, 0)


class CompletionQueueTests(unittest.TestCase):
    def test_oversubscription_factor_never_shrinks_deadlines(self):
        self.assertEqual(execution.oversubscription(2, 2, 8), 1.0)
        self.assertEqual(execution.oversubscription(8, 2, 4), 4.0)
        self.assertEqual(execution.oversubscription(3, "0", 2), 1.5)

    def test_lazy_submission_has_an_exact_bound_and_releases_consumed_results(self):
        pool = Mock()
        consumed = []

        def items():
            for value in range(10):
                consumed.append(value)
                yield value

        def submit(function, item):
            future = Future()
            future.set_result(function(item))
            return future

        pool.submit.side_effect = submit
        work = execution.CompletionQueue(pool, lambda item: item * 2, items(), limit=3)
        self.assertEqual(consumed, [])
        results = []
        for item, future in work:
            results.append((item, future.result()))
            if len(results) == 1:
                self.assertEqual(len(consumed), 3)
            self.assertLessEqual(len(work.pending), 2)
            self.assertNotIn(future, work.pending)
            self.assertLessEqual(len(consumed) - len(results), 2)
        self.assertEqual(sorted(results), [(value, value * 2) for value in range(10)])
        self.assertEqual(pool.submit.call_count, 10)
        self.assertEqual(work.pending, {})

    def test_completion_order_does_not_wait_for_submission_order(self):
        release = threading.Event()

        def run(item):
            if item == 0:
                if not release.wait(timeout=5):
                    raise RuntimeError("The completed result was not delivered")
            return item

        with ThreadPoolExecutor(max_workers=2) as pool:
            work = execution.CompletionQueue(pool, run, range(2), limit=2)
            try:
                item, future = next(work)
                self.assertEqual((item, future.result()), (1, 1))
            finally:
                release.set()
            self.assertEqual([(item, future.result()) for item, future in work], [(0, 0)])

    def test_stop_drains_submitted_work_without_consuming_new_items(self):
        stop = threading.Event()
        consumed = []

        def items():
            for item in range(8):
                consumed.append(item)
                yield item

        with ThreadPoolExecutor(max_workers=2) as pool:
            work = execution.CompletionQueue(pool, lambda item: item, items(), limit=2, stop=stop)
            first = next(work)
            stop.set()
            results = [first, *work]
        self.assertEqual(consumed, [0, 1])
        self.assertEqual(sorted(future.result() for _, future in results), [0, 1])
        self.assertEqual(work.pending, {})

    def test_interrupted_wait_can_resume_and_drain_for_the_callers_recovery_policy(self):
        stop = threading.Event()
        with ThreadPoolExecutor(max_workers=2) as pool:
            work = execution.CompletionQueue(pool, lambda item: item, range(8), limit=2, stop=stop)
            with patch.object(execution, "wait", side_effect=KeyboardInterrupt), \
                 self.assertRaises(KeyboardInterrupt):
                next(work)
            self.assertEqual(len(work.pending), 2)
            stop.set()
            self.assertEqual(sorted(future.result() for _, future in work), [0, 1])

    def test_worker_errors_remain_on_the_future_without_inventing_a_result(self):
        def run(_):
            raise RuntimeError("Worker failed")

        with ThreadPoolExecutor(max_workers=1) as pool:
            work = execution.CompletionQueue(pool, run, [None], limit=1)
            item, future = next(work)
            self.assertIsNone(item)
            with self.assertRaisesRegex(RuntimeError, "Worker failed"):
                future.result()
            self.assertEqual(list(work), [])

    def test_invalid_limits_fail_before_submitting_work(self):
        for limit in (0, -1, True, 1.5, None):
            with self.subTest(limit=limit), self.assertRaises(ValueError):
                execution.CompletionQueue(Mock(), lambda item: item, [], limit=limit)


if __name__ == "__main__":
    unittest.main()
