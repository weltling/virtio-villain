# SPDX-License-Identifier: Apache-2.0
"""Checked guest handshakes for host lifecycle actions."""

from rig import images, lifecycle
from rig.lifecycle import ch_command, wait_phase
from virtio.sidecar_helpers import pause_resume, wait_ready


def write_token(ctx, token):
    images.write_token(ctx.disk, token)


def ready(ctx):
    wait_ready(ctx)
    if not ctx.disk.endswith(".raw"):
        ctx.skip("host lifecycle synchronization requires a raw disk")


def pause(ctx, marker, token):
    ready(ctx)
    if not wait_phase(ctx, marker):
        return
    pause_resume(ctx)
    write_token(ctx, token)


def restore(ctx, saved, mutated, restored, *, name="vv-lifecycle"):
    if ctx.backend.name == "openvmm":
        ch_command(ctx, "pulse-save-restore")
        write_token(ctx, restored)
        ctx.log(f"OpenVMM device state saved and restored for {name}")
        return
    state = lifecycle.save(ctx, name, "vd0")
    write_token(ctx, saved)
    if not wait_phase(ctx, mutated):
        return
    lifecycle.load(ctx, state, lambda: write_token(ctx, restored))
    ctx.log(f"restored snapshot {name} after mutating the original guest")
