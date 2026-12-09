# SPDX-License-Identifier: Apache-2.0
"""Write a marker into the virtio console socket for the guest."""
import socket
import time

from virtio.lifecycle import ready, wait_phase
from virtio.vmm import console_socket_path

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
MESSAGE = b"vv-c0203-host-input\n"


def send_input(ctx, data):
    """Connect to the console socket and write data."""
    path = console_socket_path(ctx.disk)
    deadline = time.monotonic() + 5
    while True:
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as peer:
                peer.connect(path)
                peer.sendall(data)
                time.sleep(1)
            ctx.log(f"sent console input {data!r}")
            return
        except (FileNotFoundError, ConnectionRefusedError):
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)


def run(ctx):
    ready(ctx)
    if not wait_phase(ctx, "vv-c0203-ready"):
        return
    send_input(ctx, MESSAGE)


def vmm_config():
    return {"opts": {"console_socket": True}}
