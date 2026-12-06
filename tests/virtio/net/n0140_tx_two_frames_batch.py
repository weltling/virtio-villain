# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.expect_tx(ctx, "n0140", [tx_frame(1, 60), tx_frame(2, 60)])
