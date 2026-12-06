# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, restore, wait_phase, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()


def vmm_config():
    return peer.configure(snapshot=True)


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-net-rx-restore-start")
    if not peer.receive(ctx, "vv-net-rx-restore-first-ready", 1):
        return
    if not wait_phase(ctx, "vv-net-rx-restore-ready"):
        return
    restore(ctx, "vv-net-rx-saved", "vv-net-rx-restore-mutated", "vv-net-rx-restored")
    peer.receive(ctx, "vv-net-rx-restore-second-ready", 2)
