# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause, ready, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("qemu", "openvmm")
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-net-rx-pending-start")
    if not peer.receive(ctx, "vv-net-rx-pending-first-ready", 1):
        return
    pause(ctx, "vv-net-rx-pending-pause-ready", "vv-net-rx-pending-resumed")
    peer.receive(ctx, "vv-net-rx-pending-inject-ready", 2)
