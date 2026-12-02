# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import pause

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}


def run(ctx):
    pause(ctx, "vv-net-packed-first-ready", "vv-net-packed-first-done")
    if ctx.stop.is_set():
        return
    pause(ctx, "vv-net-packed-second-ready", "vv-net-packed-second-done")
    if not ctx.stop.is_set():
        ctx.log("completed both packed pause phases")
