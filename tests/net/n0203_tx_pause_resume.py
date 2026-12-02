# SPDX-License-Identifier: Apache-2.0
from villain.msix_host import wait_phase, write_token
from villain.sidecar_helpers import pause_resume, wait_ready

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}


def run(ctx):
    wait_ready(ctx)
    if not ctx.disk.endswith(".raw"):
        ctx.skip("net pause synchronization requires a raw disk")
    if not wait_phase(ctx, "vv-net-pause-ready"):
        return
    pause_resume(ctx)
    write_token(ctx, "vv-net-pause-done")
