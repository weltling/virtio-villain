# SPDX-License-Identifier: Apache-2.0
"""Report the image hash of the block data area after the guest write."""
from virtio.blk_data import report_hash

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")


def run(ctx):
    report_hash(ctx, "b0353")
