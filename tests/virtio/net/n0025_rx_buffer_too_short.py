# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.inject_once(ctx, "n0025")
