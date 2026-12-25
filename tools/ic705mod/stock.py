# SPDX-License-Identifier: GPL-2.0-only
"""The user's stock firmware, unpacked once (GPL-2.0-only, tools/ic705mod/LICENSE).

IC-705 and IC-9700: the plain DAT the user prepared (tools/ic705plain). IC-7300: the update file as Icom gives it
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
from tools.ic705plain import ic9700 as F9

from . import harness as H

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


def _is_ic705plain(dat: bytes) -> bool:
    """A file laid out as the IC-705's (tools/ic705plain/format.py): its header's lengths add up."""
    try:
        F.parse(dat)
        return True
    except F.DatFormatError:
        return False


def _is_ic7300dat(dat: bytes) -> bool:
    """An IC-7300 DAT (the emulator's tools/ic7300dat): its lengths and MD5s add up."""
    F7 = emulator.ic7300dat()
    try:
        return not F7.check(dat)
    except Exception:
        return False


def _is_ic9700plain(dat: bytes) -> bool:
    """A file laid out as the IC-9700's (tools/ic705plain/ic9700.py): its header's lengths add up."""
    try:
        F9.parse(dat)
        return True
    except F9.DatFormatError:
        return False


# The kinds of DAT (core/models.toml `dat` names one for a model): how a file of the kind is
# recognised and how its unpacked main program is taken out. The functions that write a build's
# files for a kind are harness.DAT_WRITERS. A radio's DAT tool is joined in these two tables.
DAT_KINDS = {
    "ic705plain": (_is_ic705plain, lambda dat: Stock(dat).program),
    "ic7300dat": (_is_ic7300dat, lambda dat: emulator.ic7300dat().parse(dat).program()),
    "ic9700plain": (_is_ic9700plain, lambda dat: F9.program_extract(F9.parse(dat).main)),
}


def dat_model(dat: bytes) -> H.Model:
    """The model whose DAT this is (core/models.toml `dat`). A file that is no known radio's DAT,
    or more than one's, is refused: it is never taken for some radio's by default."""
    found, known, later = [], [], []
    for m in H.models().values():
        kind = m.data.get("dat")
        if kind is None:
            later.append(m.name)                   # a radio whose DAT tool is not joined yet
            continue
        if kind not in DAT_KINDS or kind not in H.DAT_WRITERS:
            raise H.HarnessError(f"{H.MODELS_FILE.name} [{m.id}]: dat {kind!r} is not one of {sorted(DAT_KINDS)}")
        known.append(m.name)
        if DAT_KINDS[kind][0](dat):
            found.append(m)
    if len(found) != 1:
        raise H.HarnessError(
            ("this file is not the firmware DAT of a radio the harness knows" if not found else
             f"this file looks like the DAT of more than one radio ({', '.join(m.name for m in found)})")
            + f" (known: {', '.join(known)}"
            + (f"; no DAT tool yet for the {', '.join(later)}" if later else "") + ")")
    return found[0]


def program_of(dat: bytes) -> bytes:
    """The unpacked main program of the user's DAT, of whichever radio it is."""
    model = dat_model(dat)
    try:
        return DAT_KINDS[model.dat][1](dat)
    except (ValueError, IndexError) as e:           # DatFormatError is a ValueError
        raise H.HarnessError(f"the {model.name}'s program does not unpack from this file ({e})"
                             + (": is it a plain DAT? (check-plain)" if model.dat.endswith("plain") else "")) from None
