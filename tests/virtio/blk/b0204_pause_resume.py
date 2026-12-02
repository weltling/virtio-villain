# SPDX-License-Identifier: Apache-2.0
"""Pause only after the first verified block read."""
from virtio.lifecycle import pause

SUPPORTED_BACKENDS = ("ch", "qemu", "qemu-mmio", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}


def run(ctx):
    pause(ctx, "vv-b0204-before-pause", "vv-b0204-resumed")
