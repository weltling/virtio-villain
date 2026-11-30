# SPDX-License-Identifier: Apache-2.0
"""ELF section lookup and bounded file patching."""

import os
import subprocess


def section_offset(path, section):
    """Return the file offset of an exact section name or None if absent."""
    try:
        result = subprocess.run(
            ["readelf", "-SW", path], capture_output=True, text=True)
    except OSError as error:
        raise RuntimeError(f"Cannot inspect ELF {path}: {error}") from error
    if result.returncode:
        raise RuntimeError(f"Cannot inspect ELF {path}: {result.stderr.strip()}")
    for line in result.stdout.splitlines():
        fields = line.split()
        for index, field in enumerate(fields):
            if field == section:
                try:
                    return int(fields[index + 3], 16)
                except (IndexError, ValueError) as error:
                    raise RuntimeError(f"Invalid ELF section header: {line}") from error
    return None


def patch_bytes(path, data, offset):
    """Replace bytes at a file offset without extending or truncating it."""
    with open(path, "r+b") as output:
        if offset < 0 or offset + len(data) > os.fstat(output.fileno()).st_size:
            raise ValueError("ELF patch extends beyond the file")
        output.seek(offset)
        output.write(data)
