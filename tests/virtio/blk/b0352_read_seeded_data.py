# SPDX-License-Identifier: Apache-2.0
"""Seed the block data area before the guest reads it."""
from virtio.blk_data import seed_then_ack

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")


def run(ctx):
    seed_then_ack(ctx, "b0352", 0x5352B000)
