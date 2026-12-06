# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
# The guest fills its descriptor table, sixteen entries hold eight frames.
FRAMES = 8
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.expect_tx(ctx, "n0035", [tx_frame(number, 64)
                                  for number in range(1, FRAMES + 1)])
