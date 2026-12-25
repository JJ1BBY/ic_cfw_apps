# SPDX-License-Identifier: GPL-2.0-only
"""The IC-9700's plain DAT (tools/ic705plain/ic9700.py) on a made-up file: no firmware is needed, only the public
emulator's LZSS."""
import hashlib
import struct
import unittest

from tools import emulator, ic705plain
from tools.ic705plain import format as F7
from tools.ic705plain import ic9700 as F

PROGRAM, PICTURES, PART = b"program " * 400, bytes(range(256)) * 8, b"part" * 100
MAIN_LEN = F.BLOCKS_LIMIT + 0x100


def block(data: bytes) -> bytes:
    s = emulator.lzss().encode(data)
    n = (len(s) + 3) & ~3
    return struct.pack("<II", n, len(data)) + s + b"\xff" * (n - len(s))


def made_up(program=PROGRAM) -> bytes:
    chain = block(program) + block(PICTURES)
    main = (b"L" * F.PROGRAM_OFFSET + chain).ljust(F.BLOCKS_LIMIT, b"\xff") + b"E" * 0x100
    part = emulator.lzss().encode(PART)
    h = bytearray(F.HEADER_SIZE)
    struct.pack_into("<I", h, F.OFF_MAIN_LEN, len(main))
    struct.pack_into("<II", h, F.OFF_PART_LEN, len(part), len(PART))
    return (bytes(h) + main + hashlib.md5(main).digest() + bytes(16) + part + hashlib.md5(part).digest() + b"T" * F.TAIL_SIZE)


def available() -> bool:
    try:
        emulator.emulator_dir()
        return True
    except emulator.EmulatorMissing:
        return False


@unittest.skipUnless(available(), "needs the public emulator (IC_EMULATOR)")
class PlainTests(unittest.TestCase):
    def setUp(self):
        self.buf = made_up()

    def test_reads_and_writes_back(self):
        d = F.parse(self.buf)
        self.assertEqual(F.program_extract(d.main), PROGRAM)
        self.assertEqual(F.other_blocks(d.main), block(PICTURES))
        self.assertEqual(F.serialize(d), self.buf)
        self.assertEqual(F.check_plain(self.buf), [])
        img = F.main_flash_image(d)
        self.assertEqual((len(img), img[:MAIN_LEN], set(img[MAIN_LEN:])), (F.FLASH_SIZE, d.main, {0xFF}))

    def test_another_program(self):
        """A longer and a shorter program: the pictures follow it unchanged, the rest stays, the file reads."""
        old = F.parse(self.buf)
        for program in (PROGRAM + bytes(range(256)) * 20, PROGRAM[:80]):
            d = F.parse(self.buf)
            d.main = F.program_insert(d.main, program)
            out = F.serialize(d)
            self.assertEqual((len(out), F.check_plain(out)), (len(self.buf), []))
            new = F.parse(out)
            self.assertEqual(F.program_extract(new.main), program)
            self.assertEqual(F.other_blocks(new.main), F.other_blocks(old.main))
            for part in (slice(0, F.PROGRAM_OFFSET), slice(F.BLOCKS_LIMIT, None)):
                self.assertEqual(new.main[part], old.main[part])
            self.assertEqual((new.header, new.gap, new.part, new.tail), (old.header, old.gap, old.part, old.tail))

    def test_not_plain(self):
        d = F.parse(self.buf)
        d.main = bytes(b ^ 0x5A for b in d.main)
        with self.assertRaisesRegex(F.DatFormatError, "in the clear"):
            F.program_extract(d.main)
        self.assertIn("in the clear", F.check_plain(F.serialize(d))[0])
        self.assertEqual(F.finish(F.serialize(d)), F.serialize(d))
        d = F.parse(self.buf)
        d.part = bytes(b ^ 0x5A for b in d.part)
        self.assertTrue(any(p.startswith("part") for p in F.check_plain(F.serialize(d))))

    def test_finish_writes_the_md5_fields(self):
        b = bytearray(self.buf)
        at = F.HEADER_SIZE + MAIN_LEN
        b[at:at + 16] = bytes(16)
        self.assertEqual(F.finish(bytes(b)), self.buf)

    def test_refused(self):
        for change, says in ((lambda b: b.append(0), "lengths make"), (lambda b: b.__setitem__(0x20, 1), "does not know"),
                             (lambda b: b.__delitem__(slice(20, None)), "shorter")):
            b = bytearray(self.buf)
            change(b)
            with self.assertRaisesRegex(F.DatFormatError, says):
                F.parse(bytes(b))
        d = F.parse(self.buf)
        with self.assertRaisesRegex(F.DatFormatError, "is not empty"):      # something behind the pictures
            F.program_insert(d.main[:F.BLOCKS_LIMIT - 1] + b"\0" + d.main[F.BLOCKS_LIMIT:], PROGRAM)

    def test_which_radio(self):
        self.assertIs(ic705plain.tool_of(self.buf), F)
        with self.assertRaises(F7.DatFormatError):
            F7.parse(self.buf)
        with self.assertRaisesRegex(ValueError, "not laid out as"):
            ic705plain.tool_of(b"\0" * 1000)
        for name in ("parse", "serialize", "check_plain", "finish", "main_flash_image", "program_extract", "DatFormatError"):
            self.assertTrue(hasattr(F, name) and hasattr(F7, name), name)     # the commands use either's


if __name__ == "__main__":
    unittest.main()
