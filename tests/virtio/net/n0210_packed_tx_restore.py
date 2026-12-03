# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, restore, wait_phase
from virtio.sidecar_helpers import snapshot_config

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
vmm_config = snapshot_config


def run(ctx):
    ready(ctx)
    for phase in ("first", "second"):
        if not wait_phase(ctx, f"vv-net-packed-{phase}-restore-ready"):
            return
        restore(ctx, f"vv-net-packed-{phase}-saved",
                f"vv-net-packed-{phase}-mutated",
                f"vv-net-packed-{phase}-restored",
                name=f"vv-net-packed-{phase}")
