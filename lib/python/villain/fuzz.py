# SPDX-License-Identifier: Apache-2.0
"""
Coverage-guided mutation fuzzer for virtio VMMs.

Replays fuzz blobs through a minimal guest that sets up a virtio vring
according to the blob contents, kicks the device, then shuts down.
Coverage data from an instrumented VMM guides corpus expansion.
"""

import argparse
import functools
import glob
import hashlib
import os
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

from rig import execution, host, images, initramfs, process, revision
from rig.cli import ShortFirstHelpFormatter, normalize_memory
from villain import vmm
from villain.cli import print_banner
from rig.diagnostics import (
    FATAL_SIGNALS as _FATAL_SIGNALS, SECURITY_ORDER as _SECURITY_ORDER,
    classify_vmm_output as _classify_vmm_output, fault_class as _fault_class,
    is_sanitizer_noise_line as _is_sanitizer_noise_line,
    security_triage as _security_triage,
)

_SCRIPT_DIR = str(Path(__file__).resolve().parents[3])
_fuzz_vsock_cid = 3
_fuzz_vsock_cid_lock = threading.Lock()

sys.stdout.reconfigure(line_buffering=True)


# --- Blob Format ---

BLOB_SIZE = 4096
INPUT_SIZE = 64 * 1024
DISK_SIZE = 64 * 1024 * 1024
PMEM_SIZE = 128 * 1024 * 1024
IOMMU_DISK_SIZE = 1024 * 1024
DISK_SECTOR_SIZE = 512
FUZZ_BLOB_MAGIC = b"VVFZ"
FUZZ_BLOB_VERSION = 1
FUZZ_BLOB_HEADER_FMT = "<4sHH"
FUZZ_BLOB_HEADER_SIZE = struct.calcsize(FUZZ_BLOB_HEADER_FMT)
FUZZ_SEGMENT_HEADER_FMT = "<HHI"
FUZZ_SEGMENT_HEADER_SIZE = struct.calcsize(FUZZ_SEGMENT_HEADER_FMT)
VIRTIO_PCI_DEVICE_NET = 0x1041
VIRTIO_PCI_DEVICE_BLK = 0x1042
HEADER_FMT = "<HHHH"  # queue_size, num_descs, avail_idx, avail_count
HEADER_SIZE = struct.calcsize(HEADER_FMT)
DESC_FMT = "<IHH"  # len: u32, flags: u16, next: u16
DESC_SIZE = struct.calcsize(DESC_FMT)


def make_blob(queue_size, descs, avail_idx, avail_ring, payload):
    """Create a fuzz blob from components."""
    num_descs = len(descs)
    avail_count = len(avail_ring)

    hdr = struct.pack(HEADER_FMT, queue_size, num_descs, avail_idx, avail_count)
    desc_data = b"".join(struct.pack(DESC_FMT, d[0], d[1], d[2]) for d in descs)
    avail_data = struct.pack(f"<{avail_count}H", *avail_ring)
    blob = hdr + desc_data + avail_data + payload

    # Pad or truncate to BLOB_SIZE
    if len(blob) > BLOB_SIZE:
        blob = blob[:BLOB_SIZE]
    else:
        blob = blob + b"\x00" * (BLOB_SIZE - len(blob))
    return blob


def make_seed():
    """Create a minimal seed blob: single read of sector 0."""
    # blk header: type=0 (IN), ioprio=0, sector=0 → 16 bytes
    # data: 512 bytes writable
    # status: 1 byte writable
    payload = struct.pack("<IIQ", 0, 0, 0)  # header (16 bytes)
    payload += b"\x00" * 512  # data buffer
    payload += b"\xff"  # status byte

    descs = [
        # (len, flags, next)
        (16, 0x01, 1),    # header: NEXT, readable
        (512, 0x03, 2),   # data: NEXT | WRITE
        (1, 0x02, 0),     # status: WRITE
    ]
    avail_ring = [0]  # head at desc 0

    return make_blk_blob(make_blob(16, descs, 1, avail_ring, payload))


class FuzzSegment:
    """A queue blob and the virtio device queue it targets."""

    def __init__(self, device_id, queue_index, vq):
        self.device_id = device_id
        self.queue_index = queue_index
        self.vq = vq


class FuzzBlob:
    """Versioned outer framing for one or more virtqueue segments."""

    def __init__(self, segments):
        self.segments = segments

    @classmethod
    def parse(cls, blob):
        blob = bytes(blob)
        if not blob.startswith(FUZZ_BLOB_MAGIC):
            raise ValueError("missing fuzz blob magic")
        if len(blob) < FUZZ_BLOB_HEADER_SIZE:
            raise ValueError("truncated fuzz blob header")
        _magic, version, count = struct.unpack_from(FUZZ_BLOB_HEADER_FMT,
                                                    blob, 0)
        if version != FUZZ_BLOB_VERSION:
            raise ValueError(f"unsupported fuzz blob version {version}")
        offset = FUZZ_BLOB_HEADER_SIZE
        segments = []
        for _ in range(count):
            if offset + FUZZ_SEGMENT_HEADER_SIZE > len(blob):
                raise ValueError("truncated fuzz segment header")
            device_id, queue_index, length = struct.unpack_from(
                FUZZ_SEGMENT_HEADER_FMT, blob, offset)
            offset += FUZZ_SEGMENT_HEADER_SIZE
            if length > len(blob) - offset:
                raise ValueError("truncated fuzz segment")
            segments.append(FuzzSegment(device_id, queue_index,
                                        VqBlob.parse(blob[offset:offset + length])))
            offset += length
        if not segments:
            raise ValueError("fuzz blob has no segments")
        return cls(segments)

    def serialize(self):
        if not self.segments:
            raise ValueError("fuzz blob has no segments")
        data = bytearray(struct.pack(FUZZ_BLOB_HEADER_FMT, FUZZ_BLOB_MAGIC,
                                     FUZZ_BLOB_VERSION, len(self.segments)))
        for segment in self.segments:
            vq_blob = segment.vq.serialize()
            data.extend(struct.pack(FUZZ_SEGMENT_HEADER_FMT,
                                    segment.device_id & 0xffff,
                                    segment.queue_index & 0xffff,
                                    len(vq_blob)))
            data.extend(vq_blob)
        if len(data) > INPUT_SIZE:
            raise ValueError("fuzz blob exceeds input section")
        data.extend(b"\x00" * (INPUT_SIZE - len(data)))
        return bytes(data)


def make_blk_blob(vring, queue_index=0):
    """Wrap a single virtqueue blob as a blk segment on a request queue."""
    return FuzzBlob(
        [FuzzSegment(VIRTIO_PCI_DEVICE_BLK, queue_index, VqBlob.parse(vring))]
    ).serialize()


# virtio_blk request types (include/villain/virtio_spec.h)
VIRTIO_BLK_T_IN = 0
VIRTIO_BLK_T_OUT = 1
VIRTIO_BLK_T_FLUSH = 4
VIRTIO_BLK_T_GET_ID = 8
VIRTIO_BLK_T_GET_LIFETIME = 10
VIRTIO_BLK_T_DISCARD = 11
VIRTIO_BLK_T_WRITE_ZEROES = 13

# Data buffer sizes the device fills or reads for each shaped request.
VIRTIO_BLK_ID_BYTES = 20        # GET_ID string length
_BLK_LIFETIME_LEN = 12          # virtio_blk_lifetime struct
_BLK_DISCARD_SEG_LEN = 16       # virtio_blk_discard_write_zeroes struct
_BLK_DESC_F_NEXT = 0x01
_BLK_DESC_F_WRITE = 0x02


def _blk_request_blob(req_type, sector, data, data_writable, queue_index=0):
    """Build a valid blk request: header, optional data, status byte.

    data is the middle descriptor bytes, or None for a header plus status
    request like FLUSH. data_writable marks the data buffer as device
    filled rather than guest supplied. queue_index selects the request
    queue the segment targets.
    """
    payload = bytearray(struct.pack("<IIQ", req_type, 0, sector))
    if data is None:
        descs = [[16, _BLK_DESC_F_NEXT, 1], [1, _BLK_DESC_F_WRITE, 0]]
        payload += b"\xff"
    else:
        data_flags = _BLK_DESC_F_NEXT
        if data_writable:
            data_flags |= _BLK_DESC_F_WRITE
        descs = [
            [16, _BLK_DESC_F_NEXT, 1],
            [len(data), data_flags, 2],
            [1, _BLK_DESC_F_WRITE, 0],
        ]
        payload += bytes(data)
        payload += b"\xff"
    return make_blk_blob(make_blob(16, descs, 1, [0], bytes(payload)),
                         queue_index)


def blk_request_seeds():
    """One valid blob per blk request type, keyed by a short name.

    Every type seeds request queue 0, and read and write seed the second
    request queue so the higher queue steering path runs.
    """
    discard_seg = struct.pack("<QII", 0, 1, 0)  # sector, num_sectors, flags
    seeds = {
        "in": _blk_request_blob(VIRTIO_BLK_T_IN, 0, b"\x00" * 512, True),
        "out": _blk_request_blob(VIRTIO_BLK_T_OUT, 0, b"\x00" * 512, False),
        "flush": _blk_request_blob(VIRTIO_BLK_T_FLUSH, 0, None, False),
        "get_id": _blk_request_blob(VIRTIO_BLK_T_GET_ID, 0,
                                    b"\x00" * VIRTIO_BLK_ID_BYTES, True),
        "get_lifetime": _blk_request_blob(VIRTIO_BLK_T_GET_LIFETIME, 0,
                                          b"\x00" * _BLK_LIFETIME_LEN, True),
        "discard": _blk_request_blob(VIRTIO_BLK_T_DISCARD, 0,
                                     discard_seg, False),
        "write_zeroes": _blk_request_blob(VIRTIO_BLK_T_WRITE_ZEROES, 0,
                                          discard_seg, False),
        "in_q1": _blk_request_blob(VIRTIO_BLK_T_IN, 0, b"\x00" * 512, True,
                                   queue_index=1),
        "out_q1": _blk_request_blob(VIRTIO_BLK_T_OUT, 0, b"\x00" * 512, False,
                                    queue_index=1),
    }
    return seeds


# virtio-net control queue (include/villain/virtio_spec.h). With the fuzz net device
# booted at num_queues=2 the queues are rx=0, tx=1, and the control queue
# at index 2 once VIRTIO_NET_F_CTRL_VQ is negotiated by the guest.
VIRTIO_NET_F_CTRL_VQ = 17
VIRTIO_NET_CTRL_MQ = 4
VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET = 0
_NET_CTRL_QUEUE = 2


def _net_ctrl_blob(cls, command, data):
    """Build a net control request on the control queue: hdr, data, ack.

    data is the command payload bytes, or None for a header plus ack
    request with no command data.
    """
    payload = bytearray(struct.pack("<BB", cls & 0xff, command & 0xff))
    if data is None:
        descs = [[2, _BLK_DESC_F_NEXT, 1], [1, _BLK_DESC_F_WRITE, 0]]
    else:
        descs = [
            [2, _BLK_DESC_F_NEXT, 1],
            [len(data), _BLK_DESC_F_NEXT, 2],
            [1, _BLK_DESC_F_WRITE, 0],
        ]
        payload += bytes(data)
    payload += b"\xff"  # ack byte the device writes
    vring = make_blob(16, descs, 1, [0], bytes(payload))
    return FuzzBlob([FuzzSegment(VIRTIO_PCI_DEVICE_NET, _NET_CTRL_QUEUE,
                                 VqBlob.parse(vring))]).serialize()


def net_ctrl_seeds():
    """Valid and malformed net control queue requests, keyed by name."""
    return {
        "mq_pairs_set": _net_ctrl_blob(VIRTIO_NET_CTRL_MQ,
                                       VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET,
                                       struct.pack("<H", 1)),
        "bad_class": _net_ctrl_blob(0xff, 0x00, b"\x00\x00"),
        "bad_command": _net_ctrl_blob(VIRTIO_NET_CTRL_MQ, 0xff, b"\x00\x00"),
        "mq_no_data": _net_ctrl_blob(VIRTIO_NET_CTRL_MQ,
                                     VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET, None),
    }


# virtio-mem guest request type (include/villain/virtio_spec.h).
VIRTIO_MEM_REQ_STATE = 3


def _device_seg_blob(device, queue_index, descs, payload):
    """Wrap descriptors and payload as one segment for a device queue."""
    device_id = _DEVICE_MAP[device][2]
    vring = make_blob(16, descs, 1, [0], bytes(payload))
    return FuzzBlob([FuzzSegment(device_id, queue_index,
                                 VqBlob.parse(vring))]).serialize()


def device_seeds():
    """One minimal valid seed per device, keyed by (device, name).

    Each seed targets the primary data queue of a device with buffers
    of the right direction and size so a focused run has a foothold in
    that device instead of starting from noise.
    """
    n = _BLK_DESC_F_NEXT
    w = _BLK_DESC_F_WRITE
    net_tx = struct.pack("<BBHHHH", 0, 0, 0, 0, 0, 0) + b"\x00" * 64
    mem_req = struct.pack("<HHHHQHHHH", VIRTIO_MEM_REQ_STATE, 0, 0, 0,
                          0, 1, 0, 0, 0)
    # A valid virtio-vsock stream connection request to the host cid, so
    # CH parses a real packet and drives the muxer and connection state
    # machine instead of dropping an all-zero header. Fields, all little
    # endian: src_cid, dst_cid, src_port, dst_port, len, type, op, flags,
    # buf_alloc, fwd_cnt. type=STREAM(1), op=REQUEST(1), dst_cid=HOST(2).
    vsock_req = struct.pack("<QQIIIHHIII", 3, 2, 1234, 5678, 0, 1, 1,
                            0, 262144, 0)
    # A vsock stream data packet (op=RW=5) with a matching payload length,
    # to exercise the length check and the data descriptor path in the
    # packet parser, a route the request seed does not take.
    vsock_data = b"vv-fuzz-data"
    vsock_rw = struct.pack("<QQIIIHHIII", 3, 2, 1234, 5678, len(vsock_data),
                           1, 5, 0, 262144, 0) + vsock_data
    return {
        # rng: one writable buffer the device fills with random bytes
        ("rng", "fill"): _device_seg_blob("rng", 0, [[16, w, 0]],
                                          b"\x00" * 16),
        # console: a readable transmit buffer on the tx queue
        ("console", "tx"): _device_seg_blob("console", 1, [[8, 0, 0]],
                                            b"vv-fuzz\n"),
        # net: readable frame with a 10 byte header on the tx queue
        ("net", "tx"): _device_seg_blob("net", 1, [[10, n, 1], [64, 0, 0]],
                                        net_tx),
        # net: a writable receive buffer on the rx queue
        ("net", "rx"): _device_seg_blob("net", 0, [[74, w, 0]],
                                        b"\x00" * 74),
        # vsock: a valid stream connection request on the tx queue, so
        # the muxer and connection state machine actually run
        ("vsock", "tx"): _device_seg_blob("vsock", 1, [[44, 0, 0]],
                                          vsock_req),
        # vsock: a stream data packet, header then payload, to reach the
        # length check and data descriptor path in the packet parser
        ("vsock", "rw"): _device_seg_blob(
            "vsock", 1, [[44, n, 1], [len(vsock_data), 0, 0]], vsock_rw),
        # balloon: a readable page frame number on the inflate queue
        ("balloon", "inflate"): _device_seg_blob("balloon", 0, [[4, 0, 0]],
                                                 b"\x00" * 4),
        # mem: a readable request and a writable response on the guest queue
        ("mem", "state"): _device_seg_blob("mem", 0, [[24, n, 1], [10, w, 0]],
                                           mem_req + b"\x00" * 10),
    }


# --- Mutation Engine ---

def mutate(blob):
    """Mutate one segment of a versioned blob, returning a versioned blob."""
    fb = FuzzBlob.parse(blob)
    segment = random.choice(fb.segments)
    data = bytearray(segment.vq.serialize())
    if _STRUCT_PRESERVE:
        strategy = _payload_only_mutate
    else:
        strategy = random.choice([
            _bit_flip,
            _byte_arith,
            _interesting_16,
            _desc_flags,
            _avail_corrupt,
            _payload_noise,
            _chain_shuffle,
            _splice_corpus,
            _grow_desc,
            _shrink_desc,
            _header_corrupt,
            _avail_ring_replay,
            _desc_addr_mutate,
            _queue_size_mutate,
            _endian_swap,
            _zero_fill_region,
            _duplicate_desc,
            _indirect_inject,
            _structural_mutate,
            _multi_strategy,
        ])
    segment.vq = VqBlob.parse(bytes(strategy(data)))
    return fb.serialize()


def _bit_flip(data):
    for _ in range(random.randint(1, 4)):
        pos = random.randint(0, len(data) - 1)
        bit = random.randint(0, 7)
        data[pos] ^= (1 << bit)
    return data


def _byte_arith(data):
    pos = random.randint(0, len(data) - 1)
    delta = random.randint(-35, 35)
    data[pos] = (data[pos] + delta) & 0xFF
    return data


INTERESTING_16 = [0, 1, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF]


def _interesting_16(data):
    if len(data) < 2:
        return data
    pos = random.randint(0, len(data) - 2)
    val = random.choice(INTERESTING_16)
    struct.pack_into("<H", data, pos, val)
    return data


def _desc_flags(data):
    """Randomize the flags field of a random descriptor."""
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    if num_descs == 0:
        return data
    idx = random.randint(0, num_descs - 1)
    offset = HEADER_SIZE + idx * DESC_SIZE + 4  # flags is at +4 in desc
    if offset + 2 <= len(data):
        val = random.randint(0, 0xFFFF)
        struct.pack_into("<H", data, offset, val)
    return data


def _avail_corrupt(data):
    """Corrupt avail_idx or an avail ring entry."""
    # Overwrite avail_idx (bytes 4-5 in header)
    val = random.randint(0, 0xFFFF)
    struct.pack_into("<H", data, 4, val)
    return data


def _payload_noise(data):
    """Write random bytes into the payload region."""
    start = random.randint(HEADER_SIZE, len(data) - 1)
    length = random.randint(1, min(32, len(data) - start))
    for i in range(length):
        data[start + i] = random.randint(0, 255)
    return data


def _chain_shuffle(data):
    """Swap next pointers between two random descriptors."""
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    if num_descs < 2:
        return data
    a, b = random.sample(range(num_descs), 2)
    off_a = HEADER_SIZE + a * DESC_SIZE + 6  # next is at +6 in desc (len:4 + flags:2)
    off_b = HEADER_SIZE + b * DESC_SIZE + 6
    if off_a + 2 <= len(data) and off_b + 2 <= len(data):
        va = struct.unpack_from("<H", data, off_a)[0]
        vb = struct.unpack_from("<H", data, off_b)[0]
        struct.pack_into("<H", data, off_a, vb)
        struct.pack_into("<H", data, off_b, va)
    return data


# Module-level corpus reference for splice mutation
_corpus_ref = []

# When True, mutate() fuzzes only the payload and leaves the ring valid,
# so the device accepts the request and deeper handler code runs.
_STRUCT_PRESERVE = False


def _splice_corpus(data):
    """Crossover with another corpus segment at a random boundary."""
    if not _corpus_ref:
        return _bit_flip(data)
    try:
        other_fb = FuzzBlob.parse(random.choice(_corpus_ref))
    except ValueError:
        return _bit_flip(data)
    other = bytearray(random.choice(other_fb.segments).vq.serialize())
    if len(other) != len(data):
        other = (other + bytearray(len(data)))[:len(data)]
    # Pick a crossover point
    point = random.randint(1, len(data) - 1)
    data[point:] = other[point:]
    return data


def _grow_desc(data):
    """Add a descriptor by incrementing num_descs."""
    qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, data, 0)
    # Don't grow beyond what fits
    max_descs = (BLOB_SIZE - HEADER_SIZE - ac * 2) // DESC_SIZE
    if nd >= max_descs or nd >= 128:
        return data
    # Increment num_descs
    nd += 1
    struct.pack_into(HEADER_FMT, data, 0, qs, nd, ai, ac)
    # Write a random descriptor at the new slot
    off = HEADER_SIZE + (nd - 1) * DESC_SIZE
    if off + DESC_SIZE <= len(data):
        length = random.choice([1, 16, 512, 4096])
        flags = random.choice([0x00, 0x01, 0x02, 0x03])
        next_idx = random.randint(0, nd - 1)
        struct.pack_into(DESC_FMT, data, off, length, flags, next_idx)
    return data


def _shrink_desc(data):
    """Remove the last descriptor by decrementing num_descs."""
    qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, data, 0)
    if nd <= 1:
        return data
    nd -= 1
    struct.pack_into(HEADER_FMT, data, 0, qs, nd, ai, ac)
    return data


def _header_corrupt(data):
    """Corrupt the virtio_blk_req header fields (type, ioprio, sector).

    Targets the first 16 bytes of the payload region which corresponds
    to the device-level request header that gets mapped from descriptor 0.
    """
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    # Payload starts after header + descs + avail entries
    payload_off = HEADER_SIZE + num_descs * DESC_SIZE + hdr[3] * 2
    if payload_off + 16 > len(data):
        return _bit_flip(data)
    field = random.choice(["type", "ioprio", "sector"])
    if field == "type":
        val = random.choice([0, 1, 4, 5, 8, 11, 13, 0xFF, 0x7FFFFFFF, 0x80000000])
        struct.pack_into("<I", data, payload_off, val)
    elif field == "ioprio":
        struct.pack_into("<I", data, payload_off + 4, random.randint(0, 0xFFFFFFFF))
    else:
        struct.pack_into("<Q", data, payload_off + 8, random.choice([
            0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFFFFFFFFFF,
        ]))
    return data


def _avail_ring_replay(data):
    """Duplicate an avail ring entry, causing the same head to be processed twice."""
    qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, data, 0)
    if ac < 1 or nd < 1:
        return data
    avail_start = HEADER_SIZE + nd * DESC_SIZE
    if avail_start + ac * 2 > len(data):
        return data
    # Read the first entry and duplicate it into a second slot
    first_entry = struct.unpack_from("<H", data, avail_start)[0]
    if ac < 2:
        # Grow avail_count to make room
        ac = 2
        struct.pack_into(HEADER_FMT, data, 0, qs, nd, ai, ac)
    slot = random.randint(1, ac - 1)
    off = avail_start + slot * 2
    if off + 2 <= len(data):
        struct.pack_into("<H", data, off, first_entry)
    return data


INTERESTING_ADDRS = [0, 1, 0xFFF, 0x1000, 0xDEAD000, 0x7FFFFFFF, 0xFFFFFFFF]


def _desc_addr_mutate(data):
    """Replace a descriptor's implied address with an interesting value.

    Since the blob format doesn't carry full 64-bit addrs (the guest binary
    builds them), we corrupt the len field to trigger boundary conditions
    in addr+len overflow checks.
    """
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    if num_descs == 0:
        return data
    idx = random.randint(0, num_descs - 1)
    off = HEADER_SIZE + idx * DESC_SIZE
    if off + 4 <= len(data):
        val = random.choice(INTERESTING_ADDRS)
        struct.pack_into("<I", data, off, val)
    return data


def _queue_size_mutate(data):
    """Alter queue_size to invalid values."""
    vals = [0, 1, 3, 7, 15, 127, 255, 256, 512, 1024, 32768, 65535]
    struct.pack_into("<H", data, 0, random.choice(vals))
    return data


def _endian_swap(data):
    """Swap byte order of a random 16 or 32-bit field."""
    if len(data) < 4:
        return data
    width = random.choice([2, 4])
    pos = random.randint(0, len(data) - width)
    chunk = data[pos:pos + width]
    data[pos:pos + width] = chunk[::-1]
    return data


def _zero_fill_region(data):
    """Zero out a random contiguous region."""
    start = random.randint(0, len(data) - 1)
    length = random.randint(1, min(64, len(data) - start))
    data[start:start + length] = b'\x00' * length
    return data


def _duplicate_desc(data):
    """Copy one descriptor over another (aliased buffer)."""
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    if num_descs < 2:
        return data
    src, dst = random.sample(range(num_descs), 2)
    src_off = HEADER_SIZE + src * DESC_SIZE
    dst_off = HEADER_SIZE + dst * DESC_SIZE
    if src_off + DESC_SIZE <= len(data) and dst_off + DESC_SIZE <= len(data):
        data[dst_off:dst_off + DESC_SIZE] = data[src_off:src_off + DESC_SIZE]
    return data


def _indirect_inject(data):
    """Turn a normal descriptor into an indirect one by setting INDIRECT flag."""
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    num_descs = min(hdr[1], 128)
    if num_descs == 0:
        return data
    idx = random.randint(0, num_descs - 1)
    flags_off = HEADER_SIZE + idx * DESC_SIZE + 4  # flags at +4
    if flags_off + 2 <= len(data):
        flags = struct.unpack_from("<H", data, flags_off)[0]
        flags |= 0x04  # VIRTQ_DESC_F_INDIRECT
        struct.pack_into("<H", data, flags_off, flags)
    return data


def _multi_strategy(data):
    """Apply 2-3 mutations in sequence for deeper exploration."""
    strategies = [
        _bit_flip, _byte_arith, _interesting_16, _desc_flags,
        _avail_corrupt, _payload_noise, _chain_shuffle,
        _desc_addr_mutate, _queue_size_mutate, _zero_fill_region,
    ]
    count = random.randint(2, 3)
    for _ in range(count):
        data = bytearray(random.choice(strategies)(data))
    return data


def _payload_only_mutate(data):
    """Fuzz only the payload, leaving the descriptor ring, avail ring and
    header intact.

    A broken ring makes the device reset and the guest worker exit before
    the request runs, so most mutations never reach the device's request
    handler. Keeping the ring valid and editing only the buffer contents
    lets that handler run on fuzzed data (a blk request header, a net
    header, and so on), which is where the deeper code lives.
    """
    _, nd, _, ac = struct.unpack_from(HEADER_FMT, data, 0)
    nd = min(nd, MAX_DESCS)
    ac = min(ac, MAX_AVAIL)
    payload_off = HEADER_SIZE + nd * DESC_SIZE + ac * 2
    if payload_off >= len(data):
        return data
    region = len(data) - payload_off
    for _ in range(random.randint(1, 8)):
        pos = payload_off + random.randint(0, region - 1)
        r = random.random()
        if r < 0.4:
            data[pos] ^= (1 << random.randint(0, 7))
        elif r < 0.7:
            data[pos] = random.choice([0x00, 0x01, 0x7F, 0x80, 0xFF])
        else:
            data[pos] = random.randint(0, 255)
    return data


def _blob_ring_plausible(blob):
    """True if the blob's first segment describes a ring the device is
    likely to accept, so payload-only mutation reaches the handler.

    Checks a power of two queue size, a descriptor count within it, a non
    empty avail ring whose head points at a real descriptor, and a
    descriptor chain that terminates without a cycle. This is a bias, not
    a validator: it just steers structure-preserving mutation onto
    parents that run rather than ones the device rejects at parse.
    """
    try:
        fb = FuzzBlob.parse(blob)
    except ValueError:
        return False
    if not fb.segments:
        return False
    vq = fb.segments[0].vq
    qs = vq.queue_size
    nd = len(vq.descs)
    if qs == 0 or (qs & (qs - 1)) != 0 or qs > MAX_AVAIL:
        return False
    if nd == 0 or nd > qs:
        return False
    if not vq.avail_ring or vq.avail_idx == 0:
        return False
    head = vq.avail_ring[0]
    if head >= nd:
        return False
    seen = set()
    i = head
    while True:
        if i >= nd or i in seen:
            return False
        seen.add(i)
        if not (vq.descs[i][1] & 0x1):  # VRING_DESC_F_NEXT clear: chain ends
            return True
        i = vq.descs[i][2]


# --- Structure-aware mutation ---
#
# The byte-level strategies above edit a flat bytearray with fixed offset
# math. Changing num_descs or avail_count in the header does not move the
# descriptor, avail, and payload regions, so the layout silently desyncs.
# VqBlob parses a blob into a virtqueue object, lets operators mutate at
# the structural level (descriptors, chains, avail ring, header), then
# serializes back with a consistent byte layout. Semantic adversariality
# (out of range heads, chain loops, oversized lengths, num_descs greater
# than queue_size) is preserved; only the on-disk framing stays coherent
# so the guest parser reads exactly what the operator intended.

# Mirror the C harness clamps in include/villain/fuzz_input.h.
MAX_DESCS = 128       # FUZZ_MAX_DESCS
MAX_AVAIL = 256       # FUZZ_MAX_QUEUE_SIZE

# Structural operators only grow the rings, which would ratchet a blob to
# the hard maximum over successive mutations. A saturated blob makes the
# VMM process hundreds of request heads of long chains per run, wedging
# and hitting the timeout far more often. Keep structural blobs light: a
# handful of descriptors and heads still expresses chains, loops, and
# indirect tables, and num_descs above the default queue_size of 16.
SOFT_DESCS = 16
SOFT_AVAIL = 16

_F_NEXT = 0x01
_F_WRITE = 0x02
_F_INDIRECT = 0x04

# Virtio dictionary: lengths and flag combinations worth steering toward.
STRUCT_LENS = [0, 1, 15, 16, 17, 512, 4095, 4096,
               0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF]
STRUCT_FLAGS = [0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                0x0F, 0x8000, 0xFFFF]


class VqBlob:
    """Structured view of a fuzz blob: header, descriptors, avail, payload."""

    def __init__(self, queue_size, avail_idx, descs, avail_ring, payload):
        self.queue_size = queue_size
        self.avail_idx = avail_idx
        self.descs = descs            # list of [len, flags, next]
        self.avail_ring = avail_ring  # list of int (head indices)
        self.payload = bytes(payload)

    @classmethod
    def parse(cls, blob):
        """Tolerant parse mirroring the C side: clamp counts, stop at EOF."""
        blob = bytes(blob)
        if len(blob) < HEADER_SIZE:
            blob = blob + b"\x00" * (HEADER_SIZE - len(blob))
        qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, blob, 0)
        nd = min(nd, MAX_DESCS)
        ac = min(ac, MAX_AVAIL)

        off = HEADER_SIZE
        descs = []
        for _ in range(nd):
            if off + DESC_SIZE > len(blob):
                break
            descs.append(list(struct.unpack_from(DESC_FMT, blob, off)))
            off += DESC_SIZE

        avail_ring = []
        for _ in range(ac):
            if off + 2 > len(blob):
                break
            avail_ring.append(struct.unpack_from("<H", blob, off)[0])
            off += 2

        return cls(qs, ai, descs, avail_ring, blob[off:])

    def serialize(self):
        """Re-emit a BLOB_SIZE blob, trimming so every region fits."""
        descs = [
            (d[0] & 0xFFFFFFFF, d[1] & 0xFFFF, d[2] & 0xFFFF)
            for d in self.descs[:MAX_DESCS]
        ]
        avail = [v & 0xFFFF for v in self.avail_ring[:MAX_AVAIL]]

        def _fits():
            return (HEADER_SIZE + len(descs) * DESC_SIZE
                    + len(avail) * 2) <= BLOB_SIZE

        while not _fits() and avail:
            avail.pop()
        while not _fits() and descs:
            descs.pop()

        cap = BLOB_SIZE - HEADER_SIZE - len(descs) * DESC_SIZE - len(avail) * 2
        payload = self.payload[:max(0, cap)]
        return make_blob(self.queue_size & 0xFFFF, descs,
                         self.avail_idx & 0xFFFF, avail, payload)


def _op_set_len(vq):
    """Set a descriptor length to a boundary value."""
    if not vq.descs:
        return
    vq.descs[random.randrange(len(vq.descs))][0] = random.choice(STRUCT_LENS)


def _op_set_flags(vq):
    """Replace a descriptor's flags with an interesting combination."""
    if not vq.descs:
        return
    vq.descs[random.randrange(len(vq.descs))][1] = random.choice(STRUCT_FLAGS)


def _op_make_chain(vq):
    """Link every descriptor into a single NEXT chain 0->1->...->n-1."""
    n = len(vq.descs)
    if n < 2:
        return
    for i in range(n - 1):
        vq.descs[i][1] |= _F_NEXT
        vq.descs[i][2] = i + 1
    vq.descs[n - 1][1] &= ~_F_NEXT


def _op_make_loop(vq):
    """Point a descriptor's NEXT back to itself or an earlier slot."""
    n = len(vq.descs)
    if n == 0:
        return
    i = random.randrange(n)
    vq.descs[i][1] |= _F_NEXT
    vq.descs[i][2] = random.randint(0, n - 1)


def _op_make_indirect(vq):
    """Mark a descriptor INDIRECT (clearing NEXT) with a table-like length."""
    if not vq.descs:
        return
    i = random.randrange(len(vq.descs))
    vq.descs[i][1] = (vq.descs[i][1] | _F_INDIRECT) & ~_F_NEXT
    vq.descs[i][0] = random.choice([0, 16, 17, 32, 256, 4096])


def _op_insert_desc(vq):
    """Insert a fresh descriptor at a random position."""
    if len(vq.descs) >= SOFT_DESCS:
        return
    length = random.choice(STRUCT_LENS)
    flags = random.choice(STRUCT_FLAGS)
    nxt = random.randint(0, len(vq.descs)) if vq.descs else 0
    vq.descs.insert(random.randint(0, len(vq.descs)), [length, flags, nxt])


def _op_clone_desc(vq):
    """Duplicate a descriptor, aliasing its buffer."""
    if not vq.descs or len(vq.descs) >= SOFT_DESCS:
        return
    i = random.randrange(len(vq.descs))
    vq.descs.insert(i, list(vq.descs[i]))


def _op_remove_desc(vq):
    """Drop a descriptor, keeping at least one."""
    if len(vq.descs) <= 1:
        return
    vq.descs.pop(random.randrange(len(vq.descs)))


def _op_avail_point(vq):
    """Aim an avail ring entry at a boundary head index."""
    if not vq.avail_ring:
        vq.avail_ring = [0]
    n = max(1, len(vq.descs))
    vq.avail_ring[random.randrange(len(vq.avail_ring))] = random.choice(
        [0, n - 1, n, n + 1, 0xFFFF])


def _op_dup_avail(vq):
    """Replay a head by duplicating an avail ring entry."""
    if not vq.avail_ring or len(vq.avail_ring) >= SOFT_AVAIL:
        return
    vq.avail_ring.append(vq.avail_ring[random.randrange(len(vq.avail_ring))])


def _op_remove_avail(vq):
    """Drop an avail ring entry, keeping at least one."""
    if len(vq.avail_ring) <= 1:
        return
    vq.avail_ring.pop(random.randrange(len(vq.avail_ring)))


def _op_avail_idx(vq):
    """Set avail_idx to a boundary value."""
    vq.avail_idx = random.choice(
        [0, 1, len(vq.avail_ring), vq.queue_size,
         (vq.queue_size + 1) & 0xFFFF, 0xFFFF])


def _op_queue_size(vq):
    """Set queue_size to an invalid or boundary value."""
    vq.queue_size = random.choice(
        [0, 1, 3, 7, 15, 127, 256, 512, 1024, 32768, 65535])


# Keep valid block sectors within the worker disk.
_BLK_DISK_SECTORS = DISK_SIZE // DISK_SECTOR_SIZE
_BLK_VALID_TYPES = [
    VIRTIO_BLK_T_IN, VIRTIO_BLK_T_OUT, VIRTIO_BLK_T_FLUSH,
    VIRTIO_BLK_T_GET_ID, VIRTIO_BLK_T_GET_LIFETIME,
    VIRTIO_BLK_T_DISCARD, VIRTIO_BLK_T_WRITE_ZEROES,
]


def _op_blk_valid_header(vq):
    """Shape the outhdr with a valid blk type and an in-range sector."""
    if len(vq.payload) < 16:
        return
    payload = bytearray(vq.payload)
    struct.pack_into("<IIQ", payload, 0, random.choice(_BLK_VALID_TYPES), 0,
                     random.randint(0, _BLK_DISK_SECTORS - 1))
    vq.payload = bytes(payload)


def _op_blk_oob_sector(vq):
    """Shape the outhdr with a valid type but an out-of-range sector."""
    if len(vq.payload) < 16:
        return
    sector = random.choice([
        _BLK_DISK_SECTORS,
        _BLK_DISK_SECTORS + random.randint(1, 1 << 20),
        0xFFFFFFFFFFFFFFFF,
    ])
    payload = bytearray(vq.payload)
    struct.pack_into("<IIQ", payload, 0, random.choice(_BLK_VALID_TYPES), 0,
                     sector)
    vq.payload = bytes(payload)


_STRUCT_OPS = [
    _op_set_len, _op_set_flags, _op_make_chain, _op_make_loop,
    _op_make_indirect, _op_insert_desc, _op_clone_desc, _op_remove_desc,
    _op_avail_point, _op_dup_avail, _op_remove_avail, _op_avail_idx,
    _op_queue_size, _op_blk_valid_header, _op_blk_oob_sector,
]


def _structural_mutate(data):
    """Parse into a VqBlob, apply structural operators, serialize back."""
    vq = VqBlob.parse(bytes(data))
    for _ in range(random.randint(1, 3)):
        random.choice(_STRUCT_OPS)(vq)
    # Cap ring sizes so a parent that arrived saturated does not keep its
    # weight; structural exploration needs variety, not maximum length.
    del vq.descs[SOFT_DESCS:]
    del vq.avail_ring[SOFT_AVAIL:]
    return bytearray(vq.serialize())


# --- Coverage ---

# rustup ships llvm-profdata and llvm-cov via the llvm-tools component but
# installs them in the toolchain private rustlib bin and does not shim
# them onto PATH. Resolve them there so coverage guided fuzzing works on a
# stock rustup setup instead of silently downgrading to dumb fuzzing.
@functools.lru_cache(maxsize=None)
def _rustlib_bin():
    try:
        sysroot = subprocess.check_output(
            ["rustc", "--print", "sysroot"], text=True).strip()
        host = next(
            line.split("host: ", 1)[1].strip()
            for line in subprocess.check_output(
                ["rustc", "-vV"], text=True).splitlines()
            if line.startswith("host: "))
        return os.path.join(sysroot, "lib", "rustlib", host, "bin")
    except Exception:
        return None


@functools.lru_cache(maxsize=None)
def find_llvm_tool(name):
    """Resolve an llvm tool absolute path.

    Honors an env override (LLVM_PROFDATA / LLVM_COV), then PATH, then
    rustup private rustlib bin. Returns None when not found.
    """
    override = os.environ.get(name.upper().replace("-", "_"))
    if override and os.access(override, os.X_OK):
        return override
    found = shutil.which(name)
    if found:
        return found
    rustlib = _rustlib_bin()
    if rustlib:
        candidate = os.path.join(rustlib, name)
        if os.access(candidate, os.X_OK):
            return candidate
    return None


def _require_llvm_tools(context, vmm=None):
    """Return (profdata, cov) absolute paths or exit with a hint.

    When vmm is given, prefer tools that can actually read that binary's
    profraw (matching the toolchain it was built with) instead of the
    default toolchain, which may emit an incompatible raw profile version.
    """
    profdata = cov = None
    if vmm is not None:
        profdata, cov = select_coverage_tools(vmm)
    if not profdata or not cov:
        profdata = find_llvm_tool("llvm-profdata")
        cov = find_llvm_tool("llvm-cov")
    if not profdata or not cov:
        where = _rustlib_bin() or "<rustc sysroot>/lib/rustlib/<host>/bin"
        sys.exit(
            f"llvm-profdata and llvm-cov are required for {context}.\n"
            "Install them with: rustup component add llvm-tools-preview\n"
            f"They live in {where} (not on PATH by default). The fuzzer "
            "looks there automatically, or set LLVM_PROFDATA / LLVM_COV.")
    return profdata, cov


# Coverage tools chosen by select_coverage_tools() to match the VMM's raw
# profile version; consulted by collect_coverage() before the generic lookup.
_SELECTED_PROFDATA = None
_SELECTED_COV = None


def _iter_toolchain_bins():
    """Yield rustlib bin dirs for every installed rustup toolchain."""
    seen = set()
    default = _rustlib_bin()
    if default:
        seen.add(default)
        yield default
    try:
        listing = subprocess.check_output(
            ["rustup", "toolchain", "list"], text=True).splitlines()
    except Exception:
        return
    for raw in listing:
        tc = raw.split(" ", 1)[0].strip()
        if not tc:
            continue
        try:
            sysroot = subprocess.check_output(
                ["rustc", f"+{tc}", "--print", "sysroot"], text=True,
                stderr=subprocess.DEVNULL).strip()
            host = next(
                line.split("host: ", 1)[1].strip()
                for line in subprocess.check_output(
                    ["rustc", f"+{tc}", "-vV"], text=True,
                    stderr=subprocess.DEVNULL).splitlines()
                if line.startswith("host: "))
        except Exception:
            continue
        cand = os.path.join(sysroot, "lib", "rustlib", host, "bin")
        if cand not in seen:
            seen.add(cand)
            yield cand


def _profraw_probe(vmm):
    """Emit a probe profraw via a clean, fast VMM exit (--version)."""
    fd, path = tempfile.mkstemp(suffix=".profraw", prefix="vvfuzz_probe_")
    os.close(fd)
    env = os.environ.copy()
    env["LLVM_PROFILE_FILE"] = path
    try:
        subprocess.run([vmm, "--version"], env=env,
                       capture_output=True, timeout=30)
    except Exception:
        return None
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return path
    return None


def _vmm_has_coverage_instrumentation(vmm_path):
    """Best effort check that the VMM was built with coverage.

    Returns True if the binary exposes __llvm_profile symbols, False if
    nm ran and saw symbols but none matched, or None when it cannot be
    told (nm missing, unreadable, or a stripped binary with no symbols).
    """
    nm = shutil.which("nm")
    if not nm:
        return None
    try:
        proc = subprocess.Popen([nm, vmm_path], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, text=True)
    except OSError:
        return None
    found = False
    saw_symbol = False
    try:
        for line in proc.stdout:
            saw_symbol = True
            if "__llvm_profile" in line:
                found = True
                break
    finally:
        proc.stdout.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
    if found:
        return True
    return False if saw_symbol else None


def select_coverage_tools(vmm):
    """Pick llvm-profdata/llvm-cov that can actually read the VMM's profraw.

    The raw profile format version is tied to the toolchain that built the
    VMM, so tools from a different toolchain (stable vs nightly) silently fail
    to merge and yield zero edges. Probe with a real profraw and choose a
    matching pair. Returns (profdata, cov) or (None, None).
    """
    global _SELECTED_PROFDATA, _SELECTED_COV

    candidates = []
    env_pd = os.environ.get("LLVM_PROFDATA")
    env_cov = os.environ.get("LLVM_COV")
    if (env_pd and env_cov and os.access(env_pd, os.X_OK)
            and os.access(env_cov, os.X_OK)):
        candidates.append((env_pd, env_cov))
    path_pd = shutil.which("llvm-profdata")
    path_cov = shutil.which("llvm-cov")
    if path_pd and path_cov:
        candidates.append((path_pd, path_cov))
    for bindir in _iter_toolchain_bins():
        pd = os.path.join(bindir, "llvm-profdata")
        cov = os.path.join(bindir, "llvm-cov")
        if os.access(pd, os.X_OK) and os.access(cov, os.X_OK):
            candidates.append((pd, cov))

    if not candidates:
        return None, None

    probe = _profraw_probe(vmm)
    if probe is None:
        # Cannot validate; fall back to the first available pair.
        _SELECTED_PROFDATA, _SELECTED_COV = candidates[0]
        return candidates[0]

    try:
        for pd, cov in candidates:
            fd, out = tempfile.mkstemp(suffix=".profdata")
            os.close(fd)
            result = subprocess.run(
                [pd, "merge", "-sparse", probe, "-o", out],
                capture_output=True)
            os.path.exists(out) and os.unlink(out)
            if result.returncode == 0:
                _SELECTED_PROFDATA, _SELECTED_COV = pd, cov
                return pd, cov
    finally:
        os.unlink(probe)
    return None, None


_PROFDATA_FUNC_RE = re.compile(r"^  (.+):\s*$")


def _parse_profdata_counts(text, scope=None):
    """Turn llvm-profdata show --counts output into a covered set.

    Reads the merged profile alone, so it never loads the coverage map
    out of the VMM binary. Each function contributes an entry marker when
    its function count is nonzero and one marker per nonzero block
    counter, which gives a cheap edge like signal for the fuzzing loop.
    When scope is set, only functions whose name contains it are counted,
    so the signal reflects one crate (for example virtio_devices) rather
    than the whole binary, which the common boot path dominates.
    """
    edges = set()
    func = None
    fhash = ""
    emit = not scope
    for line in text.splitlines():
        m = _PROFDATA_FUNC_RE.match(line)
        if m:
            func = m.group(1)
            fhash = ""
            emit = (not scope) or (scope in func)
            continue
        if not emit:
            continue
        s = line.strip()
        if s.startswith("Hash:"):
            fhash = s.split(None, 1)[1].strip()
        elif s.startswith("Function count:"):
            try:
                if int(s.split(":", 1)[1]) > 0:
                    edges.add(func + "\t" + fhash + "\t-1")
            except ValueError:
                pass
        elif s.startswith("Block counts:"):
            inside = s[s.find("[") + 1:s.rfind("]")]
            for i, tok in enumerate(inside.split(",")):
                tok = tok.strip()
                if tok and tok != "0":
                    edges.add(func + "\t" + fhash + "\t" + str(i))
    return edges


# Parsing the profdata show output holds the GIL, so at high --jobs the
# workers serialize through it. On a large release profile that parse is
# ~2s, which caps throughput regardless of job count. Run it in a child
# interpreter instead, one per worker, so the parses run in parallel. The
# child emits compact "func<TAB>hash<TAB>index" lines, one per covered
# function entry (-1) or nonzero block counter, and the parent only
# builds a set from that small output.
_REDUCE_COUNTS_SRC = r"""
import sys, re, signal
# Ignore Ctrl-C: on interrupt the parent tears down the pipe and this
# child exits on EOF, so it must not raise and spew a traceback.
signal.signal(signal.SIGINT, signal.SIG_IGN)
FUNC = re.compile(r"^  (.+):\s*$")
scope = sys.argv[1] if len(sys.argv) > 1 else ""
func = None
fhash = ""
emit = not scope
w = sys.stdout.write
try:
    for line in sys.stdin:
        m = FUNC.match(line)
        if m:
            func = m.group(1)
            fhash = ""
            emit = (not scope) or (scope in func)
            continue
        if not emit:
            continue
        s = line.strip()
        if s.startswith("Hash:"):
            fhash = s.split(None, 1)[1].strip()
        elif s.startswith("Function count:"):
            try:
                if int(s.split(":", 1)[1]) > 0:
                    w(func + "\t" + fhash + "\t-1\n")
            except ValueError:
                pass
        elif s.startswith("Block counts:"):
            inside = s[s.find("[") + 1:s.rfind("]")]
            for i, tok in enumerate(inside.split(",")):
                tok = tok.strip()
                if tok and tok != "0":
                    w(func + "\t" + fhash + "\t" + str(i) + "\n")
except BrokenPipeError:
    pass
"""


def _show_counts_offloaded(show_cmd, scope=None):
    """Run the profdata show and parse it in a child process off the GIL.

    Returns a covered set matching _parse_profdata_counts, or None if the
    pipeline fails so the caller can fall back to an in process parse.
    """
    try:
        show = subprocess.Popen(show_cmd, stdout=subprocess.PIPE)
        reduce = subprocess.Popen(
            [sys.executable, "-c", _REDUCE_COUNTS_SRC, scope or ""],
            stdin=show.stdout, stdout=subprocess.PIPE, text=True
        )
        show.stdout.close()
        out, _ = reduce.communicate()
        if show.wait() != 0 or reduce.returncode != 0:
            return None
    except OSError:
        return None
    # Each line is already a unique edge key. Build the set in one C
    # level call, not a per line Python loop; that loop is the hot GIL
    # bound path when many workers collect coverage at once.
    return set(out.splitlines())


def collect_coverage(vmm_binary, profdata_path, profraw_dir, scope=None):
    """Merge profraw and derive a covered set from the profile counters.

    The signal comes from llvm-profdata alone, not llvm-cov, so it does
    not reload the large coverage map out of the VMM binary every
    iteration. vmm_binary is unused but kept for call compatibility. When
    scope is set, only functions whose name contains it are counted.
    """
    profraw_files = [
        os.path.join(profraw_dir, f)
        for f in os.listdir(profraw_dir)
        if f.endswith(".profraw")
    ]
    if not profraw_files:
        return set()

    profdata_tool = _SELECTED_PROFDATA or find_llvm_tool("llvm-profdata")
    if not profdata_tool:
        return set()

    # llvm-profdata show reads a raw profile directly, so a single
    # profraw needs no merge pass. Only merge when a run produced more
    # than one (for example a VMM that forks helper processes).
    if len(profraw_files) == 1:
        show_target = profraw_files[0]
    else:
        merge_cmd = [
            profdata_tool, "merge", "-sparse",
            *profraw_files, "-o", profdata_path
        ]
        result = subprocess.run(merge_cmd, capture_output=True)
        if result.returncode != 0:
            return set()
        show_target = profdata_path

    show_cmd = [
        profdata_tool, "show", "--all-functions", "--counts", show_target
    ]
    edges = _show_counts_offloaded(show_cmd, scope)
    if edges is not None:
        return edges
    # Fallback: parse in this process if the child pipeline failed.
    result = subprocess.run(show_cmd, capture_output=True, text=True)
    if result.returncode != 0:
        return set()
    return _parse_profdata_counts(result.stdout, scope)


# --- VMM Runner ---

def find_fuzz_section_offset(elf_path):
    """Find the file offset of .fuzz_input section in the ELF."""
    result = subprocess.run(
        ["readelf", "-S", elf_path],
        capture_output=True, text=True
    )
    for line in result.stdout.splitlines():
        if ".fuzz_input" in line:
            parts = line.split()
            # Section header: [Nr] Name Type Addr Off Size ...
            # The offset is typically the 5th or 6th field
            for i, p in enumerate(parts):
                if p == ".fuzz_input":
                    # Offset is 2 fields after the address
                    # Format: [22] .fuzz_input PROGBITS addr offset size ...
                    offset_str = parts[i + 3]  # skip Type, Addr → Offset
                    return int(offset_str, 16)
    return None


def patch_blob(elf_path, blob, section_offset):
    """Write blob bytes directly into the ELF at section offset."""
    with open(elf_path, "r+b") as f:
        f.seek(section_offset)
        f.write(blob)


def build_initramfs(fuzz_binary, output_path):
    """Build a minimal initramfs containing just the fuzz binary as /init."""
    initramfs.build(fuzz_binary, output_path, strip="strip", compresslevel=1)


def _fetch_kernel():
    """Use shared guest kernel acquisition without loading another runner."""
    try:
        return vmm.fetch_kernel()
    except RuntimeError as error:
        sys.exit(str(error))


def _sweep_stale_workdirs(max_age_s=7200):
    """Remove leaked vvfuzz_* scratch dirs from dead or killed runs.

    A run cleans its own dirs on exit, but a hard kill leaves them, and
    on a tmpfs /tmp that scratch sits in RAM forever. Only sweep dirs
    older than max_age_s so a concurrent run is never touched. Returns
    the number of directories removed.
    """
    tmp = tempfile.gettempdir()
    cutoff = time.time() - max_age_s
    removed = 0
    for path in glob.glob(os.path.join(tmp, "vvfuzz_*")):
        try:
            if not os.path.isdir(path):
                continue
            if os.path.getmtime(path) >= cutoff:
                continue
        except OSError:
            continue
        shutil.rmtree(path, ignore_errors=True)
        removed += 1
    return removed


def _fuzz_vmm_cmd(vmm_path, kernel, initramfs_path, disk, pmem_path,
                  profraw_dir, cpus, memory):
    """Build the Cloud Hypervisor command used for a fuzz iteration."""
    global _fuzz_vsock_cid

    with _fuzz_vsock_cid_lock:
        cid = _fuzz_vsock_cid
        _fuzz_vsock_cid += 1
    vsock_path = os.path.join(profraw_dir, "fuzz.vsock")
    iommu_disk = os.path.join(profraw_dir, "iommu.raw")
    command = vmm.CloudHypervisor(vmm_path).build_launch_cmd(
        vmm.LaunchConfig(
            cpus=cpus, memory=memory, kernel=kernel, initramfs=initramfs_path,
            cmdline="console=hvc0 initcall_blacklist=virtio_blk_init"),
        memory_hotplug_size="256M", memory_hotplug_method="virtio-mem",
        serial="off", console="null", seccomp=False)
    command += [
        "--disk", f"path={disk},num_queues={cpus}",
        "--disk", f"path={iommu_disk},iommu=virtio",
        "--net", "tap=,num_queues=2",
        "--vsock", f"cid={cid},socket={vsock_path}",
        "--balloon", "size=0",
        "--watchdog",
        "--rng", "src=/dev/urandom",
        "--pmem", f"file={pmem_path},size=128M,discard_writes=on",
    ]
    return command


def _require_vmm(vmm_path):
    """Exit with a clear message when the VMM binary is missing.

    A cross build puts the binary under target/<triple>/debug/, not
    target/debug/, which is a common path mistake.
    """
    if not os.path.isfile(vmm_path):
        sys.exit(f"error: VMM binary not found: {vmm_path}\n"
                 "       Check the --vmm path. A cross build puts it under "
                 "target/<triple>/debug/, not target/debug/.")
    if not os.access(vmm_path, os.X_OK):
        sys.exit(f"error: VMM binary is not executable: {vmm_path}")


_BACKEND_CACHE = {}
_BACKEND_CACHE_LOCK = threading.Lock()


def _detect_backend(vmm_path):
    """Return the VMM backend for a binary, cached and thread safe.

    Only CH is special cased with a fuzz tuned command; QEMU and OpenVMM
    are built through the shared backends.
    """
    with _BACKEND_CACHE_LOCK:
        backend = _BACKEND_CACHE.get(vmm_path)
        if backend is None:
            backend = vmm.detect_vmm(vmm_path)
            _BACKEND_CACHE[vmm_path] = backend
        return backend


def run_vmm(vmm_path, initramfs_path, profraw_dir, timeout=3,
            kernel_path=None, disk_path=None, cpus=2, memory="128M",
            fuzz_device=None, stop=None):
    """Boot the VMM with the fuzz initramfs.

    Returns (exit_code, crashed, output, timed_out). A timeout under
    parallel load is not a genuine fault, so callers can reconfirm it.
    When fuzz_device is set, the non-CH backends attach only that device
    so the guest boots faster.
    """
    if kernel_path:
        kernel = kernel_path
    else:
        kernel = _fetch_kernel()

    # Create a small disk image
    if disk_path:
        disk = disk_path
    else:
        disk = os.path.join(profraw_dir, "disk.raw")
    if not os.path.exists(disk):
        images.create_raw(disk, DISK_SIZE)

    pmem_path = os.path.join(profraw_dir, "pmem.raw")
    if not os.path.exists(pmem_path):
        images.create_raw(pmem_path, PMEM_SIZE)

    # A small disk placed behind the IOMMU so CH instantiates a
    # virtio-iommu device the fuzzer can drive. It is found after the
    # main disk, so blk fuzzing keeps using the untranslated one.
    iommu_disk = os.path.join(profraw_dir, "iommu.raw")
    if not os.path.exists(iommu_disk):
        images.create_raw(iommu_disk, IOMMU_DISK_SIZE)

    env = os.environ.copy()
    env["LLVM_PROFILE_FILE"] = os.path.join(profraw_dir, "%p.profraw")

    backend = _detect_backend(vmm_path)
    if backend.name == "ch":
        cmd = _fuzz_vmm_cmd(vmm_path, kernel, initramfs_path, disk, pmem_path,
                            profraw_dir, cpus, memory)
    else:
        # QEMU and OpenVMM reuse the shared backends, which stand up
        # the same virtio devices. QEMU adds isa-debug-exit and -no-reboot
        # so the guest reboot ends the VM. Drop the guest virtio-pci
        # transport initcall so the kernel binds no virtio driver at all:
        # the harness owns every device through sysfs, and no kernel driver
        # probe (iommu or balloon) can race the harness or stall the boot.
        cmdline = ("console=" + backend.console_device
                   + " initcall_blacklist=virtio_pci_driver_init")
        opts = {"cpus": cpus, "memory": memory, "pmem_path": pmem_path,
                "fuzz_device": fuzz_device, "exit_on_guest_end": True}
        cmd = backend.build_cmd(kernel, initramfs_path, disk, cmdline, opts)

    try:
        result = process.capture(
            cmd, timeout=timeout, env=env, terminal=backend.name == "openvmm", stop=stop)
        # Merge both streams: VMM logs, sanitizer reports and panics land
        # on stderr, but the guest serial console (the FUZZ: marker and
        # any guest side panic) lands on stdout under QEMU -nographic.
        output = (result.stderr.decode(errors="replace")
                  + result.stdout.decode(errors="replace"))
        # A non zero exit on its own is not a fault. The fuzz guest
        # reboots on a VMM without isa-debug-exit, and the VMM correctly
        # rejects malformed rings with NEEDS_RESET or a handled ERROR
        # log. Only a fatal signal, a sanitizer report, or a panic is a
        # genuine fault. _fault_class also filters the LeakSanitizer
        # ptrace teardown abort, which is a same uid ptrace EPERM at exit
        # rather than a real finding. Run with --apply-sysconfig to grant
        # CAP_SYS_PTRACE and remove that artifact at the source.
        crashed = _fault_class(result.returncode, output) is not None
        return result.returncode, crashed, output, False
    except subprocess.TimeoutExpired as e:
        # Keep whatever the VMM printed before the kill so triage and
        # replay can see how far the guest got (a FUZZ: marker means the
        # guest ran and the VMM hung after; its absence means an earlier
        # hang).
        partial = b""
        if e.stderr:
            partial += e.stderr
        if e.stdout:
            partial += e.stdout
        return -1, True, partial.decode(errors="replace"), True


# --- Main Loop ---

def cmd_decode(args):
    """Decode and print the contents of a fuzz blob."""
    for path in args.blobs:
        container = open(path, "rb").read()
        print(f"{path}:")
        try:
            fb = FuzzBlob.parse(container)
        except ValueError as e:
            print(f"  invalid blob: {e}")
            print()
            continue
        print(f"  segments={len(fb.segments)}")
        for si, seg in enumerate(fb.segments):
            blob = seg.vq.serialize()
            qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, blob, 0)
            print(f"  segment[{si}] device=0x{seg.device_id:04x} "
                  f"queue={seg.queue_index}")
            print(f"    queue_size={qs} num_descs={nd} "
                  f"avail_idx={ai} avail_count={ac}")
            off = HEADER_SIZE
            for i in range(nd):
                if off + DESC_SIZE > len(blob):
                    print(f"    desc[{i}]: <truncated>")
                    break
                dl, df, dn = struct.unpack_from(DESC_FMT, blob, off)
                print(f"    desc[{i}]: len={dl} flags=0x{df:04x} next={dn}")
                off += DESC_SIZE
            avail_off = HEADER_SIZE + nd * DESC_SIZE
            for i in range(ac):
                if avail_off + 2 > len(blob):
                    break
                v, = struct.unpack_from("<H", blob, avail_off)
                print(f"    avail[{i}]: {v}")
                avail_off += 2
            payload_off = HEADER_SIZE + nd * DESC_SIZE + ac * 2
            payload_len = len(blob) - payload_off
            nonzero = sum(1 for b in blob[payload_off:] if b != 0)
            print(f"    payload: {payload_len} bytes ({nonzero} non-zero)")
            for note in _annotate_blob(blob):
                print(f"    \u26a0 {note}")
        print()


# Mapping from short device name (used as test directory and CLI option)
# to (test name prefix, VIRTIO_PCI_DEVICE_* macro, device id). The prefix
# must match the convention enforced by the run script's PREFIX_DIR table.
# The macro is emitted verbatim into generated C; the id matches a fuzz
# blob segment back to a device.
_DEVICE_MAP = {
    "blk":      ("B",   "VIRTIO_PCI_DEVICE_BLK",      0x1042),
    "net":      ("N",   "VIRTIO_PCI_DEVICE_NET",      0x1041),
    "console":  ("C",   "VIRTIO_PCI_DEVICE_CONSOLE",  0x1043),
    "rng":      ("RNG", "VIRTIO_PCI_DEVICE_RNG",      0x1044),
    "balloon":  ("L",   "VIRTIO_PCI_DEVICE_BALLOON",  0x1045),
    "vsock":    ("V",   "VIRTIO_PCI_DEVICE_VSOCK",    0x1053),
    "iommu":    ("I",   "VIRTIO_PCI_DEVICE_IOMMU",    0x1057),
    "mem":      ("R",   "VIRTIO_PCI_DEVICE_MEM",      0x1058),
    "pmem":     ("E",   "VIRTIO_PCI_DEVICE_PMEM",     0x105b),
    "watchdog": ("D",   "VIRTIO_PCI_DEVICE_WATCHDOG", 0x1063),
    "rtc":      ("RTC", "VIRTIO_PCI_DEVICE_RTC",      0x1051),
    "fs":       ("F",   "VIRTIO_PCI_DEVICE_FS",       0x105a),
}

# Fuzz-generated tests continue the per-device numbering. They live in a
# fuzz/ subdirectory but share the ID space with handwritten tests so the
# sequence stays gap-free and meaningful at a glance.


def _next_fuzz_id(device, prefix):
    """Find the next free ID for a fuzz replay test for tests/<device>.

    Scans every <prefix><nnnn>_*.c under tests/<device>/ (recursively,
    so handwritten tests at the top level and existing fuzz replays in
    fuzz/ both count) and returns the highest used number plus one.
    """
    dev_dir = os.path.join(_SCRIPT_DIR, "tests", device)
    used = set()
    pat = re.compile(r"^" + prefix.lower() + r"(\d+)_.*\.c$", re.IGNORECASE)
    if os.path.isdir(dev_dir):
        for root, _dirs, files in os.walk(dev_dir):
            for name in files:
                m = pat.match(name)
                if m:
                    used.add(int(m.group(1)))
    n = (max(used) + 1) if used else 1
    return f"{prefix}{n:04d}"


def _format_payload_bytes(payload):
    """Format payload as a C array body, 12 bytes per line."""
    if not payload:
        return ""
    lines = []
    for i in range(0, len(payload), 12):
        chunk = payload[i:i + 12]
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    return "\n".join(lines)


def _device_from_segment(segment):
    """Return the device name for a fuzz blob segment."""
    for name, (_prefix, _macro, device_id) in _DEVICE_MAP.items():
        if device_id == segment.device_id:
            return name
    raise ValueError(f"unknown virtio device id 0x{segment.device_id:04x}")


def _blob_device_name(blob):
    """Return the device name a fuzz blob targets, from its first segment."""
    return _device_from_segment(FuzzBlob.parse(blob).segments[0])


def _device_dir(base, device):
    """Return the per-device subdirectory of a corpus or crashes root."""
    return os.path.join(base, device)


def make_device_seed(device):
    """Build a minimal seed blob targeting the given device on queue 0."""
    device_id = _DEVICE_MAP[device][2]
    vq = FuzzBlob.parse(make_seed()).segments[0].vq
    return FuzzBlob([FuzzSegment(device_id, 0, vq)]).serialize()


def _crash_path(crashes_dir, blob):
    """Return the per-device path a crash blob is saved under."""
    dev_dir = _device_dir(crashes_dir, _blob_device_name(blob))
    os.makedirs(dev_dir, exist_ok=True)
    blob_hash = hashlib.sha256(blob).hexdigest()[:16]
    return os.path.join(dev_dir, f"crash_{blob_hash}.bin")


def _corpus_path(corpus_dir, blob, iteration):
    """Return the per-device path a new corpus blob is saved under."""
    dev_dir = _device_dir(corpus_dir, _blob_device_name(blob))
    os.makedirs(dev_dir, exist_ok=True)
    blob_hash = hashlib.sha256(blob).hexdigest()[:16]
    return os.path.join(dev_dir, f"gen_{iteration:06d}_{blob_hash}.bin")


def cmd_gen_test(args):
    """Generate a C test from a fuzz blob, mirroring fuzz.c semantics."""
    container = open(args.blob, "rb").read()
    try:
        fb = FuzzBlob.parse(container)
    except ValueError as e:
        sys.exit(f"invalid blob: {e}")

    if args.device:
        device = args.device
    else:
        try:
            device = _device_from_segment(fb.segments[0])
        except ValueError as e:
            sys.exit(str(e))
    entry = _DEVICE_MAP.get(device)
    if entry is None:
        sys.exit(f"unknown device '{device}'. Known: "
                 + ", ".join(sorted(_DEVICE_MAP)))
    prefix, device_macro, _device_id = entry

    test_id = args.id or _next_fuzz_id(device, prefix)
    if not test_id.upper().startswith(prefix):
        sys.exit(f"test id '{test_id}' must start with prefix '{prefix}' "
                 f"for device '{device}'")
    test_id = test_id.upper()

    blob = fb.segments[0].vq.serialize()

    qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, blob, 0)
    nd = min(nd, 128)
    ac = min(ac, 256)

    descs = []
    off = HEADER_SIZE
    for i in range(nd):
        if off + DESC_SIZE > len(blob):
            nd = i
            break
        descs.append(struct.unpack_from(DESC_FMT, blob, off))
        off += DESC_SIZE

    avail_off = HEADER_SIZE + nd * DESC_SIZE
    avail = []
    for i in range(ac):
        if avail_off + 2 > len(blob):
            ac = i
            break
        avail.append(struct.unpack_from("<H", blob, avail_off)[0])
        avail_off += 2

    payload_off = HEADER_SIZE + nd * DESC_SIZE + ac * 2
    payload = blob[payload_off:]

    # Mirror fuzz.c: payload is contiguous, descriptors reference it by
    # cumulative offset, length is clamped so it never escapes the
    # allocation, and the offset wraps to 0 on overflow.
    payload_pages = max(1, (len(payload) + 4095) // 4096)
    payload_bytes_total = payload_pages * 4096

    desc_emit = []
    offset = 0
    for i, (l, f, n) in enumerate(descs):
        clamped = l
        if offset + clamped > payload_bytes_total:
            clamped = payload_bytes_total - offset
        desc_emit.append((i, offset, clamped, f, n))
        offset += clamped
        if offset >= payload_bytes_total:
            offset = 0

    # File path
    test_dir = os.path.join(_SCRIPT_DIR, "tests", device, "fuzz")
    os.makedirs(test_dir, exist_ok=True)
    func_name = "test_" + test_id.lower() + "_replay"
    out_path = os.path.join(test_dir, f"{test_id.lower()}_replay.c")
    if os.path.exists(out_path) and not args.force:
        sys.exit(f"refusing to overwrite {out_path} (use --force)")

    payload_block = _format_payload_bytes(bytes(payload[:payload_bytes_total]))
    desc_lines = []
    for i, off, l, f, n in desc_emit:
        desc_lines.append(
            f"    vring_raw_set_desc(vr, {i}, payload_phys + {off}, "
            f"{l}, 0x{f:04x}, {n});"
        )
    avail_lines = [
        f"    vring_raw_set_avail(vr, {i}, {v});"
        for i, v in enumerate(avail)
    ]

    description = f"fuzz replay {os.path.basename(args.blob)}"

    content = f"""/* SPDX-License-Identifier: Apache-2.0 */
/*
 * {test_id}: {description}
 *
 * Generated by run-fuzz gen-test from {os.path.basename(args.blob)}.
 * Mirrors the bin/fuzz.c replay path: a contiguous payload region is
 * allocated and each descriptor points into it by cumulative offset.
 */
#include "villain/virtio_test.h"

static const uint8_t fuzz_payload[{payload_bytes_total}] = {{
{payload_block}
}};

static test_result_t {func_name}(struct virtio_dev *dev, struct vring *vr)
{{
    uint32_t pages = ({payload_bytes_total} + 4095) / 4096;
    uint8_t *payload = rig_alloc_pages(pages);
    memcpy(payload, fuzz_payload, sizeof(fuzz_payload));
    uint64_t payload_phys = rig_virt_to_phys(payload);

{chr(10).join(desc_lines)}

{chr(10).join(avail_lines)}

    vring_raw_set_avail_idx(vr, {ai});

    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}}

REGISTER_TEST({test_id}, {device_macro}, {func_name},
              "{description}",
              VIRTIO_SPEC_V1_2, "");
"""
    with open(out_path, "w") as f:
        f.write(content)
    print(f"wrote {out_path}")


# Valid descriptor flags: NEXT=0x01, WRITE=0x02, INDIRECT=0x04
_VALID_FLAGS = 0x0007

# Cap per blob anomaly notes so a mutated count cannot flood the output.
_MAX_BLOB_NOTES = 32


def _annotate_blob(blob):
    """Return list of anomaly annotations for a blob."""
    notes = []
    if len(blob) < HEADER_SIZE:
        notes.append("TRUNCATED: blob shorter than header")
        return notes

    qs, nd, ai, ac = struct.unpack_from(HEADER_FMT, blob, 0)

    if nd > qs:
        notes.append(f"num_descs={nd} > queue_size={qs}")
    if ai > qs:
        notes.append(f"avail_idx={ai} > queue_size={qs} (OVERFLOW)")

    off = HEADER_SIZE
    for i in range(nd):
        if off + DESC_SIZE > len(blob):
            break
        if len(notes) >= _MAX_BLOB_NOTES:
            notes.append(f"... descriptor annotations truncated "
                         f"(num_descs={nd})")
            return notes
        l, f, n = struct.unpack_from(DESC_FMT, blob, off)
        undefined = f & ~_VALID_FLAGS
        if undefined:
            notes.append(f"desc[{i}]: undefined flag bits 0x{undefined:04x}")
        if (f & 0x01) and n == i:
            notes.append(f"desc[{i}]: next={n} SELF-LOOP")
        elif (f & 0x01) and n >= nd:
            notes.append(f"desc[{i}]: next={n} OOB (num_descs={nd})")
        if (f & 0x02) and (f & 0x04):
            notes.append(f"desc[{i}]: WRITE+INDIRECT (invalid combo)")
        if l == 0:
            notes.append(f"desc[{i}]: len=0 (zero-length descriptor)")
        off += DESC_SIZE

    # Check avail ring entries
    avail_off = HEADER_SIZE + nd * DESC_SIZE
    for i in range(ac):
        if avail_off + 2 > len(blob):
            break
        if len(notes) >= _MAX_BLOB_NOTES:
            notes.append(f"... avail annotations truncated (avail_count={ac})")
            return notes
        v, = struct.unpack_from("<H", blob, avail_off)
        if v >= nd:
            notes.append(f"avail[{i}]={v} OOB (num_descs={nd})")
        avail_off += 2

    # Detect chain cycles
    for start in range(min(nd, ac)):
        # Follow chain from avail ring head
        avail_entry_off = HEADER_SIZE + nd * DESC_SIZE + start * 2
        if avail_entry_off + 2 > len(blob):
            break
        head, = struct.unpack_from("<H", blob, avail_entry_off)
        if head >= nd:
            continue
        seen = set()
        idx = head
        cycle = False
        while idx < nd:
            if idx in seen:
                cycle = True
                break
            seen.add(idx)
            d_off = HEADER_SIZE + idx * DESC_SIZE
            if d_off + DESC_SIZE > len(blob):
                break
            _, flags, nxt = struct.unpack_from(DESC_FMT, blob, d_off)
            if not (flags & 0x01):
                break
            idx = nxt
        if cycle:
            notes.append(f"chain from avail[{start}]={head}: CYCLE at desc[{idx}]")

    return notes


def _reached_harness(output):
    """True once the guest kernel handed control to the fuzz PID1 init."""
    return ("Run /init as init process" in output) or ("FUZZ:" in output)


def _is_boot_stall(output):
    """A captured guest boot that stalled before the harness ran.

    The fuzzed blob is read only after PID1 init starts, so a boot that
    never reached the harness cannot have been caused by the input. Only
    judge this when a guest boot log was actually captured (QEMU and
    OpenVMM), and never when a real fault marker is present.
    """
    if "Kernel command line" not in output and "Booting Linux" not in output:
        return False
    if _reached_harness(output):
        return False
    return _fault_class(None, output) is None


def _annotate_container(blob):
    """Annotate every segment of a versioned crash blob.

    The stored crash blob is the outer versioned container, so annotate
    each segment's virtqueue rather than misreading the container header
    as one queue.
    """
    try:
        fb = FuzzBlob.parse(blob)
    except ValueError as e:
        return [f"invalid blob: {e}"]
    notes = []
    for si, seg in enumerate(fb.segments):
        for note in _annotate_blob(seg.vq.serialize()):
            notes.append(f"segment[{si}] {note}")
    return notes


def _exit_status_str(exit_code, timed_out=False):
    """One line describing how the VMM process ended, for the crash log."""
    if timed_out:
        return "VMM: timed out (hang)"
    if exit_code is not None and exit_code < 0:
        name = _FATAL_SIGNALS.get(-exit_code, f"signal {-exit_code}")
        return f"VMM: killed by {name}"
    return f"VMM: exit code {exit_code}"


def _print_crash_detail(blob, vmm_output, crash_path, exit_code=None,
                        timed_out=False):
    """Print decoded crash with annotations and VMM error."""
    notes = _annotate_container(blob)
    if timed_out:
        error_class = "timeout (VMM hang)"
    else:
        error_class = _classify_vmm_output(vmm_output, exit_code)
    print(f"    class: {error_class}")
    if notes:
        for note in notes:
            print(f"    ⚠ {note}")
    # Show relevant VMM output lines (skip boilerplate WARN lines and
    # LeakSanitizer ptrace teardown noise).
    interesting = [ln.strip() for ln in vmm_output.splitlines()
                   if ("ERROR" in ln or "panic" in ln
                       or "seccomp" in ln.lower())
                   and not _is_sanitizer_noise_line(ln)]
    for line in interesting[:3]:
        print(f"    vmm: {line}")


def cmd_replay(args):
    """Replay a crash blob against the VMM."""
    _require_vmm(args.vmm)
    fuzz_binary = os.path.join(_SCRIPT_DIR, "target", "fuzz")
    # Always rebuild: make is incremental and cheap, and a stale binary
    # would silently replay old guest behavior after a source change.
    print("[*] Building fuzz guest...")
    result = subprocess.run(["make", "fuzz"], cwd=_SCRIPT_DIR, capture_output=True,
                            text=True)
    if result.returncode != 0:
        sys.exit(f"Build failed: {result.stderr}")

    section_offset = find_fuzz_section_offset(fuzz_binary)
    if section_offset is None:
        sys.exit("Cannot find .fuzz_input section in fuzz binary")

    profraw_dir = tempfile.mkdtemp(prefix="vvfuzz_replay_")
    initramfs_path = os.path.join(profraw_dir, "initramfs.cpio.gz")

    for path in args.blobs:
        blob = open(path, "rb").read()
        patch_blob(fuzz_binary, blob, section_offset)
        build_initramfs(fuzz_binary, initramfs_path)

        print(f"[*] Replaying {path}...")
        # Reproduce in the same lean device set the crash was found in:
        # infer the device from the blob unless --device overrides it.
        dev = getattr(args, "device", None) or _blob_device_name(blob)
        exit_code, crashed, output, _timed_out = run_vmm(
            args.vmm, initramfs_path, profraw_dir, args.timeout,
            kernel_path=args.kernel, disk_path=args.disk,
            fuzz_device=dev
        )
        status = "CRASH" if crashed else "OK"
        print(f"    exit={exit_code} {status}")
        tier, rationale = _security_triage(output, exit_code)
        print(f"    security: {tier} -- {rationale}")
        if crashed:
            _print_crash_detail(blob, output, path, exit_code, _timed_out)
        if getattr(args, "verbose", False):
            print("    --- full VMM stderr ---")
            for line in output.splitlines():
                print(f"    vmm: {line}")
            print("    --- end VMM stderr ---")

    shutil.rmtree(profraw_dir, ignore_errors=True)


# --- Flag constants used in tests ---
_FLAG_MAP = {
    "VRING_DESC_F_NEXT": 0x01,
    "VRING_DESC_F_WRITE": 0x02,
    "VRING_DESC_F_INDIRECT": 0x04,
    "VRING_DESC_F_AVAIL": 0x80,
    "VRING_DESC_F_USED": 0x8000,
}

# Common sizeof expressions
_SIZEOF_MAP = {
    "sizeof(*hdr)": 16,
    "sizeof(struct virtio_blk_req_hdr)": 16,
    "sizeof(struct virtio_net_hdr)": 12,
    "sizeof(struct virtio_net_hdr_v1)": 12,
    "sizeof(struct virtio_vsock_hdr)": 44,
}


def _parse_flags(expr):
    """Parse a flags expression like 'VRING_DESC_F_NEXT | VRING_DESC_F_WRITE'."""
    val = 0
    for token in expr.split("|"):
        token = token.strip()
        if token in _FLAG_MAP:
            val |= _FLAG_MAP[token]
        elif token.startswith("0x"):
            val |= int(token, 16)
        elif token.isdigit():
            val |= int(token)
    return val


def _parse_len(expr):
    """Parse a length expression."""
    expr = expr.strip()
    if expr in _SIZEOF_MAP:
        return _SIZEOF_MAP[expr]
    cleaned = expr.rstrip("UuLl")
    if cleaned.startswith("0x"):
        return int(cleaned, 16)
    try:
        return int(cleaned)
    except ValueError:
        # Try evaluating simple math
        for k, v in _SIZEOF_MAP.items():
            expr = expr.replace(k, str(v))
        try:
            return int(eval(expr))  # noqa: S307
        except Exception:
            return 16  # fallback


def _extract_seeds_from_file(path):
    """Extract vring layout from a test .c file and return a blob or None."""
    with open(path) as f:
        src = f.read()

    # Match vring_raw_set_desc(vr, idx, addr, len, flags, next)
    # The call often spans two lines
    src_flat = src.replace("\n", " ").replace("  ", " ")
    desc_pat = re.compile(
        r"vring_raw_set_desc\s*\(\s*\w+\s*,\s*(\d+)\s*,\s*\w+\s*,"
        r"\s*([^,]+),\s*([^,]+),\s*(\d+)\s*\)"
    )
    avail_pat = re.compile(
        r"vring_raw_set_avail\s*\(\s*\w+\s*,\s*(\d+)\s*,\s*(\d+)\s*\)"
    )
    avail_idx_pat = re.compile(
        r"vring_raw_set_avail_idx\s*\(\s*\w+\s*,\s*(\d+)\s*\)"
    )

    descs_raw = desc_pat.findall(src_flat)
    if not descs_raw:
        return None

    # Build descriptor list indexed by position
    max_idx = max(int(d[0]) for d in descs_raw)
    descs = [(16, 0, 0)] * (max_idx + 1)  # (len, flags, next)
    for idx_s, len_s, flags_s, next_s in descs_raw:
        idx = int(idx_s)
        length = _parse_len(len_s)
        flags = _parse_flags(flags_s)
        next_idx = int(next_s)
        descs[idx] = (length, flags, next_idx)

    # Avail ring
    avail_entries = {}
    for idx_s, val_s in avail_pat.findall(src_flat):
        avail_entries[int(idx_s)] = int(val_s)
    avail_ring = [avail_entries.get(i, 0) for i in range(max(avail_entries.keys()) + 1)] \
        if avail_entries else [0]

    # Avail idx
    avail_idx_match = avail_idx_pat.findall(src_flat)
    avail_idx = int(avail_idx_match[-1]) if avail_idx_match else len(avail_ring)

    # Queue size (default 16 for blk)
    qs = 16

    # Build payload (just zeros, sized to cover descriptor lengths)
    total_payload = sum(d[0] for d in descs)
    cap = BLOB_SIZE - HEADER_SIZE - len(descs) * DESC_SIZE - len(avail_ring) * 2
    payload = b"\x00" * min(total_payload, cap)

    return make_blk_blob(make_blob(qs, descs, avail_idx, avail_ring, payload))


def cmd_seed(args):
    """Generate corpus seeds from existing test files."""
    os.makedirs(args.corpus_dir, exist_ok=True)

    test_files = sorted(glob.glob("tests/**/*.c", recursive=True))
    count = 0
    for path in test_files:
        blob = _extract_seeds_from_file(path)
        if blob is None:
            continue
        device = _blob_device_name(blob)
        dev_dir = _device_dir(args.corpus_dir, device)
        os.makedirs(dev_dir, exist_ok=True)
        # Deduplicate by hash
        blob_hash = hashlib.sha256(blob).hexdigest()[:16]
        out_path = os.path.join(
            dev_dir,
            f"test_{os.path.basename(path).replace('.c', '')}_{blob_hash}.bin")
        if not os.path.exists(out_path):
            with open(out_path, "wb") as fh:
                fh.write(blob)
            count += 1

    print(f"[*] Extracted {count} seeds from {len(test_files)} test files into {args.corpus_dir}/")

    blk_dir = _device_dir(args.corpus_dir, "blk")
    os.makedirs(blk_dir, exist_ok=True)
    typed = 0
    for name, blob in blk_request_seeds().items():
        out_path = os.path.join(blk_dir, f"blk_req_{name}.bin")
        if not os.path.exists(out_path):
            with open(out_path, "wb") as fh:
                fh.write(blob)
            typed += 1
    print(f"[*] Wrote {typed} valid blk request seeds into {blk_dir}/")

    net_dir = _device_dir(args.corpus_dir, "net")
    os.makedirs(net_dir, exist_ok=True)
    net_typed = 0
    for name, blob in net_ctrl_seeds().items():
        out_path = os.path.join(net_dir, f"net_ctrl_{name}.bin")
        if not os.path.exists(out_path):
            with open(out_path, "wb") as fh:
                fh.write(blob)
            net_typed += 1
    print(f"[*] Wrote {net_typed} net control queue seeds into {net_dir}/")

    dev_typed = 0
    for (device, name), blob in device_seeds().items():
        dev_dir = _device_dir(args.corpus_dir, device)
        os.makedirs(dev_dir, exist_ok=True)
        out_path = os.path.join(dev_dir, f"{device}_{name}.bin")
        if not os.path.exists(out_path):
            with open(out_path, "wb") as fh:
                fh.write(blob)
            dev_typed += 1
    print(f"[*] Wrote {dev_typed} per device seeds under {args.corpus_dir}/")


def cmd_triage(args):
    """Replay all crashes, group by error class, print summary."""
    _require_vmm(args.vmm)
    fuzz_binary = os.path.join(_SCRIPT_DIR, "target", "fuzz")
    if not os.path.exists(fuzz_binary):
        print("[*] Building fuzz guest...")
        result = subprocess.run(["make", "fuzz"], cwd=_SCRIPT_DIR, capture_output=True,
                                text=True)
        if result.returncode != 0:
            sys.exit(f"Build failed: {result.stderr}")

    section_offset = find_fuzz_section_offset(fuzz_binary)
    if section_offset is None:
        sys.exit("Cannot find .fuzz_input section in fuzz binary")

    profraw_dir = tempfile.mkdtemp(prefix="vvfuzz_triage_")
    initramfs_path = os.path.join(profraw_dir, "initramfs.cpio.gz")

    crash_files = sorted(
        glob.glob(os.path.join(args.crashes_dir, "**", "*.bin"),
                  recursive=True)
    )
    if not crash_files:
        print("[*] No crash files found.")
        return

    print(f"[*] Triaging {len(crash_files)} crashes against {args.vmm}...")
    print()

    # Group: error_class -> [(path, annotations)]
    groups = {}
    # Security tier -> count, and per blob tier for the listing.
    severity = {tier: 0 for tier in _SECURITY_ORDER}
    tier_of = {}

    total = len(crash_files)
    for i, path in enumerate(crash_files):
        print(f"  [{i+1}/{total}] {os.path.basename(path)}", end="\r", flush=True)
        blob = open(path, "rb").read()
        patch_blob(fuzz_binary, blob, section_offset)
        build_initramfs(fuzz_binary, initramfs_path)

        # Reproduce in the lean device set the crash was found in.
        dev = _blob_device_name(blob)
        exit_code, crashed, output, timed_out = run_vmm(
            args.vmm, initramfs_path, profraw_dir, args.timeout,
            kernel_path=args.kernel, disk_path=args.disk,
            fuzz_device=dev
        )
        # A lone timeout is often a slow boot, not a hang. Reconfirm
        # with extra headroom before ranking it as a VMM stall.
        if timed_out:
            exit_code, crashed, output, timed_out = run_vmm(
                args.vmm, initramfs_path, profraw_dir,
                max(args.timeout * 3, 12),
                kernel_path=args.kernel, disk_path=args.disk,
                fuzz_device=dev
            )
        # A boot that stalled before the harness ran is a host boot stage
        # flake, not a fault from this input.
        if crashed and _is_boot_stall(output):
            crashed = False
        error_class = (_classify_vmm_output(output, exit_code)
                       if crashed else "NO CRASH (fixed?)")
        notes = _annotate_container(blob)
        tier, _ = _security_triage(output, exit_code)
        severity[tier] += 1
        tier_of[path] = tier
        groups.setdefault(error_class, []).append((path, notes, crashed))

    print(" " * 60, end="\r")
    shutil.rmtree(profraw_dir, ignore_errors=True)

    # Print grouped summary
    print(f"{'='*60}")
    print(f"TRIAGE SUMMARY: {len(crash_files)} blobs → {len(groups)} unique classes")
    print(f"{'='*60}")
    print()

    print("SECURITY SEVERITY:")
    for tier in _SECURITY_ORDER:
        if severity[tier]:
            print(f"  {tier:<8} {severity[tier]}")
    print()

    for error_class, entries in sorted(groups.items(), key=lambda x: -len(x[1])):
        crashes_in_group = sum(1 for _, _, c in entries if c)
        status = "CRASH" if crashes_in_group else "OK"
        print(f"[{status}] {len(entries)}x: {error_class}")
        for path, notes, crashed in entries:
            name = os.path.basename(path)
            note_str = "; ".join(notes[:2]) if notes else "no anomaly detected"
            print(f"       {tier_of[path]:<8} {name}: {note_str}")
        print()


class EmptyCoverageError(Exception):
    """No corpus entry contributed any coverage edge.

    Signals that coverage collection produced nothing, so deleting any
    corpus entry would be destroying data based on a bogus measurement.
    """


def _select_minimal_corpus(entry_edges):
    """Greedy set cover over (path, edge_set) pairs.

    Returns (keep, covered) where keep is the minimal list of paths whose
    union of edges equals the full coverage, and covered is that union.
    Entries are considered most valuable first by edge count.

    Raises EmptyCoverageError when the total coverage is empty, which
    means every entry looked redundant only because measurement failed.
    The caller must not delete anything in that case.
    """
    covered = set()
    keep = []
    for path, edges in sorted(entry_edges, key=lambda x: len(x[1]),
                              reverse=True):
        new = edges - covered
        if new:
            covered |= new
            keep.append(path)
    if not covered:
        raise EmptyCoverageError(len(entry_edges))
    return keep, covered


def cmd_minimize(args):
    """Remove corpus entries that don't contribute unique coverage."""
    _require_vmm(args.vmm)
    _require_llvm_tools("minimize", args.vmm)

    corpus_files = sorted(glob.glob(
        os.path.join(args.corpus_dir, "**", "*.bin"), recursive=True))
    if not corpus_files:
        sys.exit(f"No .bin files in {args.corpus_dir}")

    print(f"[*] Minimizing {len(corpus_files)} corpus entries...")

    fuzz_binary = os.path.join(_SCRIPT_DIR, "target", "fuzz")
    if not os.path.exists(fuzz_binary):
        result = subprocess.run(["make", "fuzz"], cwd=_SCRIPT_DIR, capture_output=True,
                                text=True)
        if result.returncode != 0:
            sys.exit(f"Build failed: {result.stderr}")

    section_offset = find_fuzz_section_offset(fuzz_binary)
    if section_offset is None:
        sys.exit("Cannot find .fuzz_input section")

    kernel = args.kernel or _fetch_kernel()
    tmpdir = tempfile.mkdtemp(prefix="vvmin_")
    wb = os.path.join(tmpdir, "fuzz")
    shutil.copy2(fuzz_binary, wb)
    disk = os.path.join(tmpdir, "disk.raw")
    with open(disk, "wb") as f:
        f.seek(DISK_SIZE - 1)
        f.write(b"\x00")
    initramfs = os.path.join(tmpdir, "initramfs.cpio.gz")

    # Collect edges per corpus entry
    entry_edges = []
    for i, path in enumerate(corpus_files):
        with open(path, "rb") as fh:
            blob = fh.read()
        patch_blob(wb, blob, section_offset)
        build_initramfs(wb, initramfs)
        for fname in os.listdir(tmpdir):
            if fname.endswith(".profraw"):
                os.unlink(os.path.join(tmpdir, fname))
        run_vmm(args.vmm, initramfs, tmpdir, args.timeout,
                kernel_path=kernel, disk_path=disk)
        profdata = os.path.join(tmpdir, "merged.profdata")
        edges = collect_coverage(args.vmm, profdata, tmpdir)
        entry_edges.append((path, edges))
        if (i + 1) % 10 == 0:
            print(f"  [{i+1}/{len(corpus_files)}] evaluated", end="\r")

    # Greedy set-cover: keep entries that add unique edges
    try:
        keep, covered = _select_minimal_corpus(entry_edges)
    except EmptyCoverageError:
        shutil.rmtree(tmpdir, ignore_errors=True)
        sys.exit(
            "\n[!] Aborting: zero coverage edges collected across all "
            f"{len(corpus_files)} entries.\n"
            "    No corpus entry was deleted.\n"
            "    The VMM binary is almost certainly not built with "
            "coverage instrumentation.\n"
            "    Rebuild it with RUSTFLAGS=\"-C instrument-coverage\" "
            "and retry."
        )

    removed = len(corpus_files) - len(keep)
    keep_set = set(keep)
    if args.dry_run:
        print(f"\n[*] Would remove {removed} entries, keeping {len(keep)}")
        for path, _ in entry_edges:
            if path not in keep_set:
                print(f"  remove: {os.path.basename(path)}")
    else:
        for path, _ in entry_edges:
            if path not in keep_set:
                os.unlink(path)
        print(f"\n[*] Removed {removed} entries, kept {len(keep)} "
              f"(covering {len(covered)} edges)")

    shutil.rmtree(tmpdir, ignore_errors=True)


def cmd_cov_report(args):
    """Generate an HTML coverage report from the corpus."""
    _require_vmm(args.vmm)
    profdata_tool, cov_tool = _require_llvm_tools("cov-report", args.vmm)

    corpus_files = sorted(glob.glob(
        os.path.join(args.corpus_dir, "**", "*.bin"), recursive=True))
    profraw_dir = os.path.join(_SCRIPT_DIR, "target", "profraw")
    has_profraw = (not args.no_profraw and os.path.isdir(profraw_dir)
                   and glob.glob(os.path.join(profraw_dir, "*.profraw")))
    if not corpus_files and not has_profraw:
        sys.exit(f"No .bin files in {args.corpus_dir} and no profraw in target/profraw/")

    fuzz_binary = os.path.join(_SCRIPT_DIR, "target", "fuzz")
    if not os.path.exists(fuzz_binary):
        result = subprocess.run(["make", "fuzz"], cwd=_SCRIPT_DIR, capture_output=True,
                                text=True)
        if result.returncode != 0:
            sys.exit(f"Build failed: {result.stderr}")

    section_offset = find_fuzz_section_offset(fuzz_binary)
    if section_offset is None:
        sys.exit("Cannot find .fuzz_input section")

    kernel = args.kernel or _fetch_kernel()
    tmpdir = tempfile.mkdtemp(prefix="vvcov_")
    profraw_files = []

    if corpus_files:
        wb = os.path.join(tmpdir, "fuzz")
        shutil.copy2(fuzz_binary, wb)
        disk = os.path.join(tmpdir, "disk.raw")
        with open(disk, "wb") as f:
            f.seek(DISK_SIZE - 1)
            f.write(b"\x00")
        initramfs = os.path.join(tmpdir, "initramfs.cpio.gz")

        print(f"[*] Replaying {len(corpus_files)} corpus entries for coverage...")
        for i, path in enumerate(corpus_files):
            with open(path, "rb") as fh:
                blob = fh.read()
            patch_blob(wb, blob, section_offset)
            build_initramfs(wb, initramfs)
            run_vmm(args.vmm, initramfs, tmpdir, args.timeout,
                    kernel_path=kernel, disk_path=disk)
            # Collect profraw files
            for fname in os.listdir(tmpdir):
                if fname.endswith(".profraw") and not fname.startswith("corpus_"):
                    src = os.path.join(tmpdir, fname)
                    dst = os.path.join(tmpdir, f"corpus_{i:04d}_{fname}")
                    os.rename(src, dst)
                    profraw_files.append(dst)
            if (i + 1) % 10 == 0:
                print(f"  [{i+1}/{len(corpus_files)}] replayed", end="\r")

    # Merge in profraw files from test runs (target/profraw/)
    if not args.no_profraw:
        profraw_dir = os.path.join(_SCRIPT_DIR, "target", "profraw")
        if os.path.isdir(profraw_dir):
            extras = glob.glob(os.path.join(profraw_dir, "*.profraw"))
            if extras:
                print(f"\n[*] Including {len(extras)} profraw files from test runs")
                profraw_files.extend(extras)

    if not profraw_files:
        sys.exit("\n[!] No profraw files collected")

    # Merge all profraw into one profdata
    merged = os.path.join(tmpdir, "all.profdata")
    subprocess.run(
        [profdata_tool, "merge", "--sparse", "-o", merged] + profraw_files,
        capture_output=True)

    # Generate HTML report
    os.makedirs(args.output, exist_ok=True)
    ignore_regex = r"(\.cargo/|\.rustup/|/rustc/)"
    cov_cmd = [cov_tool, "show", args.vmm, f"--instr-profile={merged}",
               "--format=html", f"--output-dir={args.output}",
               "--show-line-counts-or-regions",
               f"--ignore-filename-regex={ignore_regex}"]
    report_cmd = [cov_tool, "report", args.vmm, f"--instr-profile={merged}",
                  f"--ignore-filename-regex={ignore_regex}"]

    result = subprocess.run(cov_cmd, capture_output=True, text=True)
    if result.returncode != 0:
        print(f"[!] llvm-cov failed: {result.stderr[:200]}")
    else:
        print(f"\n[*] Coverage report written to {args.output}/")
        # Also print summary
        summary = subprocess.run(report_cmd, capture_output=True, text=True)
        if summary.returncode == 0:
            # Print last 10 lines (the totals)
            lines = summary.stdout.strip().split("\n")
            for line in lines[-10:]:
                print(f"  {line}")

    shutil.rmtree(tmpdir, ignore_errors=True)


def cmd_fuzz(args):
    """Main fuzzing loop."""
    if getattr(args, "list_devices", False):
        print("supported devices for --device:")
        for name in sorted(_DEVICE_MAP):
            print(f"  {name:<9} (id 0x{_DEVICE_MAP[name][2]:04x})")
        return
    if not args.vmm:
        sys.exit("error: --vmm is required (or use --list-devices)")
    _require_vmm(args.vmm)
    # Resolve the backend on the main thread so an unknown VMM name fails
    # with a clear message rather than in a worker thread mid run.
    backend = _detect_backend(args.vmm)
    os.makedirs(args.corpus_dir, exist_ok=True)
    os.makedirs(args.crashes_dir, exist_ok=True)

    # Build the fuzz binary
    print("[*] Building fuzz guest...")
    result = subprocess.run(["make", "fuzz"], cwd=_SCRIPT_DIR, capture_output=True,
                            text=True)
    if result.returncode != 0:
        sys.exit(f"Build failed: {result.stderr}")

    fuzz_binary = os.path.join(_SCRIPT_DIR, "target", "fuzz")
    section_offset = find_fuzz_section_offset(fuzz_binary)
    if section_offset is None:
        sys.exit("Cannot find .fuzz_input section in fuzz binary")

    print(f"[*] .fuzz_input section at offset 0x{section_offset:x}")

    # Select coverage tools that can actually read this VMM's profraw; fall
    # back to dumb fuzzing if none match (avoids silent edges=0 runs).
    if not args.no_coverage:
        if _vmm_has_coverage_instrumentation(args.vmm) is False:
            print("[!] VMM has no __llvm_profile symbols: it was not built "
                  "with coverage instrumentation, so coverage feedback will "
                  "find no edges and the corpus will not grow.\n"
                  "    Rebuild with RUSTFLAGS=\"-C instrument-coverage\" or "
                  "pass --no-coverage for a dumb run.")
        profdata_tool, cov_tool = select_coverage_tools(args.vmm)
        if not profdata_tool or not cov_tool:
            print("[!] no llvm-profdata/llvm-cov able to read this VMM's "
                  "coverage data; disabling coverage feedback.\n"
                  "    Install tools matching the toolchain that built the "
                  "VMM, e.g. for a nightly build:\n"
                  "    rustup component add llvm-tools-preview "
                  "--toolchain nightly")
            args.no_coverage = True
        else:
            print(f"[*] Coverage tools: {profdata_tool}")

    # Load or seed corpus
    corpus = []
    skipped = 0
    filtered = 0
    for path in glob.glob(os.path.join(args.corpus_dir, "**", "*.bin"),
                          recursive=True):
        with open(path, "rb") as fh:
            entry = fh.read()
        try:
            FuzzBlob.parse(entry)
        except ValueError:
            skipped += 1
            continue
        if args.device and _blob_device_name(entry) != args.device:
            filtered += 1
            continue
        corpus.append(entry)
    if skipped:
        print(f"[*] Skipped {skipped} corpus entries not in the "
              "current blob format")
    if filtered:
        print(f"[*] Skipped {filtered} corpus entries not targeting "
              f"{args.device}")
    if not corpus:
        seed = make_device_seed(args.device) if args.device else make_seed()
        corpus.append(seed)
        seed_dir = _device_dir(args.corpus_dir, _blob_device_name(seed))
        os.makedirs(seed_dir, exist_ok=True)
        with open(os.path.join(seed_dir, "seed_000.bin"), "wb") as fh:
            fh.write(seed)
        print("[*] Seeded corpus with 1 entry")
    else:
        print(f"[*] Loaded {len(corpus)} corpus entries")

    # In replay mode run each corpus entry exactly once, unmutated, in a
    # deterministic order. Snapshot the list so the (coverage-mode) append
    # of new inputs cannot shift the indexing mid sweep.
    replay_items = None
    if getattr(args, "replay_corpus", False):
        replay_items = list(corpus)
        args.iterations = len(replay_items)
        print(f"[*] Replay mode: running {args.iterations} corpus entries "
              "once, no mutation")

    # Wire up corpus for splice mutation
    global _corpus_ref
    _corpus_ref = corpus
    global _STRUCT_PRESERVE
    _STRUCT_PRESERVE = getattr(args, "structure_preserving", False)

    # Fetch kernel once
    kernel = args.kernel or _fetch_kernel()

    jobs = args.jobs
    baseline_edges = set()
    stats = {"iterations": 0, "crashes": 0, "new_edges": 0,
             "corpus_size": len(corpus)}
    phase_times = {"mutate": 0.0, "patch": 0.0, "initramfs": 0.0,
                   "boot": 0.0, "coverage": 0.0}
    lock = threading.Lock()

    # Reclaim scratch leaked by dead runs before allocating our own, so
    # a tmpfs /tmp does not slowly fill RAM across many runs.
    stale = _sweep_stale_workdirs()
    if stale:
        print(f"[*] Removed {stale} stale worker dirs from previous runs")

    # Set up per-worker state
    worker_dirs = []
    for w in range(jobs):
        wdir = tempfile.mkdtemp(prefix=f"vvfuzz_w{w}_")
        wb = os.path.join(wdir, "fuzz")
        shutil.copy2(fuzz_binary, wb)
        initramfs = os.path.join(wdir, "initramfs.cpio.gz")
        disk = os.path.join(wdir, "disk.raw")
        with open(disk, "wb") as f:
            f.seek(DISK_SIZE - 1)
            f.write(b"\x00")
        worker_dirs.append({
            "dir": wdir,
            "binary": wb,
            "initramfs": initramfs,
            "disk": disk,
        })

    # Probe one real boot before the loop. A misconfigured VMM (wrong
    # machine, a device backend not compiled in, and so on) exits before
    # the guest runs, which the loop would otherwise miscount as harmless
    # graceful exits. The guest prints a FUZZ: marker on every code path
    # once it runs, so its absence means the VMM never booted the guest.
    # CH's fuzz command runs without a console, so it emits no marker;
    # only probe the backends that boot with a console.
    if backend.name != "ch":
        w0 = worker_dirs[0]
        patch_blob(w0["binary"], corpus[0], section_offset)
        build_initramfs(w0["binary"], w0["initramfs"])
        probe_timeout = max(args.timeout * 3, 12)
        _ec, _crashed, probe_out, _to = run_vmm(
            args.vmm, w0["initramfs"], w0["dir"], probe_timeout,
            kernel_path=kernel, disk_path=w0["disk"],
            cpus=args.cpus, memory=args.memory, fuzz_device=args.device)
        if "FUZZ:" not in probe_out:
            msg = "\n".join("    vmm: " + ln
                            for ln in probe_out.splitlines()[-10:])
            sys.exit(
                "error: the VMM exited without booting the guest; check "
                "the command and device backends.\n" + msg)

    print(f"[*] Starting fuzzing: {args.iterations} iterations, "
          f"jobs={jobs}, timeout={args.timeout}s, "
          f"cpus={args.cpus}, memory={args.memory}")
    print(f"[*] VMM={args.vmm}")
    print(f"[*] Corpus: {args.corpus_dir}/, Crashes: {args.crashes_dir}/")
    if args.device:
        print(f"[*] Device focus: {args.device}")
    print()

    start_time = time.time()
    stop = threading.Event()

    def _worker(iteration, worker_id):
        """Run one fuzz iteration. Returns (crashed, blob, vmm_output, edges)."""
        if stop.is_set():
            return None
        w = worker_dirs[worker_id % jobs]
        tm = {}

        if replay_items is not None:
            parent = replay_items[iteration % len(replay_items)]
            blob = parent
            tm["mutate"] = 0.0
        else:
            with lock:
                parent = random.choice(corpus)
                # Structure-preserving mutation only pays off on a parent
                # whose ring the device accepts; most corpus entries have
                # adversarial rings, so resample toward a plausible one.
                if _STRUCT_PRESERVE and not _blob_ring_plausible(parent):
                    for _ in range(8):
                        cand = random.choice(corpus)
                        if _blob_ring_plausible(cand):
                            parent = cand
                            break
            t = time.perf_counter()
            blob = mutate(parent)
            tm["mutate"] = time.perf_counter() - t

        # Patch into this worker's binary
        t = time.perf_counter()
        patch_blob(w["binary"], blob, section_offset)
        tm["patch"] = time.perf_counter() - t

        # Rebuild initramfs
        t = time.perf_counter()
        build_initramfs(w["binary"], w["initramfs"])
        tm["initramfs"] = time.perf_counter() - t

        # Clear old profraw
        for fname in os.listdir(w["dir"]):
            if fname.endswith(".profraw"):
                os.unlink(os.path.join(w["dir"], fname))

        # Run VMM
        t = time.perf_counter()
        exit_code, crashed, vmm_output, timed_out = run_vmm(
            args.vmm, w["initramfs"], w["dir"], args.timeout,
            kernel_path=kernel, disk_path=w["disk"],
            cpus=args.cpus, memory=args.memory, fuzz_device=args.device, stop=stop
        )

        # A timeout under parallel load is usually a scheduling stall,
        # not a hang. Reconfirm with extra headroom before believing it.
        if timed_out and not args.no_confirm_timeouts:
            confirm_timeout = max(args.timeout * 3, 12)
            exit_code, crashed, vmm_output, timed_out = run_vmm(
                args.vmm, w["initramfs"], w["dir"], confirm_timeout,
                kernel_path=kernel, disk_path=w["disk"],
                cpus=args.cpus, memory=args.memory, fuzz_device=args.device, stop=stop
            )
        tm["boot"] = time.perf_counter() - t

        # A boot that stalled before the harness ran is a host boot stage
        # flake, not a fault from this input; do not record it as a crash.
        if crashed and _is_boot_stall(vmm_output):
            crashed = False

        # Collect coverage
        t = time.perf_counter()
        edges = set()
        if not args.no_coverage:
            profdata_path = os.path.join(w["dir"], "merged.profdata")
            edges = collect_coverage(args.vmm, profdata_path, w["dir"],
                                     args.cov_scope)
        tm["coverage"] = time.perf_counter() - t

        return iteration, crashed, blob, vmm_output, edges, tm, \
            exit_code, timed_out

    def _record_result(result):
        """Fold one worker result into stats, corpus and crashes."""
        nonlocal baseline_edges
        it, crashed, blob, vmm_output, edges, tm, exit_code, timed_out = result
        with lock:
            stats["iterations"] += 1
            for k, v in tm.items():
                phase_times[k] += v

            if crashed:
                stats["crashes"] += 1
                crash_path = _crash_path(args.crashes_dir, blob)
                if not os.path.exists(crash_path):
                    with open(crash_path, "wb") as fh:
                        fh.write(blob)
                    # Save the VMM output next to the blob so the crash
                    # evidence survives even when the boot is flaky and a
                    # later replay does not reproduce it. The first line
                    # records how the VMM ended, since a fatal signal
                    # leaves no marker in the output itself.
                    with open(crash_path + ".log", "w") as fh:
                        fh.write(_exit_status_str(exit_code, timed_out)
                                 + "\n" + vmm_output)
                    print(f"\n[!] CRASH #{stats['crashes']} "
                          f"saved: {crash_path}")
                    _print_crash_detail(blob, vmm_output, crash_path,
                                        exit_code, timed_out)

            if not args.no_coverage and edges:
                new_edges = edges - baseline_edges
                if new_edges:
                    stats["new_edges"] += len(new_edges)
                    baseline_edges |= new_edges
                    corpus.append(blob)
                    stats["corpus_size"] = len(corpus)
                    corpus_path = _corpus_path(args.corpus_dir, blob, it)
                    with open(corpus_path, "wb") as fh:
                        fh.write(blob)

            done = stats["iterations"]
            if done % 10 == 0:
                elapsed = time.time() - start_time
                rate = done / elapsed if elapsed > 0 else 0
                print(f"[{done}/{args.iterations}] {rate:.1f} exec/s | "
                      f"corpus={stats['corpus_size']} | "
                      f"crashes={stats['crashes']} | "
                      f"edges={len(baseline_edges)}", end="\r")

    try:
        if jobs == 1:
            # Sequential path (simpler, no threading overhead)
            for i in range(args.iterations):
                if stop.is_set():
                    break
                result = _worker(i, 0)
                if result is None:
                    break
                _record_result(result)
        else:
            # Parallel path: each worker owns a dedicated slot
            import queue
            slot_queue = queue.Queue()
            for s in range(jobs):
                slot_queue.put(s)

            def _parallel_worker(iteration):
                if stop.is_set():
                    return None
                slot = slot_queue.get()
                finished = False
                try:
                    result = _worker(iteration, slot)
                    finished = True
                    return result
                finally:
                    if not finished:
                        stop.set()
                    slot_queue.put(slot)

            pool = ThreadPoolExecutor(max_workers=jobs)
            try:
                work = execution.CompletionQueue(
                    pool, _parallel_worker, range(args.iterations), limit=jobs * 2, stop=stop)
                for _, future in work:
                    result = future.result()
                    if result is not None:
                        _record_result(result)
            finally:
                stop.set()
                pool.shutdown(wait=False, cancel_futures=True)
                process.kill_all_processes()
                pool.shutdown(wait=True)

    except KeyboardInterrupt:
        stop.set()
        print("\n[*] Interrupted")
    finally:
        # A second Ctrl-C must not spew a traceback over the summary.
        try:
            elapsed = time.time() - start_time
            rate = stats["iterations"] / elapsed if elapsed > 0 else 0
            print(f"\n\n[*] Done: {stats['iterations']} iterations in "
                  f"{elapsed:.1f}s ({rate:.1f} exec/s)")
            print(f"    Corpus: {stats['corpus_size']} entries")
            print(f"    Crashes: {stats['crashes']}")
            print(f"    New edges: {stats['new_edges']}")
            done = stats["iterations"]
            if done:
                # Sum of averages shows where an iteration spends its
                # wall time; at high -j the boot line dominates when the
                # box is oversubscribed.
                print("    Avg per iteration (wall, not divided by jobs):")
                for k in ("mutate", "patch", "initramfs", "boot",
                          "coverage"):
                    print(f"      {k:9s} {phase_times[k]/done*1000:8.1f} ms")
        except KeyboardInterrupt:
            pass
        for w in worker_dirs:
            shutil.rmtree(w["dir"], ignore_errors=True)


def main(argv=None):
    print_banner(sys.stderr)
    parser = argparse.ArgumentParser(
        description="virtio-villain coverage fuzzer",
        formatter_class=ShortFirstHelpFormatter,
        add_help=False,
        epilog=(
            "examples\n"
            "  run-fuzz fuzz --vmm ./cloud-hypervisor -n 50000 -j 4\n"
            "        run the coverage fuzzing loop\n"
            "  run-fuzz triage --vmm ./cloud-hypervisor\n"
            "        replay crashes and group them by error class\n"
            "  run-fuzz gen-test target/crashes/blob --id B9000\n"
            "        turn a crash blob into a C test\n"
            "  run-fuzz cov-report --vmm ./cloud-hypervisor\n"
            "        build an HTML coverage report from the corpus\n"
        ),
    )
    sub = parser.add_subparsers(dest="command", title="commands",
                                metavar="<command>")

    # Give every subcommand the same short first help layout as the top
    # level parser so the option rendering does not depend on the host
    # Python version.
    _sub_add_parser = sub.add_parser

    def _add_parser(name, **kwargs):
        kwargs.setdefault("formatter_class", ShortFirstHelpFormatter)
        return _sub_add_parser(name, **kwargs)

    sub.add_parser = _add_parser

    # Shared VMM sanitizer flag as a "host" group. Kept in one place so
    # the registry and revert logic live in the run module.
    def _add_sysconfig(p):
        g = p.add_argument_group("host")
        g.add_argument(
            "--apply-sysconfig", action="store_true",
            help="Apply sanitizer host settings via sudo, "
                 "reverted on exit")

    # Append -h/--help last so the useful options lead each screen.
    def _add_help(p):
        g = p.add_argument_group("other")
        g.add_argument("-h", "--help", action="help",
                       default=argparse.SUPPRESS,
                       help="Show this help message and exit")

    _add_help(parser)

    # --- fuzz (default) ---
    p_fuzz = sub.add_parser("fuzz", help="Run the fuzzing loop",
                            add_help=False)
    g = p_fuzz.add_argument_group("target")
    g.add_argument("--vmm", metavar="PATH",
                   help="Path to the VMM binary (required)")
    g.add_argument("--kernel", default=None, metavar="PATH",
                   help="Guest kernel, auto-detected if omitted")
    g.add_argument("--disk", default=None, metavar="PATH",
                   help="Raw disk image, created in tmpdir if omitted")
    g = p_fuzz.add_argument_group("fuzzing")
    g.add_argument("-n", "--iterations", type=int, default=10000,
                   metavar="N",
                   help="Fuzzing iterations (default: 10000)")
    g.add_argument("--corpus-dir", default=os.path.join("target", "corpus"),
                   metavar="DIR",
                   help="Directory for interesting inputs "
                        "(default: target/corpus)")
    g.add_argument("--crashes-dir",
                   default=os.path.join("target", "crashes"),
                   metavar="DIR",
                   help="Directory for crash inputs "
                        "(default: target/crashes)")
    g.add_argument("--no-coverage", action="store_true",
                   help="Skip coverage feedback (dumb fuzzing)")
    g.add_argument("--cov-scope", default=None, metavar="SUBSTR",
                   dest="cov_scope",
                   help="Count coverage only in functions whose name "
                        "contains SUBSTR (e.g. virtio_devices), so the "
                        "signal reflects device code, not the boot path")
    g.add_argument("--device", default=None,
                   choices=sorted(_DEVICE_MAP), metavar="DEV",
                   help="Focus fuzzing on one virtio device "
                        "(default: all devices in the corpus)")
    g.add_argument("--list-devices", action="store_true",
                   dest="list_devices",
                   help="List the devices accepted by --device and exit")
    g = p_fuzz.add_argument_group("execution")
    g.add_argument("-j", "--jobs", type=int, default=1, metavar="N",
                   help="Parallel VMs (default: 1)")
    g.add_argument("--cpus", type=int, default=2, metavar="N",
                   help="vCPUs per VM (default: 2)")
    g.add_argument("--memory", default="128M",
                   type=normalize_memory, metavar="SIZE",
                   help="RAM per VM (default: 128M)")
    g.add_argument("--timeout", type=int, default=3, metavar="SEC",
                   help="VMM boot timeout in seconds (default: 3)")
    g.add_argument("--no-confirm-timeouts", action="store_true",
                   help="save timeouts as crashes without reconfirming "
                        "them with a longer timeout")
    g.add_argument("--replay-corpus", action="store_true",
                   dest="replay_corpus",
                   help="run every corpus entry once unmutated instead of "
                        "mutating (sweep an existing corpus, e.g. under "
                        "ASan)")
    g.add_argument("--structure-preserving", action="store_true",
                   dest="structure_preserving",
                   help="mutate only the payload and keep the vring valid "
                        "so the device accepts the request and deeper "
                        "handler code runs")
    _add_sysconfig(p_fuzz)
    _add_help(p_fuzz)

    # --- decode ---
    p_decode = sub.add_parser("decode", help="Decode and print crash blobs",
                              add_help=False)
    p_decode.add_argument("blobs", nargs="+", metavar="BLOB",
                          help="Blob files to decode")
    _add_help(p_decode)

    # --- gen-test ---
    p_gen = sub.add_parser("gen-test",
                           help="Generate a C test from a fuzz blob",
                           add_help=False)
    p_gen.add_argument("blob", metavar="BLOB",
                       help="Fuzz blob to convert")
    p_gen.add_argument("--device", default=None,
                       choices=sorted(_DEVICE_MAP), metavar="DEV",
                       help="Target virtio device, from first blob segment "
                            "if omitted")
    p_gen.add_argument("--id", default=None, metavar="ID",
                       help="Test ID like B9000, auto-picked if omitted")
    p_gen.add_argument("--force", action="store_true",
                       help="Overwrite existing test file")
    _add_help(p_gen)

    # --- replay ---
    p_replay = sub.add_parser("replay", help="Replay crash blobs against VMM",
                              add_help=False)
    p_replay.add_argument("--vmm", required=True, metavar="PATH",
                          help="Path to the VMM binary (required)")
    p_replay.add_argument("--kernel", default=None, metavar="PATH",
                          help="Guest kernel, auto-detected if omitted")
    p_replay.add_argument("--disk", default=None, metavar="PATH",
                          help="Raw disk image, created in tmpdir if omitted")
    p_replay.add_argument("--timeout", type=int, default=5, metavar="SEC",
                          help="VMM boot timeout in seconds (default: 5)")
    p_replay.add_argument("--device", default=None,
                          choices=sorted(_DEVICE_MAP), metavar="DEV",
                          help="Attach only this virtio device, matching a "
                               "focused fuzz run (default: all devices)")
    p_replay.add_argument("-v", "--verbose", action="store_true",
                          help="Print the full captured VMM stderr log")
    p_replay.add_argument("blobs", nargs="+", metavar="BLOB",
                          help="Blob files to replay")
    _add_sysconfig(p_replay)
    _add_help(p_replay)

    # --- seed ---
    p_seed = sub.add_parser("seed", help="Generate corpus from existing tests",
                            add_help=False)
    p_seed.add_argument("--corpus-dir", default=os.path.join("target", "corpus"),
                        metavar="DIR",
                        help="Directory to write seeds into "
                             "(default: target/corpus)")
    _add_help(p_seed)

    # --- triage ---
    p_triage = sub.add_parser("triage", help="Replay and group crashes by error class",
                              add_help=False)
    p_triage.add_argument("--vmm", required=True, metavar="PATH",
                          help="Path to the VMM binary (required)")
    p_triage.add_argument("--kernel", default=None, metavar="PATH",
                          help="Guest kernel, auto-detected if omitted")
    p_triage.add_argument("--disk", default=None, metavar="PATH",
                          help="Raw disk image, created in tmpdir if omitted")
    p_triage.add_argument("--timeout", type=int, default=5, metavar="SEC",
                          help="VMM boot timeout in seconds (default: 5)")
    p_triage.add_argument("--crashes-dir",
                          default=os.path.join("target", "crashes"),
                          metavar="DIR",
                          help="Directory containing crash blobs "
                               "(default: target/crashes)")
    _add_sysconfig(p_triage)
    _add_help(p_triage)

    # --- minimize ---
    p_min = sub.add_parser("minimize", help="Remove corpus entries with redundant coverage",
                           add_help=False)
    p_min.add_argument("--vmm", required=True, metavar="PATH",
                       help="Path to the VMM binary (required)")
    p_min.add_argument("--kernel", default=None, metavar="PATH",
                       help="Guest kernel, auto-detected if omitted")
    p_min.add_argument("--timeout", type=int, default=3, metavar="SEC",
                       help="VMM boot timeout in seconds (default: 3)")
    p_min.add_argument("--corpus-dir", default=os.path.join("target", "corpus"),
                       metavar="DIR",
                       help="Directory containing corpus blobs "
                            "(default: target/corpus)")
    p_min.add_argument("--dry-run", action="store_true",
                       help="Show what would be removed without deleting")
    _add_sysconfig(p_min)
    _add_help(p_min)

    # --- cov-report ---
    p_cov = sub.add_parser("cov-report", help="Generate HTML coverage report from corpus",
                           add_help=False)
    p_cov.add_argument("--vmm", required=True, metavar="PATH",
                       help="Path to the VMM binary (required)")
    p_cov.add_argument("--kernel", default=None, metavar="PATH",
                       help="Guest kernel, auto-detected if omitted")
    p_cov.add_argument("--timeout", type=int, default=3, metavar="SEC",
                       help="VMM boot timeout in seconds (default: 3)")
    p_cov.add_argument("--corpus-dir", default=os.path.join("target", "corpus"),
                       metavar="DIR",
                       help="Directory containing corpus blobs "
                            "(default: target/corpus)")
    p_cov.add_argument("-o", "--output",
                       default=os.path.join("target", "cov-report"),
                       metavar="DIR",
                       help="Output directory for the HTML report "
                            "(default: target/cov-report)")
    p_cov.add_argument("--no-profraw", action="store_true",
                       help="Skip merging target/profraw/ from test runs")
    _add_sysconfig(p_cov)
    _add_help(p_cov)

    args = parser.parse_args(argv)

    if getattr(args, "vmm", None) and not getattr(args, "list_devices", False):
        try:
            revision.check(os.path.join(_SCRIPT_DIR, "target"))
        except RuntimeError as error:
            sys.exit(f"error: {error}")

    if getattr(args, "apply_sysconfig", False):
        host.enable_sysconfigs(getattr(args, "vmm", None))

    if args.command == "decode":
        cmd_decode(args)
    elif args.command == "gen-test":
        cmd_gen_test(args)
    elif args.command == "replay":
        cmd_replay(args)
    elif args.command == "seed":
        cmd_seed(args)
    elif args.command == "triage":
        cmd_triage(args)
    elif args.command == "minimize":
        cmd_minimize(args)
    elif args.command == "cov-report":
        cmd_cov_report(args)
    elif args.command == "fuzz":
        cmd_fuzz(args)
    else:
        parser.print_help()
        sys.exit(1)
