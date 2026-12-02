#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Console and vsock pause protocols without a VMM."""

import errno
import importlib.util
from pathlib import Path
import socket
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
vsock = load_sidecar("vsock_pause", "tests/virtio/vsock/v0201_pause_during_rw.py")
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


class VsockTests(unittest.TestCase):
    def test_fragmented_data_is_verified(self):
        peer = mock.Mock()
        peer.recv.side_effect = [b"vv-", b"data", b"\n"]
        vsock.receive_exact(peer, b"vv-data\n")
        self.assertEqual(peer.recv.call_count, 3)

    def test_corrupt_or_truncated_data_fails(self):
        for chunks in ([b"wrong"], [b"da", b""]):
            with self.subTest(chunks=chunks):
                peer = mock.Mock()
                peer.recv.side_effect = chunks
                with self.assertRaises(RuntimeError):
                    vsock.receive_exact(peer, b"data\n")

    def test_listener_permission_failure_is_an_explicit_skip(self):
        ctx = context()
        listener = mock.Mock()
        listener.bind.side_effect = PermissionError(errno.EACCES, "denied")
        with mock.patch.object(vsock, "ready"), \
                mock.patch.object(vsock, "wait_phase", return_value=True), \
                mock.patch.object(vsock.socket, "socket", return_value=listener), \
                mock.patch.object(vsock, "write_token") as token:
            with self.assertRaises(unittest.SkipTest):
                vsock.run(ctx)
        token.assert_called_once_with(ctx, "vv-v0201-unavailable")
        listener.close.assert_called_once()

    def test_listener_resource_failure_is_not_a_skip(self):
        ctx = context()
        with mock.patch.object(vsock, "ready"), \
                mock.patch.object(vsock, "wait_phase", return_value=True), \
                mock.patch.object(vsock.socket, "socket",
                                  side_effect=OSError(errno.EMFILE, "no descriptors")):
            with self.assertRaises(OSError):
                vsock.run(ctx)
        ctx.skip.assert_not_called()

    def test_real_stream_stays_open_across_pause(self):
        ctx = context()
        host, guest = socket.socketpair()
        self.addCleanup(host.close)
        self.addCleanup(guest.close)
        guest.settimeout(3)
        resumed = threading.Event()
        errors = []

        def guest_exchange():
            try:
                guest.sendall(b"vv-v0201-guest-")
                guest.sendall(b"before\n")
                vsock.receive_exact(guest, b"vv-v0201-host-before\n")
                if not resumed.wait(3):
                    raise TimeoutError("pause acknowledgement missing")
                guest.sendall(b"vv-v0201-guest-after\n")
                vsock.receive_exact(guest, b"vv-v0201-host-after\n")
            except BaseException as error:
                errors.append(error)
                guest.close()

        listener = mock.Mock()
        listener.accept.return_value = (host, None)
        worker = threading.Thread(target=guest_exchange)
        worker.start()
        try:
            with mock.patch.object(vsock, "write_token") as token, \
                    mock.patch.object(vsock, "pause",
                                      side_effect=lambda *args: resumed.set()) as pause, \
                    mock.patch.object(vsock, "wait_phase", return_value=True):
                vsock.serve(ctx, listener)
            self.assertEqual(token.call_args_list, [
                mock.call(ctx, "vv-v0201-listening"),
                mock.call(ctx, "vv-v0201-verified"),
            ])
            pause.assert_called_once_with(
                ctx, "vv-v0201-before-pause", "vv-v0201-resumed")
        finally:
            resumed.set()
            worker.join(4)
        self.assertFalse(worker.is_alive())
        self.assertEqual(errors, [])


if __name__ == "__main__":
    unittest.main()
