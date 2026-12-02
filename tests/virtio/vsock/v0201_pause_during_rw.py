# SPDX-License-Identifier: Apache-2.0
"""Verify a persistent vsock stream around an acknowledged host pause."""
import errno
from pathlib import Path
import socket
import time

from virtio.lifecycle import pause, ready, wait_phase, write_token

SUPPORTED_BACKENDS = ("ch", "qemu", "qemu-mmio", "openvmm")
REQUIRED_TOOLS = {"ch": ("ch-remote",)}
PORT = 52001
TIMEOUT = 20.0
UNAVAILABLE = {errno.EAFNOSUPPORT, errno.EPROTONOSUPPORT, errno.EPERM,
               errno.EACCES, errno.ENODEV, errno.ENOSYS}


def receive_exact(peer, expected):
    received = bytearray()
    deadline = time.monotonic() + TIMEOUT
    while len(received) < len(expected):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("Vsock peer data timed out")
        peer.settimeout(remaining)
        chunk = peer.recv(len(expected) - len(received))
        if not chunk:
            raise RuntimeError("Vsock peer closed before completing its data")
        received.extend(chunk)
    if received != expected:
        raise RuntimeError(f"Vsock peer data mismatch {bytes(received)!r}")


def serve(ctx, listener):
    listener.settimeout(TIMEOUT)
    write_token(ctx, "vv-v0201-listening")
    peer, _ = listener.accept()
    with peer:
        receive_exact(peer, b"vv-v0201-guest-before\n")
        peer.settimeout(TIMEOUT)
        peer.sendall(b"vv-v0201-host-before\n")
        pause(ctx, "vv-v0201-before-pause", "vv-v0201-resumed")
        receive_exact(peer, b"vv-v0201-guest-after\n")
        peer.settimeout(TIMEOUT)
        peer.sendall(b"vv-v0201-host-after\n")
        if wait_phase(ctx, "vv-v0201-peer-verified"):
            write_token(ctx, "vv-v0201-verified")


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-v0201-ready"):
        return
    unix_path = None
    listener = None
    bound = False
    try:
        if ctx.backend.name in ("ch", "openvmm"):
            unix_path = Path(ctx.disk.rsplit(".", 1)[0] + f".vsock_{PORT}")
            listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            address = str(unix_path)
        else:
            if not hasattr(socket, "AF_VSOCK"):
                write_token(ctx, "vv-v0201-unavailable")
                ctx.skip("AF_VSOCK is unavailable")
                return
            listener = socket.socket(socket.AF_VSOCK, socket.SOCK_STREAM)
            address = (socket.VMADDR_CID_ANY, PORT)
        try:
            listener.bind(address)
            bound = True
            listener.listen(1)
        except OSError as error:
            if error.errno in UNAVAILABLE:
                write_token(ctx, "vv-v0201-unavailable")
                ctx.skip(f"vsock listener unavailable: {error}")
                return
            raise
        serve(ctx, listener)
    except OSError as error:
        if not bound and error.errno in UNAVAILABLE:
            write_token(ctx, "vv-v0201-unavailable")
            ctx.skip(f"vsock listener unavailable: {error}")
            return
        raise
    finally:
        if listener is not None:
            listener.close()
        if unix_path is not None and bound:
            unix_path.unlink(missing_ok=True)


def vmm_config():
    return {"opts": {"mmio_device": "vsock", "host_sync_disk": True}}
