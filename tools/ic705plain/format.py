# SPDX-License-Identifier: GPL-2.0-only
"""The IC-705 firmware update file (DAT) as a container (GPL-2.0-only, tools/ic705mod/LICENSE).

Icom's IC-705 update files are obfuscated. This project does not remove or apply that obfuscation and
holds no code, key or table for it. Each user prepares, from an update file they obtained themselves and
by their own means, a *plain DAT*: the same file with its three stored regions (main, part_a, part_b)
in the clear. The tools here read a plain DAT, put a modified program into it, and write a plain DAT
again. Before it goes to a radio, the user turns it back into an update file by their own means, and
`finish` then writes the three MD5 fields over the regions as stored.

Layout (little-endian; the same in a plain DAT and in an update file):

    header      0x64 bytes
    main        header[0x38] bytes; the program, LZSS, at main+0x10000 (u32 stored length, u32 size)
    main_md5    16 bytes, MD5 of main as stored
    extra       header[0x44] + header[0x4C] bytes (none in 1.40-J)
    gap         16 bytes: MD5 of extra when there is one, else zeros
    part_a      header[0x54] bytes, LZSS (decompressed size header[0x58])
    part_a_md5  16 bytes
    part_b      header[0x5C] bytes, LZSS (decompressed size header[0x60])
    part_b_md5  16 bytes
    tail        2 bytes

In the radio's main serial flash (at 0x18000000 for the CPU) main[:0x600000] sits at 0 and the rest at
header[0x3C] (header[0x40] bytes).
"""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass, field

from tools import emulator

HEADER_SIZE = 0x64
MD5_SIZE = 16
GAP_SIZE = 16
TAIL_SIZE = 2
OFF_MAIN_LEN = 0x38
OFF_MAIN_HIGH_DEST = 0x3C
OFF_MAIN_HIGH_LEN = 0x40
OFF_EXTRA = (0x44, 0x4C)
OFF_PART = {"part_a": (0x54, 0x58), "part_b": (0x5C, 0x60)}   # (stored length, decompressed size)
PARTS = ("part_a", "part_b")
PROGRAM_OFFSET = 0x10000
PROGRAM_LIMIT = 0x262000
MAIN_FLASH_SPLIT = 0x600000
FLASH_SIZE = 0x01000000


class DatFormatError(ValueError):
    pass


def u32(buf: bytes, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def md5(data: bytes) -> bytes:
    return hashlib.md5(data).digest()


@dataclass
class Dat:
    header: bytes
    main: bytes                   # in the clear in a plain DAT; as stored in an update file
    extra: bytes
    gap: bytes
    part_a: bytes
    part_b: bytes
    tail: bytes
    stored_md5: dict[str, bytes] = field(default_factory=dict)

    def part(self, name: str) -> bytes:
        return self.part_a if name == "part_a" else self.part_b

    def part_size(self, name: str) -> int:
        return u32(self.header, OFF_PART[name][1])


def parse(buf: bytes) -> Dat:
    if len(buf) < HEADER_SIZE:
        raise DatFormatError("shorter than the header")
    h = bytes(buf[:HEADER_SIZE])
    main_len = u32(h, OFF_MAIN_LEN)
    extra_len = u32(h, OFF_EXTRA[0]) + u32(h, OFF_EXTRA[1])
    a_len, b_len = u32(h, OFF_PART["part_a"][0]), u32(h, OFF_PART["part_b"][0])
    want = HEADER_SIZE + main_len + MD5_SIZE + extra_len + GAP_SIZE + a_len + MD5_SIZE + b_len + MD5_SIZE + TAIL_SIZE
    if want != len(buf):
        raise DatFormatError(f"the header's lengths make {want} bytes, the file has {len(buf)}")
    p = HEADER_SIZE

    def take(n: int) -> bytes:
        nonlocal p
        p += n
        return bytes(buf[p - n:p])

    main = take(main_len)
    main_md5 = take(MD5_SIZE)
    extra = take(extra_len)
    gap = take(GAP_SIZE)
    part_a = take(a_len)
    a_md5 = take(MD5_SIZE)
    part_b = take(b_len)
    b_md5 = take(MD5_SIZE)
    tail = take(TAIL_SIZE)
    return Dat(h, main, extra, gap, part_a, part_b, tail, {"main": main_md5, "part_a": a_md5, "part_b": b_md5})


def serialize(dat: Dat) -> bytes:
    """The file, with the three MD5 fields (and the extra region's) over the regions as they are now."""
    if len(dat.main) != u32(dat.header, OFF_MAIN_LEN):
        raise DatFormatError("main's length differs from the header's")
    return b"".join((dat.header, dat.main, md5(dat.main), dat.extra, md5(dat.extra) if dat.extra else dat.gap,
                     dat.part_a, md5(dat.part_a), dat.part_b, md5(dat.part_b), dat.tail))


# ---- the program in main ----

def program_extract(main: bytes) -> bytes:
    """The program decompressed from a plain main (the same place as in the flash image)."""
    return emulator.program_image().program_extract(main)


_last_block: tuple[bytes, bytes] | None = None


def program_block(program: bytes) -> bytes:
    """main[0x10000:0x262000] for `program`: stored length, size, LZSS stream, 0xFF fill. The last one
    is kept: the emulator's LZSS is Python only (about 20 s for the 1.40-J program)."""
    global _last_block
    program = bytes(program)
    if _last_block is not None and _last_block[0] == program:
        return _last_block[1]
    stream = emulator.lzss().encode(program)
    block = struct.pack("<II", (len(stream) + 3) & ~3, len(program)) + stream
    room = PROGRAM_LIMIT - PROGRAM_OFFSET
    if len(block) > room:
        raise DatFormatError(f"the compressed program ({len(stream)} bytes) does not fit in {room - 8:#x} bytes")
    block += b"\xff" * (room - len(block))
    _last_block = (program, block)
    return block


def program_insert(main: bytes, program: bytes) -> bytes:
    return main[:PROGRAM_OFFSET] + program_block(program) + main[PROGRAM_LIMIT:]


# ---- what the emulator reads ----

def main_flash_image(dat: Dat) -> bytes:
    """The 16 MiB main serial flash after the update (a plain DAT), as the emulator reads it.
    Areas the update does not write are 0xFF."""
    high_dest, high_len = u32(dat.header, OFF_MAIN_HIGH_DEST), u32(dat.header, OFF_MAIN_HIGH_LEN)
    if MAIN_FLASH_SPLIT + high_len != len(dat.main):
        raise DatFormatError("main's length does not match header 0x40")
    if high_dest + high_len > FLASH_SIZE:
        raise DatFormatError("header 0x3C/0x40: the upper part of main does not fit in the flash")
    img = bytearray(b"\xff" * FLASH_SIZE)
    img[:MAIN_FLASH_SPLIT] = dat.main[:MAIN_FLASH_SPLIT]
    img[high_dest:high_dest + high_len] = dat.main[MAIN_FLASH_SPLIT:]
    return bytes(img)


def part_image(dat: Dat, name: str) -> bytes:
    """part_a or part_b of a plain DAT, decompressed (part_a is the emulator's second serial flash)."""
    stream = dat.part(name)
    data, used = emulator.lzss().decode(stream, dat.part_size(name))
    if used != len(stream) or len(data) != dat.part_size(name):
        raise DatFormatError(f"{name}: the LZSS stream does not give the header's size")
    return data


# ---- checks ----

def check_plain(buf: bytes, deep: bool = True) -> list[str]:
    """Problems of a plain DAT (empty: it reads as one). deep: decompress the program and both parts,
    which only a region in the clear allows (about a minute)."""
    try:
        dat = parse(buf)
    except DatFormatError as e:
        return [str(e)]
    problems = []
    try:
        stored, size = struct.unpack_from("<II", dat.main, PROGRAM_OFFSET)
    except struct.error:
        return ["main is too short for the program"]
    if not 0 < stored <= PROGRAM_LIMIT - PROGRAM_OFFSET - 8 or not 0 < size < 0x800000:
        problems.append("main: no program at 0x10000 (is main in the clear?)")
    elif deep:
        try:
            program_extract(dat.main)
        except Exception as e:                       # noqa: BLE001 - every failure is a problem to show
            problems.append(f"main: the program does not decompress ({e}) (is main in the clear?)")
        for name in PARTS:
            try:
                part_image(dat, name)
            except Exception as e:                   # noqa: BLE001
                problems.append(f"{name}: does not decompress ({e}) (is {name} in the clear?)")
    return problems


def check_stored(buf: bytes) -> list[str]:
    """Problems of an update file as it goes to the radio: lengths and MD5 fields (the regions as stored)."""
    try:
        dat = parse(buf)
    except DatFormatError as e:
        return [str(e)]
    problems = [f"{n}: MD5 does not match" for n, d in (("main", dat.main), ("part_a", dat.part_a),
                                                         ("part_b", dat.part_b)) if md5(d) != dat.stored_md5[n]]
    if dat.extra and md5(dat.extra) != dat.gap:
        problems.append("extra: MD5 does not match")
    return problems


def finish(buf: bytes) -> bytes:
    """An update file the user has turned back from a plain DAT: the MD5 fields written over the regions
    as stored. Lengths and everything else are kept."""
    return serialize(parse(buf))
