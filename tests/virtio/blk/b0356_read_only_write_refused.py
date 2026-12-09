# SPDX-License-Identifier: Apache-2.0
"""Seed the data area of a read only disk, then report its hash."""
from virtio.blk_data import report_hash

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")


def run(ctx):
    report_hash(ctx, "b0356", seed=0x5356B000)


def vmm_config():
    return {"opts": {"blk_read_only": True}}
