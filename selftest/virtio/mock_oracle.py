#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Mock DEV_* specification oracle for Virtio userspace runner selftests."""

import os
import struct
import sys


def main():
    mode = os.environ.get("MOCK_ORACLE_MODE", "ok")
    status = 0
    qsel = 0
    qsize = 16
    qenable = 0
    qdesc = 0
    qdrv = 0
    qdev = 0
    next_avail = 0
    next_used = 0

    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        parts = line.split()
        cmd = parts[0]

        if cmd == "DEV_INIT":
            if mode == "fail_init":
                print("ERR invalid_init_args", flush=True)
                continue
            status = 0
            qsel = 0
            qenable = 0
            qdesc = 0
            qdrv = 0
            qdev = 0
            next_avail = 0
            next_used = 0
            print("OK 1", flush=True)
        elif cmd == "DEV_READ":
            if mode == "crash_read":
                return 0
            reg = parts[2]
            off = int(parts[3], 0)
            if reg == "mmio":
                val = {
                    0x00: 0x74726976,
                    0x04: 2,
                    0x08: 2,
                    0x0C: 0x1AF4,
                    0x70: status,
                }.get(off, 0)
            elif reg == "common":
                val = {
                    0x04: 1,
                    0x12: 1,
                    0x14: status,
                    0x16: qsel,
                    0x18: qsize if qsel == 0 else 0,
                    0x1C: qenable if qsel == 0 else 0,
                }.get(off, 0)
            else:
                val = 0
            print(f"OK rc=0 val=0x{val:x}", flush=True)
        elif cmd == "DEV_WRITE":
            reg = parts[2]
            off = int(parts[3], 0)
            val = int(parts[5], 0)
            notify_q = -1
            if reg == "mmio":
                if off == 0x70:
                    status = val & 0xFF
            elif reg == "common":
                if off == 0x14:
                    status = val & 0xFF
                elif off == 0x16:
                    qsel = val & 0xFFFF
                elif off == 0x18 and qsel == 0:
                    qsize = val & 0xFFFF
                elif off == 0x1C and qsel == 0:
                    qenable = val & 0xFFFF
                elif off == 0x20 and qsel == 0:
                    qdesc = (qdesc & ~0xFFFFFFFF) | (val & 0xFFFFFFFF)
                elif off == 0x24 and qsel == 0:
                    qdesc = (qdesc & 0xFFFFFFFF) | ((val & 0xFFFFFFFF) << 32)
                elif off == 0x28 and qsel == 0:
                    qdrv = (qdrv & ~0xFFFFFFFF) | (val & 0xFFFFFFFF)
                elif off == 0x2C and qsel == 0:
                    qdrv = (qdrv & 0xFFFFFFFF) | ((val & 0xFFFFFFFF) << 32)
                elif off == 0x30 and qsel == 0:
                    qdev = (qdev & ~0xFFFFFFFF) | (val & 0xFFFFFFFF)
                elif off == 0x34 and qsel == 0:
                    qdev = (qdev & 0xFFFFFFFF) | ((val & 0xFFFFFFFF) << 32)
            elif reg == "notify":
                notify_q = val & 0xFFFF
            print(f"OK rc=0 notify_q={notify_q}", flush=True)
        elif cmd == "DEV_QUEUE_INFO":
            qidx = int(parts[2], 0)
            if qidx != 0:
                print("OK live=0 enabled=0 needs_reset=0", flush=True)
            else:
                print(
                    f"OK live=1 enabled={1 if qenable else 0} needs_reset=0 "
                    f"size={qsize} packed=0 event_idx=0 "
                    f"desc=0x{qdesc:x} drv=0x{qdrv:x} dev=0x{qdev:x} "
                    f"next_avail={next_avail}",
                    flush=True,
                )
        elif cmd == "DEV_POP_SPLIT":
            head = int(parts[4], 0)
            raw_desc = bytes.fromhex(parts[5])
            readable = []
            writable = []
            idx = head
            for _ in range(qsize):
                addr, dlen, flags, nxt = struct.unpack_from("<QIHH", raw_desc, idx * 16)
                if flags & 2:
                    writable.append(f"0x{addr:x}:{dlen}")
                else:
                    readable.append(f"0x{addr:x}:{dlen}")
                if not (flags & 1):
                    break
                idx = nxt
            rstr = ",".join(readable) if readable else "-"
            wstr = ",".join(writable) if writable else "-"
            print(
                f"OK status=popped head={head} readable={rstr} writable={wstr}",
                flush=True,
            )
        elif cmd == "DEV_COMPLETE_SPLIT":
            head = int(parts[3], 0)
            ulen = int(parts[6], 0)
            slot = next_used % qsize
            next_avail += 1
            next_used += 1
            print(
                f"OK status=ok irq=0 used_id={head} used_len={ulen} "
                f"used_slot={slot} next_used={next_used} next_avail={next_avail}",
                flush=True,
            )
        elif cmd == "DEV_MSIX_COUNT":
            print("OK count=0", flush=True)
        elif cmd == "DEV_SET_MSIX":
            print("OK", flush=True)
        elif cmd == "DEV_FREE":
            print("OK", flush=True)
        else:
            print("ERR unknown_dev_command", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
