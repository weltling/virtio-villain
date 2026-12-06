# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer, tx_frame

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
# A sixteen entry ring carries fifteen single frames and two chains.
FRAMES = 17
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.expect_tx(ctx, "n0215", [tx_frame(number, 60)
                                  for number in range(1, FRAMES + 1)])
