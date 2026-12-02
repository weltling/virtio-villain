# SPDX-License-Identifier: Apache-2.0
"""Checked host synchronization for MSI-X mapping tests."""

import os

from rig import images, lifecycle
from rig.lifecycle import ch_command, wait_phase


def check_disk(ctx):
    if not ctx.disk.endswith(".raw"):
        ctx.skip("MSI-X lifecycle synchronization requires a raw disk")


def write_token(ctx, token):
    data = token.encode("ascii").ljust(512, b"\0")
    if len(data) != 512:
        raise ValueError("MSI-X host token exceeds one sector")
    with open(ctx.disk, "r+b") as stream:
        if stream.write(data) != len(data):
            raise OSError("Short MSI-X disk token write")
        stream.flush()
        os.fsync(stream.fileno())


def disk_capacity(ctx):
    return images.capacity(ctx.disk)


def restore_mapping(ctx):
    if ctx.backend.name == "openvmm":
        ch_command(ctx, "pulse-save-restore")
        write_token(ctx, "vv-msix-restored")
        ctx.log("OpenVMM device state saved and restored")
        return
    state = lifecycle.save(ctx, "vv-msix", "vd0")
    write_token(ctx, "vv-msix-saved")
    if not wait_phase(ctx, "vv-msix-snapshot-mutated"):
        return
    lifecycle.load(ctx, state, lambda: write_token(ctx, "vv-msix-restored"))
    ctx.log("restored MSI-X snapshot after mutating the original guest")
