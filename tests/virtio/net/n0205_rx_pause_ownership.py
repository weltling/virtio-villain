# SPDX-License-Identifier: Apache-2.0
import socket

from virtio.lifecycle import ready, wait_phase, write_token
from virtio.sidecar_helpers import pause_resume

SUPPORTED_BACKENDS = ("qemu", "openvmm")
_ports = None


def vmm_config():
    global _ports
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as destination, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as source:
        destination.bind(("127.0.0.1", 0))
        source.bind(("127.0.0.1", 0))
        _ports = {"net_rx_port": destination.getsockname()[1],
                  "net_rx_source_port": source.getsockname()[1]}
    return {"opts": dict(_ports)}


def send_packet(ctx, number):
    if _ports is None:
        raise RuntimeError("RX injection ports were not configured")
    tag = b"vv-rx-" + number.to_bytes(4, "big") + b"\x42" * 12
    packet = tag
    if ctx.backend.name == "qemu":
        packet = bytes.fromhex("ffffffffffff02020202020288b5") + b"\x42" * 28 + tag
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as stream:
        stream.bind(("127.0.0.1", _ports["net_rx_source_port"]))
        size = stream.sendto(packet, ("127.0.0.1", _ports["net_rx_port"]))
        if size != len(packet):
            raise OSError("Short RX injection datagram")
    ctx.log(f"injected RX packet {number}")


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-net-rx-start")
    if not wait_phase(ctx, "vv-net-rx-first-ready"):
        return
    send_packet(ctx, 1)
    if not wait_phase(ctx, "vv-net-rx-pause-ready"):
        return
    pause_resume(ctx)
    write_token(ctx, "vv-net-rx-pause-done")
    if not wait_phase(ctx, "vv-net-rx-second-ready"):
        return
    send_packet(ctx, 2)
