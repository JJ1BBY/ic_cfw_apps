# SPDX-License-Identifier: GPL-2.0-only
"""`reseal`: a plain DAT still carries the MD5 fields of the regions as they were stored. `reseal`
rewrites them over the regions as they are now (the in-CFW FW UPDATE app checks them before writing).
Made-up file only: no firmware is needed."""
import hashlib
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tools import emulator
from tools.ic705plain import ic9700 as F

MAIN, PART = b"main" * 100, b"part" * 50


def available() -> bool:
    try:
        emulator.emulator_dir()
        return True
    except emulator.EmulatorMissing:
        return False


def header(main_len: int, part_len: int) -> bytes:
    h = bytearray(F.HEADER_SIZE)
    struct.pack_into("<I", h, F.OFF_MAIN_LEN, main_len)
    struct.pack_into("<I", h, F.OFF_PART_LEN, part_len)
    struct.pack_into("<I", h, F.OFF_PART_SIZE, 0)
    return bytes(h)


def plain_dat() -> bytes:
    return F.serialize(F.Dat(header(len(MAIN), len(PART)), MAIN, b"\x00" * F.GAP_SIZE, PART, b"\x00" * F.TAIL_SIZE))


class TestReseal(unittest.TestCase):
    def test_serialize_rewrites_md5_fields(self):
        d = F.parse(plain_dat())
        self.assertEqual(d.stored_md5["main"], hashlib.md5(MAIN).digest())
        self.assertEqual(d.stored_md5["part"], hashlib.md5(PART).digest())

    def test_corrupt_md5_field_is_rewritten(self):
        buf = bytearray(plain_dat())
        off = F.HEADER_SIZE + len(MAIN)  # first byte of main_md5
        buf[off] ^= 0xFF
        self.assertNotEqual(F.parse(bytes(buf)).stored_md5["main"], hashlib.md5(MAIN).digest())
        fixed = F.parse(F.serialize(F.parse(bytes(buf))))
        self.assertEqual(fixed.stored_md5["main"], hashlib.md5(MAIN).digest())
        self.assertEqual(fixed.main, MAIN)  # the regions themselves are untouched

    @unittest.skipUnless(available(), "needs the public emulator (IC_EMULATOR)")
    def test_cli_reseal(self):
        def blk(data: bytes) -> bytes:
            s = emulator.lzss().encode(data)
            n = (len(s) + 3) & ~3
            return struct.pack("<II", n, len(data)) + s + b"\xff" * (n - len(s))
        main = (b"L" * F.PROGRAM_OFFSET + blk(b"program " * 400) + blk(bytes(range(256)) * 8)).ljust(F.BLOCKS_LIMIT, b"\xff") + b"E" * 0x100
        part = emulator.lzss().encode(b"part" * 100)
        h = bytearray(F.HEADER_SIZE)
        struct.pack_into("<I", h, F.OFF_MAIN_LEN, len(main))
        struct.pack_into("<II", h, F.OFF_PART_LEN, len(part), 400)
        buf = bytes(h) + main + hashlib.md5(main).digest() + bytes(16) + part + hashlib.md5(part).digest() + b"T" * F.TAIL_SIZE
        with tempfile.TemporaryDirectory() as td:
            src, out = Path(td) / "in.dat", Path(td) / "out.dat"
            buf = bytearray(buf)
            buf[F.HEADER_SIZE + len(main)] ^= 0xFF  # stale main MD5, as in a plain DAT made from an original file
            src.write_bytes(bytes(buf))
            r = subprocess.run([sys.executable, "-m", "tools.ic705mod", "reseal", str(src), str(out)],
                              capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(F.parse(out.read_bytes()).stored_md5["main"], hashlib.md5(main).digest())
            self.assertTrue(out.read_bytes().startswith(bytes(buf[:F.HEADER_SIZE + len(main)])))


if __name__ == "__main__":
    unittest.main()
