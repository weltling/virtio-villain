# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    capture = peer.start_capture(ctx, "n0216")
    if capture is None:
        return
    pause(ctx, "vv-n0216-pause-ready", "vv-n0216-resumed")
    if not ctx.stop.is_set():
        peer.verify_tx(ctx, "n0216", [[tx_frame(number, 60)
                                       for number in range(1, 9)]], capture)
