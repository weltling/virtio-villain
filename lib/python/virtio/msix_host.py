# SPDX-License-Identifier: Apache-2.0
"""Checked host synchronization for MSI-X mapping tests."""

from rig import images
from rig.lifecycle import ch_command, wait_phase  # noqa: F401
from virtio.lifecycle import restore, write_token  # noqa: F401


def check_disk(ctx):
    if not ctx.disk.endswith(".raw"):
        ctx.skip("MSI-X lifecycle synchronization requires a raw disk")


def disk_capacity(ctx):
    return images.capacity(ctx.disk)


def restore_mapping(ctx):
    restore(ctx, "vv-msix-saved", "vv-msix-snapshot-mutated", "vv-msix-restored")
