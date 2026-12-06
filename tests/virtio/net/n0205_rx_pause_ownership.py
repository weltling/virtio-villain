# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, wait_phase, write_token
from virtio.net_lifecycle import RxPeer
from virtio.sidecar_helpers import pause_resume

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-net-rx-start")
    if not peer.receive(ctx, "vv-net-rx-first-ready", 1):
        return
    if not wait_phase(ctx, "vv-net-rx-pause-ready"):
        return
    pause_resume(ctx)
    write_token(ctx, "vv-net-rx-pause-done")
    peer.receive(ctx, "vv-net-rx-second-ready", 2)
