# SPDX-License-Identifier: Apache-2.0
"""Capture frame 1 and require it unchanged."""
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.expect_tx(ctx, "n0228", [tx_frame(1, 64)])
