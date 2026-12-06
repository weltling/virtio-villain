#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Sidecar discovery, loading and outcome folding."""

import os
from pathlib import Path
import sys
import tempfile
import threading
import types
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import sidecar  # noqa: E402


def module(run):
    return types.SimpleNamespace(run=run)


class FindLoadTests(unittest.TestCase):
    def test_unit_find_matches_id_and_free_text(self):
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, "B0001_pause.py").write_text("")
            Path(directory, "B00010.py").write_text("")
            self.assertEqual(sidecar.find(directory, "b0001"),
                             os.path.join(directory, "B0001_pause.py"))
            self.assertIsNone(sidecar.find(directory, "B0002"))
            self.assertIsNone(sidecar.find(os.path.join(directory, "missing"), "B0001"))

    def test_unit_load_imports_module(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "B0001.py")
            path.write_text("VALUE = 7\n")
            loaded = sidecar.load(str(path), "ex")
            self.assertEqual(loaded.VALUE, 7)
            self.assertTrue(loaded.__name__.startswith("ex_sidecar_"))

    def test_unit_unavailable_reasons(self):
        mod = types.SimpleNamespace(SUPPORTED_BACKENDS=("qemu",), REQUIRED_TOOLS={"qemu": ["tool"]})
        self.assertIn("not supported", sidecar.unavailable(mod, "x.py", "ch"))
        self.assertIn("tool", sidecar.unavailable(mod, "x.py", "qemu", locate=lambda t: None))
        self.assertIsNone(sidecar.unavailable(mod, "x.py", "qemu", locate=lambda t: "/bin/t"))


class ActorTests(unittest.TestCase):
    def finish(self, run, status, **kwargs):
        actor = sidecar.Actor("ex")
        actor.start(module(run), None, "T")
        return actor.finish(status, 5, **kwargs)

    def test_unit_skip_turns_pass_into_skip(self):
        def run(ctx):
            raise sidecar.Skip("no tool")

        status, extra = self.finish(run, "PASS")
        self.assertEqual(status, "SKIP")
        self.assertIn("[ex-sidecar] SKIP: no tool", extra)

    def test_unit_skip_keeps_failure(self):
        def run(ctx):
            raise sidecar.Skip("no tool")

        self.assertEqual(self.finish(run, "FAIL")[0], "FAIL")

    def test_unit_error_fails_test(self):
        def run(ctx):
            raise ValueError("broken")

        status, extra = self.finish(run, "PASS")
        self.assertEqual(status, "FAIL")
        self.assertIn("FAIL: broken", extra)

    def test_unit_error_after_guest_skip_for_missing_device(self):
        def run(ctx):
            raise ValueError("broken")

        status, extra = self.finish(run, "SKIP", unavailable=lambda: True)
        self.assertEqual(status, "SKIP")
        self.assertIn("guest device unavailable", extra)

    def test_unit_error_keeps_wedged(self):
        def run(ctx):
            raise ValueError("broken")

        self.assertEqual(self.finish(run, "WEDGED")[0], "WEDGED")

    def test_unit_no_actor_leaves_status(self):
        self.assertEqual(sidecar.Actor("ex").finish("PASS", 1), ("PASS", ""))


class ContextTests(unittest.TestCase):
    def context(self, **kwargs):
        values = dict(test_id="T", backend="qemu", vmm_pid=os.getpid(), tmpdir="/tmp",
                      api_sock="sock", disk=None, log=print, output_buf=[b"hello"],
                      output_lock=threading.Lock(),
                      stop_event=threading.Event())
        values.update(kwargs)
        return sidecar.Context(**values)

    def test_unit_vm_api_uses_control(self):
        ctx = self.context(control=lambda command, args, timeout: (command, args))
        self.assertEqual(ctx.vm_api("pause", {"x": 1}), ("pause", {"x": 1}))

    def test_unit_vm_api_refuses_without_socket(self):
        with self.assertRaises(RuntimeError):
            self.context(api_sock=None).vm_api("pause")

    def test_unit_wait_text(self):
        ctx = self.context()
        self.assertTrue(ctx.wait_text("hell", timeout=1))
        self.assertFalse(ctx.wait_text("bye", timeout=0.1))

    def test_unit_wait_text_reads_output_that_arrived_before_stop(self):
        output = []

        class Stop:
            def is_set(self):
                output.append(b"[vv] banner")
                return True

        ctx = self.context(output_buf=output, stop_event=Stop())
        self.assertTrue(ctx.wait_text("[vv]", timeout=1))


if __name__ == "__main__":
    unittest.main()
