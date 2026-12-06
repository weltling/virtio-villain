# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-n0213-start")
    if peer.receive(ctx, "vv-n0213-packet-1-ready", 1):
        peer.pump(ctx, "vv-n0213-packet", 2, "vv-n0213-done")
