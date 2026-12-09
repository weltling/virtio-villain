# SPDX-License-Identifier: Apache-2.0
"""Send the frames of each receive filter round."""
from virtio.net_filter import DEVICE, MULTICAST_OTHER, addressed, run_rounds
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu")
ROUNDS = [
    ([addressed(1, MULTICAST_OTHER)], DEVICE),
    ([addressed(2, MULTICAST_OTHER)], DEVICE),
]
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    run_rounds(ctx, peer, "n0229", ROUNDS)
