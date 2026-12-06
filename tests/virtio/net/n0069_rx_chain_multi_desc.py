# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-n0069-start")
    peer.receive(ctx, "vv-n0069-ready", 1)
