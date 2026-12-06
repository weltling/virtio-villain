# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import restore, wait_phase
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()


def vmm_config():
    return peer.configure(snapshot=True)


def run(ctx):
    capture = peer.start_capture(ctx, "n0217")
    if capture is None or not wait_phase(ctx, "vv-n0217-restore-ready"):
        return
    restore(ctx, "vv-n0217-saved", "vv-n0217-mutated", "vv-n0217-restored")
    if not ctx.stop.is_set():
        peer.verify_tx(ctx, "n0217", [[tx_frame(number, 60)
                                       for number in range(1, 7)]], capture)
