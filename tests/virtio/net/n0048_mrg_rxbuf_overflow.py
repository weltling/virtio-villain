# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-n0048-start")
    if not peer.receive(ctx, "vv-n0048-small-ready", 1):
        return
    write_token(ctx, "vv-n0048-injected")
    peer.receive(ctx, "vv-n0048-merge-ready", 2)
