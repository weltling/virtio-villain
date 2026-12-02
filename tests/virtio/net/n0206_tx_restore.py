# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, restore, wait_phase
from virtio.sidecar_helpers import snapshot_config

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
vmm_config = snapshot_config


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-net-restore-ready"):
        return
    restore(ctx, "vv-net-saved", "vv-net-restore-mutated", "vv-net-restored")
