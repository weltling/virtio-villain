# SPDX-License-Identifier: Apache-2.0
"""Send the frames of each receive filter round."""
from virtio.net_filter import DEVICE, run_rounds, vlan_frame
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu")
ROUNDS = [
    ([(1, vlan_frame(1, DEVICE, 100)), (2, vlan_frame(2, DEVICE, 200))],
     DEVICE),
]
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    run_rounds(ctx, peer, "n0232", ROUNDS)
