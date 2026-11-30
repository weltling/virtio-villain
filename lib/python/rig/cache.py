# SPDX-License-Identifier: Apache-2.0
"""Probe results shared through shared memory between runner processes."""

import fcntl
import hashlib
import json
import mmap
import os
import platform
import stat

SIZE = 65536


def key(paths, context):
    """Hash file identities, the boot ID, the machine and a JSON context.

    A rebuilt file or a host reboot produces a different key.
    """
    identities = []
    for path in paths:
        path = os.path.realpath(path)
        info = os.stat(path)
        identities.append((path, info.st_dev, info.st_ino, info.st_size,
                           info.st_mtime_ns, info.st_ctime_ns))
    with open("/proc/sys/kernel/random/boot_id") as stream:
        boot_id = stream.read().strip()
    data = (boot_id, platform.machine(), identities, context)
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


def _read(fd, decode):
    if os.fstat(fd).st_size != SIZE:
        return None
    with mmap.mmap(fd, SIZE, access=mmap.ACCESS_READ) as memory:
        length = int.from_bytes(memory[:8], "little")
        if length == 0:
            return None
        return decode(memory[8:8 + length])


def shared(directory, cache_key, probe, decode, encode):
    """Return decoded probe records, reusing a result another process stored.

    cache_key is a string or a callable that returns one. probe returns
    raw bytes, decode turns them into records and encode turns records
    back into bytes. A None record set is returned without caching. A
    reader never blocks on a writer. When another process holds the
    lock the probe result is returned without being stored.
    """
    os.makedirs(directory, mode=0o700, exist_ok=True)
    info = os.stat(directory, follow_symlinks=False)
    if (not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid()
            or stat.S_IMODE(info.st_mode) != 0o700):
        raise RuntimeError(f"unsafe probe cache directory: {directory}")
    name = cache_key() if callable(cache_key) else cache_key
    fd = os.open(os.path.join(directory, name),
                 os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_SH | fcntl.LOCK_NB)
        except BlockingIOError:
            pass
        else:
            try:
                cached = _read(fd, decode)
                if cached is not None:
                    return cached
            finally:
                fcntl.flock(fd, fcntl.LOCK_UN)

        records = decode(probe())
        if records is None:
            return None
        payload = encode(records)
        if len(payload) > SIZE - 8:
            raise ValueError("capability probe exceeds shared memory size")
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return records
        if _read(fd, decode) is not None:
            return records
        os.ftruncate(fd, SIZE)
        with mmap.mmap(fd, SIZE) as memory:
            memory[:8] = bytes(8)
            memory[8:8 + len(payload)] = payload
            memory[:8] = len(payload).to_bytes(8, "little")
        return records
    finally:
        os.close(fd)
