#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checked VMM lifecycle control without launching a VMM."""

from pathlib import Path
import subprocess
import sys
import threading
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import lifecycle  # noqa: E402


class LifecycleTests(unittest.TestCase):
    def setUp(self):
        self.ctx = SimpleNamespace(
            backend=SimpleNamespace(name="qemu"), stop=threading.Event(),
            wait_text=mock.Mock(return_value=True), log=mock.Mock(),
            vm_api=mock.Mock())

    def test_unit_missing_marker_fails_unless_guest_already_finished(self):
        self.ctx.wait_text.return_value = False
        with self.assertRaises(RuntimeError):
            lifecycle.wait_phase(self.ctx, "ready")
        self.ctx.stop.set()
        self.assertFalse(lifecycle.wait_phase(self.ctx, "ready"))

    def test_unit_qmp_errors_are_not_success(self):
        for reply in ({"error": {}}, {}, None):
            self.ctx.vm_api.return_value = reply
            with self.assertRaisesRegex(RuntimeError, "QMP stop failed"):
                lifecycle.qmp(self.ctx, "stop")

    def test_unit_control_client_errors_name_the_client(self):
        self.ctx.vm_api.return_value = subprocess.CompletedProcess([], 1, "", "")
        for backend, client in (("ch", "ch-remote"), ("openvmm", "OpenVMM")):
            self.ctx.backend.name = backend
            with self.assertRaisesRegex(RuntimeError, f"{client} pause failed"):
                lifecycle.ch_command(self.ctx, "pause")

    def test_unit_monitor_errors_are_not_success(self):
        with mock.patch.object(lifecycle, "qmp", return_value={"return": "Error"}):
            with self.assertRaisesRegex(RuntimeError, "savevm"):
                lifecycle.monitor(self.ctx, "savevm state")

    def test_unit_pause_and_resume_use_the_backend_control(self):
        for backend, calls in (("qemu", ["qmp stop", "qmp cont"]),
                               ("ch", ["ch pause", "ch resume"]),
                               ("openvmm", ["ch pause", "ch resume"])):
            events = []
            self.ctx.backend.name = backend
            with mock.patch.object(lifecycle, "qmp",
                                   side_effect=lambda ctx, cmd: events.append(f"qmp {cmd}")), \
                    mock.patch.object(lifecycle, "ch_command",
                                      side_effect=lambda ctx, cmd: events.append(f"ch {cmd}")):
                lifecycle.pause(self.ctx)
                lifecycle.resume(self.ctx)
            self.assertEqual(events, calls)


if __name__ == "__main__":
    unittest.main()
