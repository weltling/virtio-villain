# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import restore, wait_phase
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()


def vmm_config():
    return peer.configure(snapshot=True)


def frames(first, last):
    return [tx_frame(number, 60) for number in range(first, last + 1)]


def run(ctx):
    capture = peer.start_capture(ctx, "n0219")
    if capture is None or not wait_phase(ctx, "vv-n0219-restore-ready"):
        return
    restore(ctx, "vv-n0219-saved", "vv-n0219-mutated", "vv-n0219-restored")
    if not ctx.stop.is_set():
        peer.verify_tx(ctx, "n0219", [frames(0x101, 0x105), frames(0x201, 0x206)],
                       capture)
