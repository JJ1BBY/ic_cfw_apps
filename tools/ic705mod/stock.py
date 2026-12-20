# SPDX-License-Identifier: GPL-2.0-only
"""The user's stock firmware, unpacked once (GPL-2.0-only, tools/ic705mod/LICENSE).

IC-705: the plain DAT the user prepared (tools/ic705plain). IC-7300: the update file as Icom gives it
(not obfuscated; the public emulator's tools/ic7300dat reads it). Every build needs the same things from
it: the program decompressed, and for the IC-705 the part_a image for the emulator. They are kept in
work/cache/stock/<SHA-256 of the file>/ and used again while the file is the same. They are Icom's
firmware: they stay in work/ (not in Git, never copied elsewhere). Each file is checked against the
SHA-256 written beside it, and made again when it does not match.

    s = stock.Stock(plain_dat_bytes)
    s.main_plain, s.program, s.part("part_a")
"""

from __future__ import annotations

import hashlib
import os
from pathlib import Path

from tools import emulator
from tools.ic705plain import format as F

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "work" / "cache" / "stock"


class Stock:
    def __init__(self, dat: bytes, cache: Path | None = CACHE):
        self.raw = dat
        self.sha256 = hashlib.sha256(dat).hexdigest()
        self.dat = F.parse(dat)
        self.dir = cache / self.sha256 if cache is not None else None
        self._mem: dict[str, bytes] = {}

    def _get(self, name: str, make) -> bytes:
        if name in self._mem:
            return self._mem[name]
        data = self._read(name)
        if data is None:
            data = make()
            self._write(name, data)
        self._mem[name] = data
        return data

    def _read(self, name: str) -> bytes | None:
        if self.dir is None:
            return None
        try:
            data = (self.dir / name).read_bytes()
            want = (self.dir / f"{name}.sha256").read_text().strip()
        except OSError:
            return None
        return data if hashlib.sha256(data).hexdigest() == want else None

    def _write(self, name: str, data: bytes) -> None:
        if self.dir is None:
            return
        try:
            self.dir.mkdir(parents=True, exist_ok=True)
            for n, b in ((name, data), (f"{name}.sha256", hashlib.sha256(data).hexdigest().encode())):
                tmp = self.dir / f"{n}.{os.getpid()}.tmp"     # other processes may write the same file
                tmp.write_bytes(b)
                os.replace(tmp, self.dir / n)
        except OSError:
            pass                                    # a cache only: the build goes on without it

    @property
    def main_plain(self) -> bytes:
        return self.dat.main                        # a plain DAT: main is in the clear

    @property
    def program(self) -> bytes:
        return self._get("program.bin", lambda: F.program_extract(self.main_plain))

    def part(self, name: str) -> bytes:
        return self._get(f"{name}.img", lambda: F.part_image(self.dat, name))

    def flash(self) -> bytes:
        """The 16 MiB flash image after the stock update (F.main_flash_image)."""
        return F.main_flash_image(self.dat)


def is_ic7300(dat: bytes) -> bool:
    """An IC-7300 DAT (the emulator's tools/ic7300dat: its lengths and MD5s add up), not the IC-705's."""
    F7 = emulator.ic7300dat()
    try:
        return not F7.check(dat)
    except Exception:
        return False


def program_of(dat: bytes) -> bytes:
    """The unpacked main program of the user's DAT, of either radio."""
    if is_ic7300(dat):
        return emulator.ic7300dat().parse(dat).program()
    return Stock(dat).program
