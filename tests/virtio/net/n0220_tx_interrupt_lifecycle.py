# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause, restore, wait_phase
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
peer = RxPeer()


def vmm_config():
    return peer.configure(snapshot=True)


def run(ctx):
    pause(ctx, "vv-n0220-pause-ready", "vv-n0220-resumed")
    if ctx.stop.is_set() or not wait_phase(ctx, "vv-n0220-restore-ready"):
        return
    restore(ctx, "vv-n0220-saved", "vv-n0220-mutated", "vv-n0220-restored")
