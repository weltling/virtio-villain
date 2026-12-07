# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    capture = peer.start_capture(ctx, "n0222")
    if capture is None:
        return
    # The frame from transmitq2 may be sent or dropped, but not altered.
    peer.verify_tx(ctx, "n0222", [[tx_frame(1, 60)]], capture,
                   optional=[tx_frame(2, 60)])
