# SPDX-License-Identifier: Apache-2.0
"""Host side of net_offload_helpers.h.

Captured frames carry their virtio net header. A frame that still needs
its checksum or its segmentation is finished here from that metadata,
then every resulting frame is checked against the guest request.
"""

import struct

from virtio.lifecycle import wait_phase, write_token

VNET = struct.Struct("<BBHHHH")
NEEDS_CSUM = 1
GSO_TCPV4 = 1
GSO_UDP_L4 = 5
GSO_TCPV6 = 4
ETH = 14
SEQ = 1000


def payload(length):
    return bytes((index * 7 + 3) & 0xFF for index in range(length))


def _sum(data, total=0):
    if len(data) % 2:
        data += b"\0"
    for index in range(0, len(data), 2):
        total += data[index] << 8 | data[index + 1]
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return total


def _layers(frame):
    """Return IPv6 flag, IP header length, protocol and transport offset."""
    ipv6 = frame[12:14] == b"\x86\xdd"
    if ipv6:
        return True, 40, frame[ETH + 6], ETH + 40
    length = (frame[ETH] & 0xF) * 4
    return False, length, frame[ETH + 9], ETH + length


def _pseudo(frame, ipv6, protocol, length):
    if ipv6:
        addresses = frame[ETH + 8:ETH + 40]
    else:
        addresses = frame[ETH + 12:ETH + 20]
    return _sum(addresses) + length + protocol


def _transport_checksum(frame):
    ipv6, _, protocol, start = _layers(frame)
    segment = frame[start:]
    return _sum(segment, _pseudo(frame, ipv6, protocol, len(segment)))


def _complete(frame, start, offset):
    frame = bytearray(frame)
    value = (~_sum(bytes(frame[start:]))) & 0xFFFF
    frame[start + offset:start + offset + 2] = value.to_bytes(2, "big")
    return bytes(frame)


def _segment(frame, size):
    """Cut a TCP or UDP super frame into frames of size payload bytes."""
    ipv6, ip_length, protocol, start = _layers(frame)
    tcp = protocol == 6
    header = start + ((frame[start + 12] >> 4) * 4 if tcp else 8)
    data = frame[header:]
    frames = []
    for index, offset in enumerate(range(0, len(data), size)):
        chunk = data[offset:offset + size]
        last = offset + size >= len(data)
        out = bytearray(frame[:header] + chunk)
        l4_length = header - start + len(chunk)
        if ipv6:
            out[ETH + 4:ETH + 6] = l4_length.to_bytes(2, "big")
        else:
            out[ETH + 2:ETH + 4] = (ip_length + l4_length).to_bytes(2, "big")
            ident = (int.from_bytes(frame[ETH + 4:ETH + 6], "big") + index)
            out[ETH + 4:ETH + 6] = (ident & 0xFFFF).to_bytes(2, "big")
            out[ETH + 10:ETH + 12] = b"\0\0"
            value = (~_sum(bytes(out[ETH:start]))) & 0xFFFF
            out[ETH + 10:ETH + 12] = value.to_bytes(2, "big")
        if tcp:
            sequence = int.from_bytes(frame[start + 4:start + 8], "big") + offset
            out[start + 4:start + 8] = (sequence & 0xFFFFFFFF).to_bytes(4, "big")
            if not last:
                out[start + 13] &= ~0x09
        else:
            out[start + 4:start + 6] = l4_length.to_bytes(2, "big")
        field = start + (16 if tcp else 6)
        out[field:field + 2] = b"\0\0"
        value = (~_transport_checksum(bytes(out))) & 0xFFFF
        if not tcp and value == 0:
            value = 0xFFFF
        out[field:field + 2] = value.to_bytes(2, "big")
        frames.append(bytes(out))
    return frames


def finish(captured):
    """Apply pending checksum and segmentation metadata of one capture."""
    flags, gso_type, _, gso_size, csum_start, csum_offset = VNET.unpack_from(captured)
    frame = captured[VNET.size:]
    if gso_type & 0x7F:
        if not flags & NEEDS_CSUM:
            raise RuntimeError(f"GSO frame without NEEDS_CSUM, flags 0x{flags:02x}")
        return _segment(frame, gso_size)
    if flags & NEEDS_CSUM:
        return [_complete(frame, csum_start, csum_offset)]
    return [frame]


def check(frames, length, size, tcp):
    """Verify headers, checksums, sizes and the reassembled payload."""
    expected = payload(length)
    received = b""
    for number, frame in enumerate(frames):
        ipv6, ip_length, protocol, start = _layers(frame)
        if protocol != (6 if tcp else 17):
            raise RuntimeError(f"frame {number} carries protocol {protocol}")
        if not ipv6 and _sum(frame[ETH:start]) != 0xFFFF:
            raise RuntimeError(f"frame {number} IPv4 header checksum is invalid")
        declared = int.from_bytes(frame[ETH + (4 if ipv6 else 2):
                                        ETH + (6 if ipv6 else 4)], "big")
        if declared != len(frame) - ETH - (40 if ipv6 else 0):
            raise RuntimeError(f"frame {number} IP length {declared} does not "
                               f"match {len(frame)} captured bytes")
        if _transport_checksum(frame) != 0xFFFF:
            raise RuntimeError(f"frame {number} transport checksum is invalid")
        header = start + ((frame[start + 12] >> 4) * 4 if tcp else 8)
        data = frame[header:]
        if len(data) > size:
            raise RuntimeError(f"frame {number} carries {len(data)} bytes, "
                               f"more than {size}")
        if tcp:
            sequence = int.from_bytes(frame[start + 4:start + 8], "big")
            if sequence != SEQ + len(received):
                raise RuntimeError(f"frame {number} sequence {sequence}, "
                                   f"expected {SEQ + len(received)}")
        received += data
    if received != expected:
        raise RuntimeError(f"reassembled payload of {len(received)} bytes "
                           f"differs from the {length} bytes sent")


def verify_offload(ctx, peer, name, length, size, tcp):
    """Capture the guest frames, finish their offloads and verify them."""
    capture = peer.start_capture(ctx, name)
    if capture is None or not wait_phase(ctx, f"vv-{name}-sent"):
        return
    if not capture:
        write_token(ctx, f"vv-{name}-uncaptured")
        ctx.log("host cannot capture TX frames on this backend")
        return
    frames = []
    while True:
        captured = peer.capture(ctx, timeout=10.0 if not frames else 1.0)
        if captured is None:
            break
        frames.extend(finish(captured))
    if not frames:
        raise RuntimeError("Host did not receive the offloaded frame")
    check(frames, length, size, tcp)
    write_token(ctx, f"vv-{name}-received")
    ctx.log(f"host verified {len(frames)} offloaded frames")
