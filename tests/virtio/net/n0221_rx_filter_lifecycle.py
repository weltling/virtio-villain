# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause, ready, restore, wait_phase, write_token
from virtio.net_lifecycle import RxPeer, frame

SUPPORTED_BACKENDS = ("ch", "qemu")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
DEVICE = bytes.fromhex("025656565601")
OTHER = bytes.fromhex("025656565602")
peer = RxPeer()


def vmm_config():
    return peer.configure(snapshot=True)


def deliver(ctx, phase):
    if not wait_phase(ctx, f"vv-n0221-phase-{phase}-ready"):
        return False
    peer.send_frame(ctx, frame(100 + phase, OTHER), f"{100 + phase} for another address")
    peer.send_frame(ctx, frame(phase, DEVICE), f"{phase} for the device address")
    return True


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-n0221-start")
    if not deliver(ctx, 1):
        return
    pause(ctx, "vv-n0221-pause-ready", "vv-n0221-resumed")
    if ctx.stop.is_set() or not deliver(ctx, 2):
        return
    if not wait_phase(ctx, "vv-n0221-restore-ready"):
        return
    restore(ctx, "vv-n0221-saved", "vv-n0221-mutated", "vv-n0221-restored")
    if not ctx.stop.is_set():
        deliver(ctx, 3)
