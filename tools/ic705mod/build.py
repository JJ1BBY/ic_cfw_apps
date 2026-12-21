# SPDX-License-Identifier: GPL-2.0-only
"""Low-level pieces of the mod builder (GPL-2.0-only, tools/ic705mod/LICENSE): ARM BL
encoding, the free RAM gap after the 1.40 program, putting a modified
program into a flash image (side B) or a plain DAT (tools/ic705plain). The module harness
(harness.py) builds on these and 

Outputs are derived from Icom's firmware: keep them in work/, never in Git.
Nothing here touches a radio.
"""

from __future__ import annotations

import os
import struct
import time

from tools.ic705plain import format as F

PROGRAM_BASE = 0x20005000
FREE_START = 0x20369AC0          # first word-aligned address after the 1.40 program
FREE_END = 0x20380000            # .data starts here (scatter-load table at 0x2000530C)
SLOT_A, SLOT_B, SLOT_LEN = 0x010000, 0x600000, 0x5F0000
MARKER_AT = 0xBF0000             # side B's marker in the flash (16 bytes)
MARKER_IN_MAIN = 0x4F00          # where the same 16 bytes sit in the user's own main (side A's loader)
GCC = "arm-none-eabi-gcc"
OBJCOPY = "arm-none-eabi-objcopy"
NM = "arm-none-eabi-nm"


class ModError(Exception):
    pass


def bl_target(word: int, at: int) -> int | None:
    """Target of an ARM `BL imm` (condition AL) at `at`, else None. An ARM `BLX imm` (to Thumb code)
    gives its target with bit 0 set, as a site's `original` names a Thumb function (the IC-7300's
    capture read waits in vgFinish, called so)."""
    if word & 0xFE000000 == 0xFA000000:
        imm = word & 0xFFFFFF
        if imm & 0x800000:
            imm -= 1 << 24
        return ((at + 8 + (imm << 2) + ((word >> 23) & 2)) | 1) & 0xFFFFFFFF
    if word & 0xFF000000 != 0xEB000000:
        return None
    imm = word & 0xFFFFFF
    if imm & 0x800000:
        imm -= 1 << 24
    return (at + 8 + (imm << 2)) & 0xFFFFFFFF


def bl_word(at: int, target: int) -> int:
    off = target - (at + 8)
    if off & 3 or not -(1 << 25) <= off < (1 << 25):
        raise ModError(f"BL from {at:#x} cannot reach {target:#x}")
    return 0xEB000000 | ((off >> 2) & 0xFFFFFF)


def compressed_program(program: bytes) -> bytes:
    """The program region block (stored length, size, LZSS stream, 0xFF fill)
    as it sits at the start of a slot."""
    return F.program_block(program)


def flash_with_mod_on_b(stock_flash: bytes, program: bytes) -> bytes:
    """Stock flash with the modified program on side B and the side-B marker:
    what the stock updater leaves after installing the mod while running
    from side A. Side A keeps the stock program; the loader block and the
    fonts are untouched. The marker is copied from the user's own flash."""
    img = bytearray(stock_flash)
    marker = side_marker(stock_flash)
    block = compressed_program(program)
    img[SLOT_B:SLOT_B + SLOT_LEN] = img[SLOT_A:SLOT_A + SLOT_LEN]   # images etc. as on side A
    img[SLOT_B:SLOT_B + len(block)] = block
    img[MARKER_AT:MARKER_AT + 16] = marker
    return bytes(img)


def side_marker(main: bytes) -> bytes:
    """The 16 bytes the loader compares to choose side B, from the user's own main (or flash image:
    the same bytes at the same place). Printable text, or the build stops."""
    m = bytes(main[MARKER_IN_MAIN:MARKER_IN_MAIN + 16])
    if len(m) != 16 or not all(0x20 <= c < 0x7F for c in m):
        raise ModError(f"no side marker at main {MARKER_IN_MAIN:#x}: is this the IC-705 1.40-J, in the clear?")
    return m


# The last 16 bytes of the program region (0xFF fill in the factory DAT; nothing reads them: the loader
# takes the program's length from its block header). A new value at every build makes the side the
# factory updater writes differ from what that side already holds, so the updater always switches to
# it: it rewrites the side marker only when some block changed, and
# a rebuilt mod is often byte for byte the old one (the modules live on the card).
STAMP_AT = F.PROGRAM_LIMIT - 16
STAMP_TAG = b"IC705MOD"


def new_stamp() -> bytes:
    """STAMP_TAG, the build time (u32 seconds since 1970) and 4 random bytes."""
    return STAMP_TAG + struct.pack("<I", int(time.time()) & 0xFFFFFFFF) + os.urandom(4)


def dat_with_mod(stock_dat: bytes, program: bytes, main_plain: bytes | None = None,
                 stamp: bytes | None = None) -> bytes:
    """The user's plain DAT with its program replaced, as a plain DAT again (the user turns it back into
    an update file by their own means, then `finish`); checks that only the program region of main
    changed. `main_plain`: the plain DAT's main if known. `stamp`: 16 bytes for the end of the program
    region (new_stamp())."""
    dat = F.parse(stock_dat)
    old = dat.main if main_plain is None else main_plain
    main = F.program_insert(old, program)
    if stamp is not None:
        if len(stamp) != 16:
            raise ModError("the stamp must be 16 bytes")
        if main[STAMP_AT:F.PROGRAM_LIMIT] != b"\xff" * 16:
            raise ModError("the compressed program reaches the stamp's place")
        main = main[:STAMP_AT] + stamp + main[F.PROGRAM_LIMIT:]
    if main[:F.PROGRAM_OFFSET] != old[:F.PROGRAM_OFFSET] or main[F.PROGRAM_LIMIT:] != old[F.PROGRAM_LIMIT:]:
        raise ModError("the mod changed main outside the program region")
    dat.main = main
    return F.serialize(dat)
