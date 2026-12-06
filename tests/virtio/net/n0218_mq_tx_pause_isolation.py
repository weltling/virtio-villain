# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause, wait_phase
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()
vmm_config = peer.configure


def frames(first, last):
    return [tx_frame(number, 60) for number in range(first, last + 1)]


def run(ctx):
    capture = peer.start_capture(ctx, "n0218")
    if capture is None:
        return
    pause(ctx, "vv-n0218-pause-ready", "vv-n0218-resumed")
    if ctx.stop.is_set():
        return
    peer.verify_tx(ctx, "n0218", [frames(0x101, 0x106), frames(0x201, 0x207)],
                   capture)
    # Only devices that offer RING_RESET continue with the queue reset.
    if ctx.stop.is_set() or not wait_phase(ctx, "vv-n0218-reset-ready"):
        return
    if peer.start_capture(ctx, "n0218-reset") is not None:
        peer.verify_tx(ctx, "n0218-reset",
                       [frames(0x107, 0x107), frames(0x208, 0x209)], capture)
