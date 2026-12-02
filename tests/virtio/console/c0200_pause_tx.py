# SPDX-License-Identifier: Apache-2.0
"""Verify captured console bytes before and after the host pause."""
from pathlib import Path
import time

from virtio.lifecycle import pause, ready, wait_phase, write_token

SUPPORTED_BACKENDS = ("ch", "qemu", "qemu-mmio", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
BEFORE = b"vv-c0200-before\n"
AFTER = b"vv-c0200-after\n"


def verify_output(ctx, expected):
    path = Path(ctx.disk.rsplit(".", 1)[0] + ".console")
    deadline = time.monotonic() + 20
    while True:
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            data = b""
        if data == expected:
            return
        if not expected.startswith(data):
            raise RuntimeError(f"Console peer received unexpected data {data!r}")
        if ctx.stop.is_set() or time.monotonic() >= deadline:
            raise RuntimeError(f"Console peer did not receive {expected!r}")
        time.sleep(0.01)


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-c0200-before-pause"):
        return
    verify_output(ctx, BEFORE)
    pause(ctx, "vv-c0200-before-pause", "vv-c0200-resumed")
    if not wait_phase(ctx, "vv-c0200-after-pause"):
        return
    verify_output(ctx, BEFORE + AFTER)
    write_token(ctx, "vv-c0200-verified")


def vmm_config():
    return {"opts": {"mmio_device": "console", "host_sync_disk": True,
                     "console_output": True}}
