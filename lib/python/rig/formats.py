# SPDX-License-Identifier: Apache-2.0
"""Structural checks for boot inputs without executing or modifying them.

Each validator takes an open binary stream and its size and raises ValueError,
EOFError, struct.error or zlib.error when the input does not match the format.
"""

import gzip
import stat
import struct
import zlib

PE_DOS_HEADER_SIZE = 64
PE_DOS_LFANEW_OFFSET = 60
PE_SIGNATURE = b"PE\0\0"
PE_COFF_HEADER = struct.Struct("<HHIIIHH")
PE_MACHINE_AMD64 = 0x8664
PE_CHARACTERISTIC_EXECUTABLE_IMAGE = 0x0002
PE32_PLUS_MAGIC = 0x020B
PE32_PLUS_MIN_HEADER_SIZE = 112
PE_SECTION_HEADER = struct.Struct("<8sIIIIIIHHI")

ELF64_LE_IDENT = b"\x7fELF\x02\x01"
ELF64_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF64_PROGRAM_HEADER = struct.Struct("<IIQQQQQQ")
ELF_MACHINE_I386 = 3
ELF_MACHINE_X86_64 = 62
ELF_ET_EXEC = 2
ELF_ET_DYN = 3
ELF_PT_LOAD = 1

UEFI_FV_SIGNATURE = b"_FVH"
UEFI_FV_SIGNATURE_OFFSET = 40
UEFI_FV_HEADER = struct.Struct("<16s16sQIIHHHBB")
UEFI_FV_REVISION = 2
LINUX_BOOT_FLAG_OFFSET = 0x1FE
LINUX_BOOT_FLAG = b"\x55\xaa"
LINUX_SETUP_SIGNATURE_OFFSET = 0x202
LINUX_SETUP_SIGNATURE = b"HdrS"
NEWC_HEADER_SIZE = 110
VALIDATION_CHUNK_SIZE = 64 * 1024

VALIDATION_ERRORS = (OSError, ValueError, EOFError, struct.error, zlib.error)


def read_at(stream, offset, size, description):
    stream.seek(offset)
    data = stream.read(size)
    if len(data) != size:
        raise ValueError(f"Truncated {description}: expected {size} bytes, got {len(data)}")
    return data


def validate_pe(stream, size):
    dos = read_at(stream, 0, PE_DOS_HEADER_SIZE, "PE DOS header")
    if dos[:2] != b"MZ":
        raise ValueError(f"Expected MZ DOS signature, got {dos[:2]!r}")
    pe_offset = struct.unpack_from("<I", dos, PE_DOS_LFANEW_OFFSET)[0]
    if pe_offset < PE_DOS_HEADER_SIZE:
        raise ValueError(f"Invalid PE header offset {pe_offset}")
    signature = read_at(stream, pe_offset, len(PE_SIGNATURE), "PE signature")
    if signature != PE_SIGNATURE:
        raise ValueError(f"Expected PE/COFF signature {PE_SIGNATURE!r}, got {signature!r}")
    coff = read_at(stream, pe_offset + len(PE_SIGNATURE), PE_COFF_HEADER.size, "COFF header")
    machine, sections, _, _, _, optional_size, characteristics = PE_COFF_HEADER.unpack(coff)
    if machine != PE_MACHINE_AMD64:
        raise ValueError(f"Expected AMD64 PE machine 0x{PE_MACHINE_AMD64:x}, got 0x{machine:x}")
    if not characteristics & PE_CHARACTERISTIC_EXECUTABLE_IMAGE:
        raise ValueError("PE/COFF image lacks IMAGE_FILE_EXECUTABLE_IMAGE")
    if optional_size < PE32_PLUS_MIN_HEADER_SIZE:
        raise ValueError(f"Truncated PE32+ optional header size {optional_size}")
    optional_offset = pe_offset + len(PE_SIGNATURE) + PE_COFF_HEADER.size
    optional = read_at(stream, optional_offset, optional_size, "PE32+ optional header")
    magic = struct.unpack_from("<H", optional)[0]
    if magic != PE32_PLUS_MAGIC:
        raise ValueError(f"Expected PE32+ magic 0x{PE32_PLUS_MAGIC:x}, got 0x{magic:x}")
    section_offset = optional_offset + optional_size
    if not sections or section_offset + sections * PE_SECTION_HEADER.size > size:
        raise ValueError("Missing or truncated PE section table")
    for index in range(sections):
        section = PE_SECTION_HEADER.unpack(read_at(
            stream, section_offset + index * PE_SECTION_HEADER.size,
            PE_SECTION_HEADER.size, "PE section header"))
        raw_size, raw_offset = section[3:5]
        if raw_size and raw_offset + raw_size > size:
            raise ValueError(f"Truncated PE section {index}: data extends beyond the file")


def validate_firmware(stream, size):
    if read_at(stream, 0, min(4, size), "firmware signature") == b"\x7fELF":
        header = ELF64_HEADER.unpack(read_at(stream, 0, ELF64_HEADER.size, "ELF64 header"))
        ident, file_type, machine, _, _, phoff, _, _, ehsize, phsize, phcount, _, _, _ = header
        # The installed ELF64 firmware uses an EM_386 entry before entering long mode.
        if (not ident.startswith(ELF64_LE_IDENT)
                or machine not in (ELF_MACHINE_I386, ELF_MACHINE_X86_64)):
            raise ValueError("Expected little endian ELF64 firmware for x86")
        if file_type not in (ELF_ET_EXEC, ELF_ET_DYN) or ehsize != ELF64_HEADER.size:
            raise ValueError("Invalid executable ELF firmware header")
        if (not phcount or phsize != ELF64_PROGRAM_HEADER.size
                or phoff + phsize * phcount > size):
            raise ValueError("Missing or truncated ELF firmware program headers")
        loadable = False
        for index in range(phcount):
            segment = ELF64_PROGRAM_HEADER.unpack(read_at(
                stream, phoff + index * phsize, phsize, "ELF program header"))
            kind, _, offset, _, _, file_size, memory_size, _ = segment
            if kind == ELF_PT_LOAD:
                if file_size > memory_size or offset + file_size > size:
                    raise ValueError(f"Invalid ELF load segment {index}")
                loadable |= file_size > 0
        if not loadable:
            raise ValueError("ELF firmware has no loadable data")
    for offset in range(0, size, VALIDATION_CHUNK_SIZE):
        block = read_at(stream, offset, min(
            VALIDATION_CHUNK_SIZE + len(UEFI_FV_SIGNATURE) - 1, size - offset), "firmware data")
        start = 0
        while (position := block.find(UEFI_FV_SIGNATURE, start)) >= 0:
            start = position + len(UEFI_FV_SIGNATURE)
            base = offset + position - UEFI_FV_SIGNATURE_OFFSET
            if base < 0 or base + UEFI_FV_HEADER.size > size:
                continue
            header = UEFI_FV_HEADER.unpack(read_at(
                stream, base, UEFI_FV_HEADER.size, "UEFI firmware volume header"))
            _, _, length, _, _, header_length, _, _, _, revision = header
            if (revision != UEFI_FV_REVISION or header_length < UEFI_FV_HEADER.size
                    or header_length % 2 or header_length > length or base + length > size):
                continue
            data = read_at(stream, base, header_length, "UEFI firmware volume checksum")
            if sum(struct.unpack(f"<{header_length // 2}H", data)) & 0xFFFF == 0:
                return
    raise ValueError("No UEFI firmware volume with a valid signature, length and header checksum")


def validate_bzimage(stream, size):
    boot_flag = read_at(stream, LINUX_BOOT_FLAG_OFFSET, len(LINUX_BOOT_FLAG), "bzImage boot flag")
    setup = read_at(stream, LINUX_SETUP_SIGNATURE_OFFSET,
                    len(LINUX_SETUP_SIGNATURE), "bzImage setup signature")
    if boot_flag != LINUX_BOOT_FLAG or setup != LINUX_SETUP_SIGNATURE:
        raise ValueError("Expected x86 bzImage boot flag and HdrS signature, not vmlinux ELF")


def validate_initramfs(stream, size):
    with gzip.GzipFile(fileobj=stream) as archive:
        header = archive.read(NEWC_HEADER_SIZE)
        if (len(header) != NEWC_HEADER_SIZE or header[:6] not in (b"070701", b"070702")
                or any(byte not in b"0123456789abcdefABCDEF" for byte in header[6:])):
            raise ValueError("Expected a gzip compressed newc initramfs header")
        # Reading to EOF makes gzip verify the trailer and CRC.
        while archive.read(VALIDATION_CHUNK_SIZE):
            pass


def check_files(checks):
    """Return one message per failed (kind, path, validator) check.

    Every check runs so that a single preflight reports all problems.
    """
    errors = []
    for kind, path, validate in checks:
        try:
            info = path.stat()
            if not stat.S_ISREG(info.st_mode) or not info.st_size:
                raise ValueError("Expected a nonempty regular file")
            with path.open("rb") as stream:
                validate(stream, info.st_size)
        except VALIDATION_ERRORS as error:
            errors.append(f"{kind} {path}: {error}")
    return errors
