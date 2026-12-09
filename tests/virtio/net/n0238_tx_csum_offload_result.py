# SPDX-License-Identifier: Apache-2.0
"""Finish and verify the offloaded frame the guest transmits."""
from virtio.net_lifecycle import RxPeer
from virtio.net_offload import verify_offload

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer(vnet=True)
vmm_config = peer.configure


def run(ctx):
    verify_offload(ctx, peer, "n0238", 100, 65535, False)
