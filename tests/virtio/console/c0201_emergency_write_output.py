# SPDX-License-Identifier: Apache-2.0
"""Verify that emergency write bytes reach the console output."""
from pathlib import Path
import time

from virtio.lifecycle import ready, wait_phase, write_token

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
EXPECTED = b"vv-c0201-emergency\n"


def verify_output(ctx, expected):
    """Return True once expected arrives and False if nothing arrives."""
    path = Path(ctx.disk.rsplit(".", 1)[0] + ".console")
    deadline = time.monotonic() + 5
    while True:
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            data = b""
        if data == expected:
            return True
        if not expected.startswith(data):
            raise RuntimeError(f"Console output {data!r}, expected {expected!r}")
        if ctx.stop.is_set() or time.monotonic() >= deadline:
            if data:
                raise RuntimeError(f"Console output stopped at {data!r}")
            return False
        time.sleep(0.01)


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-c0201-written"):
        return
    if verify_output(ctx, EXPECTED):
        write_token(ctx, "vv-c0201-verified")
    else:
        write_token(ctx, "vv-c0201-missing")


def vmm_config():
    return {"opts": {"host_sync_disk": True, "console_output": True}}
