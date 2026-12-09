# SPDX-License-Identifier: Apache-2.0
"""Numbered network traffic for network sidecars.

Cloud Hypervisor and QEMU run in a private network namespace with a TAP
interface. A peer process inside the namespace injects raw frames and
captures frames transmitted by the guest. OpenVMM receives UDP payloads
through its port forwarding and offers no capture.
"""

import itertools
import os
import queue
import socket
import subprocess
import sys
import threading
import time
import weakref

from virtio.lifecycle import ready, wait_phase, write_token
from virtio.sidecar_helpers import snapshot_config

_taps = itertools.count()
_HELPER = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "namespace_peer.py")
NAMESPACE_BACKENDS = ("ch", "qemu")
BROADCAST = b"\xff" * 6
SOURCE = b"\x02" * 6
ETHERTYPE = b"\x88\xb5"


def tag(number):
    return b"vv-rx-" + number.to_bytes(4, "big") + b"\x42" * 12


def frame(number, destination=BROADCAST):
    """Return the 64 byte frame that carries a numbered tag."""
    return destination + SOURCE + ETHERTYPE + b"\x42" * 28 + tag(number)


def tx_frame(number, length):
    """Return the numbered frame that net_tx_frame() builds in the guest."""
    head = BROADCAST + SOURCE + ETHERTYPE + b"vv-tx-" + number.to_bytes(4, "big")
    return head + bytes((number + index) & 0xff for index in range(24, length))


class _NamespacePeer:
    def __init__(self, pid, tap, vnet=False):
        namespace = ["nsenter", f"--target={pid}"]
        if os.geteuid() != 0:
            namespace += ["--user"]
        namespace += ["--net", "--preserve-credentials"]
        self.process = subprocess.Popen(
            namespace + [sys.executable, _HELPER, tap, str(pid)]
            + (["vnet"] if vnet else []),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, bufsize=0)
        self.frames = queue.Queue()
        self.status = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        weakref.finalize(self, _stop, self.process)
        self._expect("ready", "start the namespace peer")

    def _read(self):
        for line in self.process.stdout:
            line = line.decode().strip()
            if line.startswith("rx "):
                self.frames.put(bytes.fromhex(line[3:]))
            else:
                self.status.put(line)
        self.status.put(None)

    def _expect(self, expected, action):
        try:
            reply = self.status.get(timeout=10)
        except queue.Empty:
            reply = None
        if reply != expected:
            error = b""
            if self.process.poll() is not None:
                error = self.process.stderr.read()
            raise OSError(f"Failed to {action} in the VMM network namespace: "
                          f"{reply or error.decode().strip() or 'no reply'}")

    def send(self, data):
        self.process.stdin.write(data.hex().encode() + b"\n")
        self._expect("sent", "inject a frame")

    def capture(self, timeout):
        try:
            return self.frames.get(timeout=timeout)
        except queue.Empty:
            return None


def _running(pid):
    try:
        os.readlink(f"/proc/{pid}/ns/net")
    except OSError:
        return False
    return True


def _stop(process):
    if process.poll() is None:
        process.kill()
        process.wait()


class RxPeer:
    def __init__(self, *, vnet=False):
        """vnet prefixes captured frames with their virtio net header."""
        self.ports = None
        self.vnet = vnet
        self._peer = None

    def configure(self, *, snapshot=False):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as destination, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as source:
            destination.bind(("127.0.0.1", 0))
            source.bind(("127.0.0.1", 0))
            self.ports = {"net_rx_port": destination.getsockname()[1],
                          "net_rx_source_port": source.getsockname()[1]}
        self.ports["net_rx_tap"] = (f"vvrx{os.getpid() & 0xffff:x}"
                                    f"x{next(_taps) & 0xfff:x}")
        self._peer = None
        config = snapshot_config() if snapshot else {"opts": {}}
        config["opts"].update(self.ports)
        config["opts"]["net_namespace"] = True
        return config

    def _namespace(self, ctx):
        if ctx.backend.name not in NAMESPACE_BACKENDS:
            raise RuntimeError(f"{ctx.backend.name} offers no raw frame access")
        if self._peer is None:
            options = {"vnet": True} if self.vnet else {}
            self._peer = _NamespacePeer(ctx.vmm_pid, self.ports["net_rx_tap"],
                                        **options)
        return self._peer

    def send(self, ctx, number):
        if self.ports is None:
            raise RuntimeError("RX injection ports were not configured")
        if ctx.backend.name in NAMESPACE_BACKENDS:
            self._namespace(ctx).send(frame(number))
        else:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as stream:
                stream.bind(("127.0.0.1", self.ports["net_rx_source_port"]))
                payload = tag(number)
                size = stream.sendto(payload, ("127.0.0.1", self.ports["net_rx_port"]))
                if size != len(payload):
                    raise OSError("Short RX injection datagram")
        ctx.log(f"injected RX packet {number}")

    def send_frame(self, ctx, data, label):
        self._namespace(ctx).send(data)
        ctx.log(f"injected RX frame {label}")

    def capture(self, ctx, timeout=20.0):
        """Return the next frame transmitted by the guest or None."""
        return self._namespace(ctx).capture(timeout)

    def start_capture(self, ctx, name):
        """Prepare frame capture and release the guest.

        Returns whether frames can be captured or None when the VM stopped.
        """
        ready(ctx)
        capture = ctx.backend.name in NAMESPACE_BACKENDS
        if capture:
            try:
                self._namespace(ctx)
            except OSError:
                # A guest that skipped its test may already have stopped the VM.
                if ctx.stop.is_set() or not _running(ctx.vmm_pid):
                    return None
                raise
        write_token(ctx, f"vv-{name}-start")
        return capture

    def verify_tx(self, ctx, name, streams, capture, *, allow_missing=False,
                  allow_padding=False, optional=()):
        """Verify the exact frames the guest transmits before its sent marker.

        Each stream keeps its order. Frames of different streams, for
        example different transmit queues, may interleave. Each optional
        frame may appear at most once anywhere.
        """
        if not wait_phase(ctx, f"vv-{name}-sent"):
            return
        if not capture:
            write_token(ctx, f"vv-{name}-uncaptured")
            ctx.log("host cannot capture TX frames on this backend")
            return
        positions = [0] * len(streams)
        total = sum(len(stream) for stream in streams)
        optional = list(optional)
        index = 0
        while index < total:
            received = self.capture(ctx, timeout=0.5 if allow_missing else 10.0)
            if received is None and allow_missing:
                break
            if received is None:
                raise RuntimeError(f"Host did not receive TX frame {index}")
            if received in optional:
                optional.remove(received)
                continue
            pending = [(number, stream[positions[number]])
                       for number, stream in enumerate(streams)
                       if positions[number] < len(stream)]
            match = next((number for number, expected in pending
                          if received == expected or
                          (allow_padding and received.startswith(expected) and
                           not received[len(expected):].strip(b"\0"))), None)
            if match is None:
                expected = " or ".join(f"{len(frame)} bytes {frame[:32].hex()}"
                                       for _, frame in pending)
                raise RuntimeError(
                    f"TX frame {index} differs: expected {expected}, received "
                    f"{len(received)} bytes {received[:32].hex()}")
            positions[match] += 1
            index += 1
        while True:
            extra = self.capture(ctx, timeout=0.5)
            if extra is None:
                break
            if extra in optional:
                optional.remove(extra)
                continue
            raise RuntimeError(f"Host received an unexpected TX frame {extra[:32].hex()}")
        write_token(ctx, f"vv-{name}-received")
        ctx.log(f"host verified {sum(positions)} TX frames")

    def expect_tx(self, ctx, name, frames, *, allow_missing=False,
                  allow_padding=False):
        """Verify the exact frames the guest transmits after its sent marker."""
        capture = self.start_capture(ctx, name)
        if capture is not None:
            self.verify_tx(ctx, name, [frames], capture,
                           allow_missing=allow_missing, allow_padding=allow_padding)

    def inject_once(self, ctx, name):
        """Inject packet 1 when the guest is ready and confirm it was sent."""
        ready(ctx)
        write_token(ctx, f"vv-{name}-start")
        if self.receive(ctx, f"vv-{name}-ready", 1):
            write_token(ctx, f"vv-{name}-injected")

    def receive(self, ctx, marker, number):
        if not wait_phase(ctx, marker):
            return False
        self.send(ctx, number)
        return True

    def pump(self, ctx, prefix, number, until):
        deadline = time.monotonic() + 20
        while not ctx.stop.is_set():
            if ctx.wait_text(until, timeout=0.05):
                return number
            if ctx.wait_text(f"{prefix}-{number}-ready", timeout=0.05):
                self.send(ctx, number)
                number += 1
                deadline = time.monotonic() + 20
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Guest did not request RX packet {number} or {until}")
        return None
