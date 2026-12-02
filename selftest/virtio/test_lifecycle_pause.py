#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Console and vsock pause protocols without a VMM."""

import importlib.util
from pathlib import Path
import sys
import threading
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "lib/python"))


def load_sidecar(name, relative):
    spec = importlib.util.spec_from_file_location(name, ROOT / relative)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


console = load_sidecar("console_pause", "tests/virtio/console/c0200_pause_tx.py")
block = load_sidecar("block_pause", "tests/virtio/blk/b0204_pause_resume.py")


def context(backend="qemu"):
    return SimpleNamespace(
        disk="target/lifecycle.raw", backend=SimpleNamespace(name=backend),
        stop=threading.Event(), skip=mock.Mock(side_effect=unittest.SkipTest))


class ConsoleTests(unittest.TestCase):
    def test_partial_capture_waits_for_exact_payload(self):
        ctx = context()
        with mock.patch.object(console.Path, "read_bytes",
                               side_effect=[FileNotFoundError(), b"vv-", console.BEFORE]), \
                mock.patch.object(console.time, "sleep"):
            console.verify_output(ctx, console.BEFORE)

    def test_corruption_and_duplicate_data_fail(self):
        for actual in (b"incorrect", console.BEFORE * 2):
            with self.subTest(actual=actual), \
                    mock.patch.object(console.Path, "read_bytes", return_value=actual):
                with self.assertRaisesRegex(RuntimeError, "unexpected data"):
                    console.verify_output(context(), console.BEFORE)

    def test_missing_peer_data_cannot_pass_when_guest_exits(self):
        ctx = context()
        ctx.stop.set()
        with mock.patch.object(console.Path, "read_bytes", return_value=b""):
            with self.assertRaisesRegex(RuntimeError, "did not receive"):
                console.verify_output(ctx, console.BEFORE)

    def test_pause_and_final_ack_follow_peer_verification(self):
        ctx = context()
        calls = mock.Mock()
        with mock.patch.object(console, "ready"), \
                mock.patch.object(console, "wait_phase", return_value=True), \
                mock.patch.object(console, "verify_output", calls.verify), \
                mock.patch.object(console, "pause", calls.pause), \
                mock.patch.object(console, "write_token", calls.token):
            console.run(ctx)
        self.assertEqual(calls.mock_calls, [
            mock.call.verify(ctx, console.BEFORE),
            mock.call.pause(ctx, "vv-c0200-before-pause", "vv-c0200-resumed"),
            mock.call.verify(ctx, console.BEFORE + console.AFTER),
            mock.call.token(ctx, "vv-c0200-verified"),
        ])

    def test_bad_pre_pause_data_prevents_pause(self):
        with mock.patch.object(console, "ready"), \
                mock.patch.object(console, "wait_phase", return_value=True), \
                mock.patch.object(console, "verify_output",
                                  side_effect=RuntimeError("bad peer data")), \
                mock.patch.object(console, "pause") as pause:
            with self.assertRaisesRegex(RuntimeError, "bad peer data"):
                console.run(context())
        pause.assert_not_called()

    def test_block_pause_uses_explicit_guest_phase(self):
        ctx = context()
        with mock.patch.object(block, "pause") as pause:
            block.run(ctx)
        pause.assert_called_once_with(ctx, "vv-b0204-before-pause", "vv-b0204-resumed")


if __name__ == "__main__":
    unittest.main()
