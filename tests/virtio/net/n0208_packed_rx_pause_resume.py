# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause, ready, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-net-packed-rx-start")
    if not peer.receive(ctx, "vv-net-packed-rx-packet-1-ready", 1):
        return
    pause(ctx, "vv-net-packed-rx-first-ready", "vv-net-packed-rx-first-done")
    number = peer.pump(ctx, "vv-net-packed-rx-packet", 2,
                       "vv-net-packed-rx-second-ready")
    if number is None:
        return
    pause(ctx, "vv-net-packed-rx-second-ready", "vv-net-packed-rx-second-done")
    peer.receive(ctx, f"vv-net-packed-rx-packet-{number}-ready", number)
