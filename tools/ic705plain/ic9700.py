# SPDX-License-Identifier: GPL-2.0-only
"""The IC-9700 firmware update file (DAT) as a container (GPL-2.0-only, tools/ic705mod/LICENSE).

Icom's IC-9700 update files are obfuscated, as the IC-705's are. This project does not remove or apply that
obfuscation and holds no code, key or table for it. Each user prepares, from an update file they obtained
themselves and by their own means, a *plain DAT*: the same file with its two stored regions (main and part) in
the clear. The tools here read a plain DAT, put a modified program into it, and write a plain DAT again.
Before it goes to a radio, the user turns it back into an update file by their own means, and `finish` then
writes the MD5 fields over the regions as stored.

Layout (little-endian; the same in a plain DAT and in an update file):

    header      0x38 bytes
    main        header[0x1C] bytes; LZSS blocks one after another from main+0x10000: the program, then the
                pictures (each: u32 stored length, a multiple of 4, u32 size, the stream, 0xFF fill); 0xFF
                from there to main+0x3F0000
    main_md5    16 bytes, MD5 of main as stored
    gap         16 bytes, zeros
    part        header[0x30] bytes, LZSS (decompressed size header[0x34])
    part_md5    16 bytes
    tail        18 bytes

header[0x20:0x30] is zero, as in the Japanese 1.50's file; a file with something else there is refused.
"""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass, field

from tools import emulator

from .format import DatFormatError, md5, u32

HEADER_SIZE = 0x38
MD5_SIZE = 16
GAP_SIZE = 16
TAIL_SIZE = 18
OFF_MAIN_LEN = 0x1C
OFF_ZERO = (0x20, 0x30)
OFF_PART_LEN = 0x30
OFF_PART_SIZE = 0x34
PROGRAM_OFFSET = 0x10000
BLOCKS_LIMIT = 0x3F0000
BLOCKS = 2                            # the program and the pictures
FLASH_SIZE = 0x01000000


@dataclass
class Dat:
    header: bytes
    main: bytes                       # in the clear in a plain DAT; as stored in an update file
    gap: bytes
    part: bytes
    tail: bytes
    stored_md5: dict[str, bytes] = field(default_factory=dict)


def parse(buf: bytes) -> Dat:
    if len(buf) < HEADER_SIZE:
        raise DatFormatError("shorter than the header")
    h = bytes(buf[:HEADER_SIZE])
    main_len, part_len = u32(h, OFF_MAIN_LEN), u32(h, OFF_PART_LEN)
    want = HEADER_SIZE + main_len + MD5_SIZE + GAP_SIZE + part_len + MD5_SIZE + TAIL_SIZE
    if want != len(buf):
        raise DatFormatError(f"the header's lengths make {want} bytes, the file has {len(buf)}")
    if any(h[OFF_ZERO[0]:OFF_ZERO[1]]):
        raise DatFormatError("the header names regions this tool does not know")
    p = HEADER_SIZE

    def take(n: int) -> bytes:
        nonlocal p
        p += n
        return bytes(buf[p - n:p])

    main = take(main_len)
    main_md5 = take(MD5_SIZE)
    gap = take(GAP_SIZE)
    part = take(part_len)
    part_md5 = take(MD5_SIZE)
    return Dat(h, main, gap, part, take(TAIL_SIZE), {"main": main_md5, "part": part_md5})


def serialize(dat: Dat) -> bytes:
    """The file, with the MD5 fields over the regions as they are now."""
    if len(dat.main) != u32(dat.header, OFF_MAIN_LEN) or len(dat.part) != u32(dat.header, OFF_PART_LEN):
        raise DatFormatError("a region's length differs from the header's")
    return b"".join((dat.header, dat.main, md5(dat.main), dat.gap, dat.part, md5(dat.part), dat.tail))


# ---- the blocks in main ----

def _blocks(main: bytes) -> list[tuple[int, int, int]]:
    """(offset of the stream, stored length, size) of each block from PROGRAM_OFFSET on."""
    out, p, end = [], PROGRAM_OFFSET, min(BLOCKS_LIMIT, len(main))
    while p + 8 <= end:
        stored, size = struct.unpack_from("<II", main, p)
        if stored == 0xFFFFFFFF:
            break
        if stored == 0 or stored & 3 or p + 8 + stored > end or not 0 < size <= 18 * stored:
            raise DatFormatError(f"main: no block at {p:#x} (is main in the clear?)")
        out.append((p + 8, stored, size))
        p += 8 + stored
    if len(out) != BLOCKS:
        raise DatFormatError(f"main holds {len(out)} blocks, not {BLOCKS} (is main in the clear?)")
    return out


def _unpack(main: bytes, block: tuple[int, int, int]) -> bytes:
    at, stored, size = block
    try:
        data, used = emulator.lzss().decode(main[at:at + stored], size)
    except (ValueError, IndexError) as e:
        raise DatFormatError(f"main: the block at {at - 8:#x} does not decompress ({e}) (is main in the clear?)") from None
    if (used + 3) & ~3 != stored or len(data) != size:
        raise DatFormatError(f"main: the block at {at - 8:#x} does not give its size (is main in the clear?)")
    return data


def program_extract(main: bytes) -> bytes:
    """The program decompressed from a plain main."""
    return _unpack(main, _blocks(main)[0])


def other_blocks(main: bytes) -> bytes:
    """The blocks after the program's, as they are stored."""
    b = _blocks(main)
    return main[b[1][0] - 8:b[-1][0] + b[-1][1]]


_last_block: tuple[bytes, bytes] | None = None


def program_block(program: bytes) -> bytes:
    """The program's block: stored length, size, LZSS stream, 0xFF fill. The last one is kept: the emulator's
    LZSS is Python only."""
    global _last_block
    program = bytes(program)
    if _last_block is None or _last_block[0] != program:
        stream = emulator.lzss().encode(program)
        stored = (len(stream) + 3) & ~3
        _last_block = (program, struct.pack("<II", stored, len(program)) + stream + b"\xff" * (stored - len(stream)))
    return _last_block[1]


def program_insert(main: bytes, program: bytes) -> bytes:
    """main with the program replaced. The blocks after it are moved as they are stored to follow it."""
    rest = other_blocks(main)
    end = PROGRAM_OFFSET + 8 + _blocks(main)[0][1] + len(rest)
    if any(b != 0xFF for b in main[end:BLOCKS_LIMIT]):
        raise DatFormatError("main after the blocks is not empty")
    packed = program_block(program) + rest
    room = BLOCKS_LIMIT - PROGRAM_OFFSET
    if len(packed) > room:
        raise DatFormatError(f"the program and the pictures ({len(packed)} bytes) do not fit in {room} bytes")
    return main[:PROGRAM_OFFSET] + packed + b"\xff" * (room - len(packed)) + main[BLOCKS_LIMIT:]


# ---- what the emulator reads ----

def main_flash_image(dat: Dat) -> bytes:
    """The 16 MiB main serial flash with main on side A (a plain DAT), as the emulator reads it. The rest is
    0xFF."""
    if len(dat.main) > FLASH_SIZE:
        raise DatFormatError("main does not fit in the flash")
    return dat.main + b"\xff" * (FLASH_SIZE - len(dat.main))


# ---- checks ----

def check_plain(buf: bytes, deep: bool = True) -> list[str]:
    """Problems of a plain DAT (empty: it reads as one). deep: decompress every block and the part, which only a
    region in the clear allows."""
    try:
        dat = parse(buf)
        blocks = _blocks(dat.main)
    except DatFormatError as e:
        return [str(e)]
    problems = []
    if deep:
        for b in blocks:
            try:
                _unpack(dat.main, b)
            except DatFormatError as e:
                problems.append(str(e))
        size = u32(dat.header, OFF_PART_SIZE)
        try:
            data, used = emulator.lzss().decode(dat.part, size)
            if used != len(dat.part) or len(data) != size:
                problems.append("part: does not give the header's size (is part in the clear?)")
        except (ValueError, IndexError) as e:
            problems.append(f"part: does not decompress ({e}) (is part in the clear?)")
    return problems


def finish(buf: bytes) -> bytes:
    """An update file the user has turned back from a plain DAT: the MD5 fields written over the regions as
    stored. Lengths and everything else are kept."""
    return serialize(parse(buf))
