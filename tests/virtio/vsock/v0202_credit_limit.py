# SPDX-License-Identifier: Apache-2.0
"""Send more stream data than the guest initially grants."""
import errno
from pathlib import Path
import socket

from virtio.lifecycle import ready, wait_phase, write_token

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
PORT = 52202
TIMEOUT = 20.0
DATA = bytes(ord("a") + i % 26 for i in range(200))
UNAVAILABLE = {errno.EAFNOSUPPORT, errno.EPROTONOSUPPORT, errno.EPERM,
               errno.EACCES, errno.ENODEV, errno.ENOSYS}


def serve(ctx, listener):
    listener.settimeout(TIMEOUT)
    write_token(ctx, "vv-v0202-listening")
    peer, _ = listener.accept()
    with peer:
        peer.settimeout(TIMEOUT)
        peer.sendall(DATA)
        ctx.log(f"sent {len(DATA)} bytes to the guest")
        wait_phase(ctx, "vv-v0202-received")


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-v0202-ready"):
        return
    unix_path = None
    if ctx.backend.name in ("ch", "openvmm"):
        unix_path = Path(ctx.disk.rsplit(".", 1)[0] + f".vsock_{PORT}")
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        address = str(unix_path)
    else:
        if not hasattr(socket, "AF_VSOCK"):
            write_token(ctx, "vv-v0202-unavailable")
            ctx.skip("AF_VSOCK is unavailable")
            return
        listener = socket.socket(socket.AF_VSOCK, socket.SOCK_STREAM)
        address = (socket.VMADDR_CID_ANY, PORT)
    try:
        try:
            listener.bind(address)
            listener.listen(1)
        except OSError as error:
            if error.errno in UNAVAILABLE:
                write_token(ctx, "vv-v0202-unavailable")
                ctx.skip(f"vsock listener unavailable: {error}")
                return
            raise
        serve(ctx, listener)
    finally:
        listener.close()
        if unix_path is not None:
            unix_path.unlink(missing_ok=True)
