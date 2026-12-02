# SPDX-License-Identifier: Apache-2.0
"""Checked VMM lifecycle control for test sidecars."""

import os
import time


def qmp(ctx, command, arguments=None):
    response = ctx.vm_api(command, arguments)
    ctx.log(f"{command}: {response}")
    if (not isinstance(response, dict) or "error" in response
            or "return" not in response):
        raise RuntimeError(f"QMP {command} failed: {response!r}")
    return response


def ch_command(ctx, command, arguments=None):
    response = ctx.vm_api(command, arguments)
    if response.returncode != 0:
        ctx.log(f"{command} failed rc={response.returncode} "
                f"stdout={response.stdout!r} stderr={response.stderr!r}")
        client = "OpenVMM" if ctx.backend.name == "openvmm" else "ch-remote"
        raise RuntimeError(f"{client} {command} failed")
    return response


def monitor(ctx, command):
    reply = qmp(ctx, "human-monitor-command", {"command-line": command})
    if reply["return"] != "":
        raise RuntimeError(f"QEMU human-monitor-command {command} failed: "
                           f"{reply['return']!r}")


def wait_phase(ctx, marker):
    if ctx.wait_text(marker, timeout=20.0):
        return True
    if ctx.stop.is_set():
        return False
    raise RuntimeError(f"Guest did not reach {marker}")


def pause(ctx):
    if ctx.backend.name in ("ch", "openvmm"):
        ch_command(ctx, "pause")
    else:
        qmp(ctx, "stop")


def resume(ctx):
    if ctx.backend.name in ("ch", "openvmm"):
        ch_command(ctx, "resume")
    else:
        qmp(ctx, "cont")


def pause_resume(ctx, duration=0.5):
    pause(ctx)
    try:
        time.sleep(duration)
    finally:
        resume(ctx)
    ctx.log("paused and resumed")


def snapshot(ctx, name="snap", timeout=20.0):
    """Save VM state and resume execution, checking completion."""
    if ctx.backend.name == "openvmm":
        ch_command(ctx, "pulse-save-restore")
        ctx.log("VM device state saved and restored")
        return
    directory = os.path.join(ctx.tmpdir, name)
    os.makedirs(directory, exist_ok=True)
    pause(ctx)
    try:
        if ctx.backend.name == "ch":
            ch_command(ctx, "snapshot", [f"file://{directory}"])
        else:
            qmp(ctx, "migrate", {"uri": f"file:{directory}/vmstate"})
            deadline = time.monotonic() + timeout
            while True:
                reply = qmp(ctx, "query-migrate")
                migration = reply["return"]
                if not isinstance(migration, dict):
                    raise RuntimeError(f"QMP query-migrate failed: {reply!r}")
                state = migration.get("status")
                if state == "completed":
                    break
                if state in ("failed", "cancelled") or state is None:
                    raise RuntimeError(f"QMP query-migrate failed: {reply!r}")
                if time.monotonic() >= deadline:
                    raise TimeoutError("QMP query-migrate timed out")
                time.sleep(0.02)
            size = os.path.getsize(os.path.join(directory, "vmstate"))
            if size == 0:
                raise RuntimeError("QEMU saved an empty VM state file")
            ctx.log(f"saved VM state: {size} bytes")
    finally:
        resume(ctx)
    ctx.log("snapshot completed")


def save(ctx, name, disk_node):
    """Save VM state for load. QEMU continues disk_node in a new overlay."""
    if ctx.backend.name == "ch":
        snap_dir = os.path.join(ctx.tmpdir, name)
        os.makedirs(snap_dir, exist_ok=True)
        ch_command(ctx, "pause")
        try:
            ch_command(ctx, "snapshot", [f"file://{snap_dir}"])
        finally:
            ch_command(ctx, "resume")
        return snap_dir
    overlay = os.path.join(ctx.tmpdir, f"{name}.qcow2")
    qmp(ctx, "stop")
    try:
        qmp(ctx, "blockdev-snapshot-sync", {
            "device": disk_node, "snapshot-file": overlay, "format": "qcow2",
        })
        monitor(ctx, f"savevm {name}")
    finally:
        qmp(ctx, "cont")
    return name


def load(ctx, state, prepare):
    """Return the VM to a saved state. prepare runs while the VM is stopped."""
    if ctx.backend.name == "ch":
        ch_command(ctx, "pause")
        ch_command(ctx, "delete")
        ch_command(ctx, "restore", [f"source_url=file://{state}"])
        prepare()
        ch_command(ctx, "resume")
        return
    qmp(ctx, "stop")
    try:
        prepare()
        monitor(ctx, f"loadvm {state}")
    finally:
        qmp(ctx, "cont")
