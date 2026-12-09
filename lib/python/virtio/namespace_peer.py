# SPDX-License-Identifier: Apache-2.0
"""Raw frame peer for a TAP inside the network namespace of a VMM.

Run inside the namespace, the script injects frames read as hex lines
on stdin and reports frames written by the VMM as "rx <hex>" lines. The
packet socket is not bound to an interface, so capture continues when
the VMM recreates the TAP, for example on restore. With "vnet" as the
third argument, captured frames start with the virtio net header that
carries their checksum and segmentation metadata.
"""

import contextlib
import errno
import os
import select
import socket
import struct
import sys
import time

ETH_P_ALL = 3
SOL_PACKET = 263
PACKET_AUXDATA = 8
PACKET_VNET_HDR = 15
VNET_HEADER = 10
TP_STATUS_VLAN_VALID = 1 << 4
TP_STATUS_VLAN_TPID_VALID = 1 << 6
AUXDATA = struct.Struct("=IIIHHHH")


def restore_vlan(frame, ancillary):
    """Reinsert the outer VLAN tag that the kernel moved into metadata."""
    for level, kind, data in ancillary:
        if level != SOL_PACKET or kind != PACKET_AUXDATA:
            continue
        status, _, _, _, _, tci, tpid = AUXDATA.unpack_from(data)
        if status & TP_STATUS_VLAN_VALID:
            if not status & TP_STATUS_VLAN_TPID_VALID:
                tpid = 0x8100
            return frame[:12] + struct.pack("!HH", tpid, tci) + frame[12:]
    return frame


def send(packet, tap, frame, vmm_pid, timeout=10.0):
    """Send through the TAP, waiting while the VMM recreates it."""
    deadline = time.monotonic() + timeout
    while True:
        try:
            return packet.sendto(frame, (tap, 0))
        except OSError as error:
            if error.errno not in (errno.ENODEV, errno.ENXIO, errno.ENETDOWN):
                raise
            os.kill(vmm_pid, 0)
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)


def _socket():
    return socket.socket(socket.AF_PACKET, socket.SOCK_RAW,
                         socket.htons(ETH_P_ALL))


def serve(tap, vmm_pid, stream, vnet=False):
    """Inject and capture frames. vnet captures on a second socket so that
    injected frames need no virtio net header."""
    with contextlib.ExitStack() as stack:
        packet = stack.enter_context(_socket())
        capture = stack.enter_context(_socket()) if vnet else packet
        capture.setsockopt(SOL_PACKET, PACKET_AUXDATA, 1)
        if vnet:
            capture.setsockopt(SOL_PACKET, PACKET_VNET_HDR, 1)
        header = VNET_HEADER if vnet else 0
        stream.write("ready\n")
        stream.flush()
        pending = b""
        while True:
            try:
                os.kill(vmm_pid, 0)
            except ProcessLookupError:
                return
            ready, _, _ = select.select([capture, 0], [], [], 0.5)
            if capture in ready:
                data, ancillary, _, address = capture.recvmsg(
                    header + 65536, socket.CMSG_SPACE(AUXDATA.size))
                if address[0] == tap and address[2] != socket.PACKET_OUTGOING:
                    data = data[:header] + restore_vlan(data[header:], ancillary)
                    stream.write(f"rx {data.hex()}\n")
                    stream.flush()
            if 0 in ready:
                data = os.read(0, 65536)
                if not data:
                    return
                pending += data
                while b"\n" in pending:
                    line, pending = pending.split(b"\n", 1)
                    frame = bytes.fromhex(line.decode())
                    sent = send(packet, tap, frame, vmm_pid)
                    stream.write("sent\n" if sent == len(frame) else "short\n")
                    stream.flush()


if __name__ == "__main__":
    serve(sys.argv[1], int(sys.argv[2]), sys.stdout,
          len(sys.argv) > 3 and sys.argv[3] == "vnet")
