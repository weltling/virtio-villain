# SPDX-License-Identifier: Apache-2.0
"""Host side of the block data area shared with blk_data_helpers.h."""

from virtio.lifecycle import ready, wait_phase, write_token

DATA_SECTOR = 64
DATA_SECTORS = 16


def pattern(sector, length, seed):
    base = sector * 512
    out = bytearray()
    for offset in range(0, length, 4):
        word = (((base + offset) * 2654435761) & 0xFFFFFFFF) ^ seed
        out += word.to_bytes(4, "little")
    return bytes(out)


def fnv1a64(data):
    value = 0xCBF29CE484222325
    for byte in data:
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def seed_area(ctx, seed):
    """Write the pattern into the data area of the raw test disk."""
    data = pattern(DATA_SECTOR, DATA_SECTORS * 512, seed)
    with open(ctx.disk, "r+b") as stream:
        stream.seek(DATA_SECTOR * 512)
        stream.write(data)
        stream.flush()


def area_hash(ctx):
    with open(ctx.disk, "rb") as stream:
        stream.seek(DATA_SECTOR * 512)
        return fnv1a64(stream.read(DATA_SECTORS * 512))


def seed_then_ack(ctx, name, seed):
    """Seed the area once the guest is ready, then acknowledge."""
    ready(ctx)
    if not wait_phase(ctx, f"vv-{name}-ready"):
        return
    seed_area(ctx, seed)
    write_token(ctx, f"vv-{name}-seeded")
    ctx.log(f"seeded block data area with 0x{seed:08x}")


def report_hash(ctx, name, seed=None):
    """Optionally seed, then return the area hash after the guest marker."""
    ready(ctx)
    if seed is not None:
        if not wait_phase(ctx, f"vv-{name}-ready"):
            return
        seed_area(ctx, seed)
        write_token(ctx, f"vv-{name}-seeded")
    if not wait_phase(ctx, f"vv-{name}-written"):
        return
    value = area_hash(ctx)
    write_token(ctx, f"vv-{name}-image:{value:016x}")
    ctx.log(f"reported block data area hash {value:016x}")
