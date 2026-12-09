# SPDX-License-Identifier: Apache-2.0
"""Raise the virtio-mem requested size to two blocks."""
from virtio.lifecycle import ready, wait_phase
from virtio.sidecar_helpers import qmp

SUPPORTED_BACKENDS = ("qemu",)
BLOCKS = 2 * 2 * 1024 * 1024


def vmm_config():
    return {"opts": {"fuzz_device": "mem", "mem_region_size": "256M"}}


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-r0046-ready"):
        return
    qmp(ctx, "qom-set", {"path": "/machine/peripheral/vvmem0",
                         "property": "requested-size", "value": BLOCKS})
    ctx.log(f"virtio-mem requested size raised to {BLOCKS} bytes")
