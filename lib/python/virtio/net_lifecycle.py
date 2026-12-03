# SPDX-License-Identifier: Apache-2.0
"""Numbered RX traffic for network lifecycle sidecars."""

import socket
import time

from virtio.lifecycle import wait_phase
from virtio.sidecar_helpers import snapshot_config


class RxPeer:
    def __init__(self):
        self.ports = None

    def configure(self, *, snapshot=False):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as destination, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as source:
            destination.bind(("127.0.0.1", 0))
            source.bind(("127.0.0.1", 0))
            self.ports = {"net_rx_port": destination.getsockname()[1],
                          "net_rx_source_port": source.getsockname()[1]}
        config = snapshot_config() if snapshot else {"opts": {}}
        config["opts"].update(self.ports)
        return config

    def send(self, ctx, number):
        if self.ports is None:
            raise RuntimeError("RX injection ports were not configured")
        tag = b"vv-rx-" + number.to_bytes(4, "big") + b"\x42" * 12
        packet = tag
        if ctx.backend.name == "qemu":
            packet = bytes.fromhex("ffffffffffff02020202020288b5") + b"\x42" * 28 + tag
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as stream:
            stream.bind(("127.0.0.1", self.ports["net_rx_source_port"]))
            size = stream.sendto(packet, ("127.0.0.1", self.ports["net_rx_port"]))
            if size != len(packet):
                raise OSError("Short RX injection datagram")
        ctx.log(f"injected RX packet {number}")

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
