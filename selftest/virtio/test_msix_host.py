#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Host sidecar protocol checks without launching a VMM."""

from pathlib import Path
import importlib.util
import subprocess
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import images, lifecycle as rig_lifecycle  # noqa: E402
from virtio import lifecycle, msix_host, namespace_peer, net_lifecycle  # noqa: E402
from virtio import net_offload  # noqa: E402


def load_sidecar(filename):
    spec = importlib.util.spec_from_file_location(
        filename, Path(__file__).resolve().parents[2] / "tests/virtio/net" / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


net_pause = load_sidecar("n0203_tx_pause_resume.py")
packed_pause = load_sidecar("n0204_packed_tx_pause_resume.py")
rx_pause = load_sidecar("n0205_rx_pause_ownership.py")
rx_restore = load_sidecar("n0207_rx_restore_ownership.py")
packed_rx_pause = load_sidecar("n0208_packed_rx_pause_resume.py")
pending_rx_pause = load_sidecar("n0209_rx_pending_pause.py")
packed_restore = load_sidecar("n0210_packed_tx_restore.py")
rss_reset = load_sidecar("n0107_rss_steer_reset_queue.py")


class HostTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.disk = Path(self.directory.name) / "disk.raw"
        self.disk.write_bytes(b"\0" * 512 + b"Q" * 512)
        self.ctx = SimpleNamespace(
            disk=str(self.disk), tmpdir=self.directory.name,
            backend=SimpleNamespace(name="qemu"), stop=threading.Event(),
            wait_text=mock.Mock(return_value=True), log=mock.Mock(),
            skip=mock.Mock(side_effect=unittest.SkipTest))

    def test_rss_reset_injection_precedes_host_acknowledgement(self):
        calls = mock.Mock()
        with mock.patch.object(rss_reset, "ready"), \
                mock.patch.object(rss_reset.peer, "receive", calls.receive), \
                mock.patch.object(rss_reset, "write_token", calls.token), \
                mock.patch.object(rss_reset, "wait_phase", return_value=True):
            rss_reset.run(self.ctx)
        self.assertEqual(calls.mock_calls, [
            mock.call.token(self.ctx, "vv-n0107-start"),
            mock.call.receive(self.ctx, "vv-n0107-first-ready", 1),
            mock.call.receive(self.ctx, "vv-n0107-reset-ready", 2),
            mock.call.token(self.ctx, "vv-n0107-injected"),
            mock.call.token(self.ctx, "vv-n0107-verified"),
        ])

    def test_rss_reset_cannot_acknowledge_a_missing_or_failed_injection(self):
        for outcome in (False, OSError("injection failed")):
            with self.subTest(outcome=outcome), \
                    mock.patch.object(rss_reset, "ready"), \
                    mock.patch.object(rss_reset.peer, "receive",
                                      side_effect=[True, outcome]), \
                    mock.patch.object(rss_reset, "write_token") as token:
                if isinstance(outcome, OSError):
                    with self.assertRaisesRegex(OSError, "injection failed"):
                        rss_reset.run(self.ctx)
                else:
                    rss_reset.run(self.ctx)
            token.assert_called_once_with(self.ctx, "vv-n0107-start")

    def test_token_is_exactly_one_sector(self):
        msix_host.write_token(self.ctx, "vv-msix-restored")
        data = self.disk.read_bytes()
        self.assertEqual(data[:512], b"vv-msix-restored".ljust(512, b"\0"))
        self.assertEqual(data[512:], b"Q" * 512)

    def test_long_token_fails(self):
        with self.assertRaises(ValueError):
            msix_host.write_token(self.ctx, "x" * 513)
        self.assertEqual(self.disk.read_bytes()[:512], b"\0" * 512)

    def test_nonraw_lifecycle_is_explicit_skip(self):
        self.ctx.disk += ".qcow2"
        with self.assertRaises(unittest.SkipTest):
            msix_host.check_disk(self.ctx)

    def test_raw_capacity(self):
        self.assertEqual(msix_host.disk_capacity(self.ctx), 1024)

    def test_image_capacity_is_logical_not_file_length(self):
        self.ctx.disk += ".qcow2"
        result = subprocess.CompletedProcess([], 0, '{"virtual-size": 16777216}', "")
        with mock.patch.object(images.subprocess, "run", return_value=result):
            self.assertEqual(msix_host.disk_capacity(self.ctx), 16777216)

    def test_bad_image_capacity_fails(self):
        self.ctx.disk += ".vhdx"
        for output in ('{"virtual-size": true}', '{"virtual-size": 0}'):
            result = subprocess.CompletedProcess([], 0, output, "")
            with mock.patch.object(images.subprocess, "run", return_value=result):
                with self.assertRaises(RuntimeError):
                    msix_host.disk_capacity(self.ctx)
        result = subprocess.CompletedProcess([], 1, "", "bad image")
        with mock.patch.object(images.subprocess, "run", return_value=result):
            with self.assertRaisesRegex(RuntimeError, "bad image"):
                msix_host.disk_capacity(self.ctx)

    def test_ch_actually_restores_after_guest_mutation(self):
        self.ctx.backend.name = "ch"
        events = []
        with mock.patch.object(rig_lifecycle, "ch_command",
                               side_effect=lambda ctx, cmd, args=None:
                               events.append(cmd)), \
                mock.patch.object(lifecycle, "write_token",
                                  side_effect=lambda ctx, token: events.append(token)), \
                mock.patch.object(lifecycle, "wait_phase", return_value=True):
            msix_host.restore_mapping(self.ctx)
        self.assertEqual(events, [
            "pause", "snapshot", "resume", "vv-msix-saved", "pause", "delete",
            "restore", "vv-msix-restored", "resume",
        ])

    def test_qemu_actually_loads_saved_state(self):
        events = []

        def api(ctx, command, args=None):
            events.append(args["command-line"] if command == "human-monitor-command"
                          else command)
            return {"return": "" if command == "human-monitor-command" else {}}

        with mock.patch.object(rig_lifecycle, "qmp", side_effect=api), \
                mock.patch.object(lifecycle, "write_token",
                                  side_effect=lambda ctx, token: events.append(token)), \
                mock.patch.object(lifecycle, "wait_phase", return_value=True):
            msix_host.restore_mapping(self.ctx)
        self.assertEqual(events, [
            "stop", "blockdev-snapshot-sync", "savevm vv-lifecycle", "cont",
            "vv-msix-saved", "stop", "vv-msix-restored", "loadvm vv-lifecycle", "cont",
        ])

    def test_openvmm_uses_device_save_restore(self):
        self.ctx.backend.name = "openvmm"
        with mock.patch.object(lifecycle, "ch_command") as control, \
                mock.patch.object(lifecycle, "write_token") as token:
            msix_host.restore_mapping(self.ctx)
        control.assert_called_once_with(self.ctx, "pulse-save-restore")
        token.assert_called_once_with(self.ctx, "vv-msix-restored")

    def test_restore_failure_is_not_reported_as_success(self):
        def api(ctx, command, args=None):
            if command == "human-monitor-command" and "loadvm" in args["command-line"]:
                raise RuntimeError("load failed")
            return {"return": ""}

        with mock.patch.object(rig_lifecycle, "qmp", side_effect=api), \
                mock.patch.object(lifecycle, "write_token") as token, \
                mock.patch.object(lifecycle, "wait_phase", return_value=True):
            with self.assertRaisesRegex(RuntimeError, "load failed"):
                lifecycle.restore(self.ctx, "saved", "mutated", "restored")
        self.assertEqual(token.call_args_list, [
            mock.call(self.ctx, "saved"), mock.call(self.ctx, "restored"),
        ])
        self.ctx.log.assert_not_called()

    def test_net_pause_acknowledges_only_after_host_action(self):
        events = []
        with mock.patch.object(net_pause, "wait_ready"), \
                mock.patch.object(net_pause, "wait_phase",
                                  side_effect=lambda ctx, marker:
                                  events.append(marker) or True), \
                mock.patch.object(net_pause, "pause_resume",
                                  side_effect=lambda ctx: events.append("pause")), \
                mock.patch.object(net_pause, "write_token",
                                  side_effect=lambda ctx, token: events.append(token)):
            net_pause.run(self.ctx)
        self.assertEqual(events, [
            "vv-net-pause-ready", "pause", "vv-net-pause-done",
        ])

    def test_net_pause_failure_does_not_acknowledge(self):
        with mock.patch.object(net_pause, "wait_ready"), \
                mock.patch.object(net_pause, "wait_phase", return_value=True), \
                mock.patch.object(net_pause, "pause_resume",
                                  side_effect=RuntimeError("resume failed")), \
                mock.patch.object(net_pause, "write_token") as token:
            with self.assertRaisesRegex(RuntimeError, "resume failed"):
                net_pause.run(self.ctx)
        token.assert_not_called()

    def test_net_pause_requires_ready_guest(self):
        with mock.patch.object(net_pause, "wait_ready"), \
                mock.patch.object(net_pause, "wait_phase", return_value=False), \
                mock.patch.object(net_pause, "pause_resume") as pause, \
                mock.patch.object(net_pause, "write_token") as token:
            net_pause.run(self.ctx)
        pause.assert_not_called()
        token.assert_not_called()

    def test_packed_pause_checks_both_wrap_phases(self):
        with mock.patch.object(packed_pause, "pause") as pause:
            packed_pause.run(self.ctx)
        self.assertEqual(pause.call_args_list, [
            mock.call(self.ctx, "vv-net-packed-first-ready", "vv-net-packed-first-done"),
            mock.call(self.ctx, "vv-net-packed-second-ready", "vv-net-packed-second-done"),
        ])

    def test_packed_pause_stops_after_guest_failure(self):
        self.ctx.stop.set()
        with mock.patch.object(packed_pause, "pause") as pause:
            packed_pause.run(self.ctx)
        self.assertEqual(pause.call_count, 1)

    def test_forwarded_rx_injection_sends_the_numbered_payload(self):
        peer = net_lifecycle.RxPeer()
        peer.ports = {"net_rx_port": 41000, "net_rx_source_port": 41001}
        self.ctx.backend.name = "openvmm"
        with mock.patch.object(net_lifecycle.socket, "socket") as create:
            stream = create.return_value.__enter__.return_value
            stream.sendto.return_value = 22
            peer.send(self.ctx, 2)
        packet, address = stream.sendto.call_args.args
        self.assertEqual(packet, b"vv-rx-\0\0\0\2" + b"\x42" * 12)
        self.assertEqual(address, ("127.0.0.1", 41000))
        stream.bind.assert_called_once_with(("127.0.0.1", 41001))

    def test_namespace_rx_injection_sends_raw_frames(self):
        peer = net_lifecycle.RxPeer()
        config = peer.configure()
        self.assertTrue(config["opts"]["net_namespace"])
        self.ctx.vmm_pid = 4321
        for backend in net_lifecycle.NAMESPACE_BACKENDS:
            self.ctx.backend.name = backend
            peer._peer = None
            with mock.patch.object(net_lifecycle, "_NamespacePeer") as create:
                peer.send(self.ctx, 2)
            create.assert_called_once_with(4321, config["opts"]["net_rx_tap"])
            frame = create.return_value.send.call_args.args[0]
            self.assertEqual(len(frame), 64)
            self.assertEqual(frame[:14], b"\xff" * 6 + b"\x02" * 6 + b"\x88\xb5")
            self.assertEqual(frame[-22:], b"vv-rx-\0\0\0\2" + b"\x42" * 12)

    def test_namespace_peer_enters_user_namespace_only_when_unprivileged(self):
        for uid in (0, 1000):
            with self.subTest(uid=uid), \
                    mock.patch.object(net_lifecycle.os, "geteuid", return_value=uid), \
                    mock.patch.object(net_lifecycle.subprocess, "Popen") as launch:
                launch.return_value.stdout = [b"ready\n"]
                net_lifecycle._NamespacePeer(4321, "vvrx1", vnet=True)
            command = launch.call_args.args[0]
            self.assertEqual("--user" in command, uid != 0)
            self.assertEqual(command[:2], ["nsenter", "--target=4321"])
            self.assertIn("--net", command)
            self.assertEqual(command[-3:], ["vvrx1", "4321", "vnet"])

    @staticmethod
    def tso4_capture(length, size):
        """Build a TCPv4 super frame as net_offload_frame() does."""
        data = net_offload.payload(length)
        ip = bytearray(b"\x45\0" + (40 + length).to_bytes(2, "big") +
                       b"\x12\x34\0\0\x40\x06\0\0" + bytes([10, 0, 2, 15, 10, 0, 2, 2]))
        ip[10:12] = ((~net_offload._sum(bytes(ip))) & 0xFFFF).to_bytes(2, "big")
        tcp = bytearray(b"\x0f\xa0\x13\x88" + net_offload.SEQ.to_bytes(4, "big") +
                        b"\0" * 4 + b"\x50\x18\xff\xff\0\0\0\0")
        pseudo = net_offload._sum(bytes(ip[12:20])) + 20 + length + 6
        tcp[16:18] = net_offload._sum(b"", pseudo).to_bytes(2, "big")
        frame = b"\x02" * 12 + b"\x08\x00" + bytes(ip) + bytes(tcp) + data
        header = net_offload.VNET.pack(net_offload.NEEDS_CSUM, net_offload.GSO_TCPV4,
                                       54, size, 34, 16)
        return header + frame

    def test_offload_segments_and_verifies_a_tcp_super_frame(self):
        captured = self.tso4_capture(3000, 1000)
        frames = net_offload.finish(captured)
        self.assertEqual([len(frame) for frame in frames], [1054] * 3)
        net_offload.check(frames, 3000, 1000, True)
        corrupted = bytearray(captured)
        corrupted[-1] ^= 0xFF
        with self.assertRaises(RuntimeError):
            net_offload.check(net_offload.finish(bytes(corrupted)), 3000, 1000,
                              True)

    def capture_verdict(self, captured, streams, optional=()):
        peer = net_lifecycle.RxPeer()
        frames = iter(captured + [None])
        with mock.patch.object(net_lifecycle, "wait_phase", return_value=True), \
                mock.patch.object(net_lifecycle, "write_token") as token, \
                mock.patch.object(peer, "capture", side_effect=lambda *args, **kwargs:
                                  next(frames)):
            peer.verify_tx(self.ctx, "t", streams, True, optional=optional)
        return token

    def test_tx_verification_accepts_each_optional_frame_once(self):
        required = [net_lifecycle.tx_frame(1, 60)]
        optional = [net_lifecycle.tx_frame(2, 60)]
        for captured in (required, optional + required, required + optional):
            with self.subTest(captured=len(captured)):
                token = self.capture_verdict(captured, [required], optional)
                token.assert_called_once_with(self.ctx, "vv-t-received")
        for captured in (optional + required + optional, optional):
            with self.subTest(captured=len(captured)):
                with self.assertRaises((RuntimeError, StopIteration)):
                    self.capture_verdict(captured, [required], optional)

    def test_tx_verification_keeps_order_within_each_queue(self):
        first = [net_lifecycle.tx_frame(n, 60) for n in (1, 2)]
        second = [net_lifecycle.tx_frame(0x201, 60)]
        token = self.capture_verdict([first[0], second[0], first[1]], [first, second])
        token.assert_called_once_with(self.ctx, "vv-t-received")
        for captured in ([first[1], first[0], second[0]],
                         [first[0], first[0], second[0]],
                         [first[0], second[0]],
                         first + second + [first[0]]):
            with self.subTest(captured=len(captured)):
                with self.assertRaises(RuntimeError):
                    self.capture_verdict(captured, [first, second])

    def test_tx_frames_match_the_guest_layout(self):
        frame = net_lifecycle.tx_frame(0x0102, 30)
        self.assertEqual(frame[14:24], b"vv-tx-\0\0\x01\x02")
        self.assertEqual(frame[24:], bytes((0x0102 + i) & 0xff for i in range(24, 30)))

    def test_namespace_capture_restores_the_outer_vlan_tag(self):
        frame = b"\xff" * 6 + b"\x02" * 6 + b"\x81\x00\x00\xc8\x08\x00"
        data = namespace_peer.AUXDATA.pack(
            namespace_peer.TP_STATUS_VLAN_VALID |
            namespace_peer.TP_STATUS_VLAN_TPID_VALID, 0, 0, 0, 0, 0x0064, 0x88a8)
        ancillary = [(namespace_peer.SOL_PACKET, namespace_peer.PACKET_AUXDATA, data)]
        self.assertEqual(namespace_peer.restore_vlan(frame, ancillary),
                         frame[:12] + b"\x88\xa8\x00\x64" + frame[12:])
        self.assertEqual(namespace_peer.restore_vlan(frame, []), frame)

    def test_rx_injection_failure_is_explicit(self):
        peer = net_lifecycle.RxPeer()
        peer.ports = {"net_rx_port": 41000, "net_rx_source_port": 41001}
        self.ctx.backend.name = "openvmm"
        with mock.patch.object(net_lifecycle.socket, "socket") as create:
            stream = create.return_value.__enter__.return_value
            stream.sendto.return_value = 0
            with self.assertRaisesRegex(OSError, "Short RX injection"):
                peer.send(self.ctx, 1)

    def test_rx_snapshot_configuration_preserves_injection_ports(self):
        config = rx_restore.vmm_config()
        self.assertTrue(config["opts"]["vm_snapshot"])
        self.assertEqual(config["opts"]["net_rx_port"],
                         rx_restore.peer.ports["net_rx_port"])
        self.assertEqual(config["opts"]["net_rx_source_port"],
                         rx_restore.peer.ports["net_rx_source_port"])

    def test_rx_restore_injects_next_packet_only_after_restoration(self):
        events = mock.Mock()
        with mock.patch.object(rx_restore, "ready"), \
                mock.patch.object(rx_restore, "write_token"), \
                mock.patch.object(rx_restore, "wait_phase", return_value=True), \
                mock.patch.object(rx_restore.peer, "receive", events.receive), \
                mock.patch.object(rx_restore, "restore", events.restore):
            rx_restore.run(self.ctx)
        self.assertEqual(events.mock_calls, [
            mock.call.receive(self.ctx, "vv-net-rx-restore-first-ready", 1),
            mock.call.restore(self.ctx, "vv-net-rx-saved",
                              "vv-net-rx-restore-mutated", "vv-net-rx-restored"),
            mock.call.receive(self.ctx, "vv-net-rx-restore-second-ready", 2),
        ])

    def test_pending_rx_waits_for_resume_and_guest_before_injection(self):
        events = mock.Mock()
        with mock.patch.object(pending_rx_pause, "ready"), \
                mock.patch.object(pending_rx_pause, "write_token"), \
                mock.patch.object(pending_rx_pause.peer, "receive", events.receive), \
                mock.patch.object(pending_rx_pause, "pause", events.pause):
            pending_rx_pause.run(self.ctx)
        self.assertEqual(events.mock_calls, [
            mock.call.receive(self.ctx, "vv-net-rx-pending-first-ready", 1),
            mock.call.pause(self.ctx, "vv-net-rx-pending-pause-ready",
                            "vv-net-rx-pending-resumed"),
            mock.call.receive(self.ctx, "vv-net-rx-pending-inject-ready", 2),
        ])

    def test_failed_rx_lifecycle_does_not_inject_next_packet(self):
        for module, action in ((rx_restore, "restore"), (pending_rx_pause, "pause")):
            with self.subTest(action=action), \
                    mock.patch.object(module, "ready"), \
                    mock.patch.object(module, "write_token"), \
                    mock.patch.object(module.peer, "receive", return_value=True) as receive, \
                    mock.patch.object(module, action,
                                      side_effect=RuntimeError("host action failed")), \
                    mock.patch.object(rx_restore, "wait_phase", return_value=True):
                with self.assertRaisesRegex(RuntimeError, "host action failed"):
                    module.run(self.ctx)
            self.assertEqual(receive.call_count, 1)

    def test_packed_rx_pauses_in_both_wrap_phases(self):
        events = mock.Mock()
        events.pump.return_value = 18
        with mock.patch.object(packed_rx_pause, "ready"), \
                mock.patch.object(packed_rx_pause, "write_token"), \
                mock.patch.object(packed_rx_pause.peer, "receive", events.receive), \
                mock.patch.object(packed_rx_pause.peer, "pump", events.pump), \
                mock.patch.object(packed_rx_pause, "pause", events.pause):
            packed_rx_pause.run(self.ctx)
        self.assertEqual(events.mock_calls, [
            mock.call.receive(self.ctx, "vv-net-packed-rx-packet-1-ready", 1),
            mock.call.pause(self.ctx, "vv-net-packed-rx-first-ready",
                            "vv-net-packed-rx-first-done"),
            mock.call.pump(self.ctx, "vv-net-packed-rx-packet", 2,
                           "vv-net-packed-rx-second-ready"),
            mock.call.pause(self.ctx, "vv-net-packed-rx-second-ready",
                            "vv-net-packed-rx-second-done"),
            mock.call.receive(self.ctx, "vv-net-packed-rx-packet-18-ready", 18),
        ])

    def test_rx_pump_uses_each_request_once_and_stops_at_boundary(self):
        peer = net_lifecycle.RxPeer()
        self.ctx.wait_text.side_effect = [False, True, False, True, True]
        with mock.patch.object(peer, "send") as send:
            number = peer.pump(self.ctx, "packet", 2, "boundary")
        self.assertEqual(number, 4)
        self.assertEqual(send.call_args_list, [
            mock.call(self.ctx, 2), mock.call(self.ctx, 3),
        ])
        self.assertEqual(self.ctx.wait_text.call_args_list, [
            mock.call("boundary", timeout=0.05), mock.call("packet-2-ready", timeout=0.05),
            mock.call("boundary", timeout=0.05), mock.call("packet-3-ready", timeout=0.05),
            mock.call("boundary", timeout=0.05),
        ])

    def test_rx_pump_cannot_pass_a_missing_phase(self):
        peer = net_lifecycle.RxPeer()
        self.ctx.wait_text.return_value = False
        with mock.patch.object(net_lifecycle.time, "monotonic", side_effect=[0, 21]), \
                mock.patch.object(peer, "send") as send:
            with self.assertRaisesRegex(RuntimeError, "did not request RX packet"):
                peer.pump(self.ctx, "packet", 2, "boundary")
        send.assert_not_called()
        self.ctx.stop.set()
        self.assertIsNone(peer.pump(self.ctx, "packet", 2, "boundary"))

    def test_packed_restore_uses_a_distinct_snapshot_in_each_wrap_phase(self):
        with mock.patch.object(packed_restore, "ready"), \
                mock.patch.object(packed_restore, "wait_phase", return_value=True), \
                mock.patch.object(packed_restore, "restore") as restore:
            packed_restore.run(self.ctx)
        self.assertEqual(restore.call_args_list, [
            mock.call(self.ctx, "vv-net-packed-first-saved", "vv-net-packed-first-mutated",
                      "vv-net-packed-first-restored", name="vv-net-packed-first"),
            mock.call(self.ctx, "vv-net-packed-second-saved", "vv-net-packed-second-mutated",
                      "vv-net-packed-second-restored", name="vv-net-packed-second"),
        ])

    def test_named_restore_keeps_save_and_load_state_together(self):
        with mock.patch.object(rig_lifecycle, "save", return_value="second") as save, \
                mock.patch.object(rig_lifecycle, "load") as load, \
                mock.patch.object(lifecycle, "write_token"), \
                mock.patch.object(lifecycle, "wait_phase", return_value=True):
            lifecycle.restore(self.ctx, "saved", "mutated", "restored", name="second")
        save.assert_called_once_with(self.ctx, "second", "vd0")
        self.assertEqual(load.call_args.args[:2], (self.ctx, "second"))


if __name__ == "__main__":
    unittest.main()
