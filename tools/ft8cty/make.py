"""cty.dat (Amateur Radio Country Files, AD1C; the format is on
https://www.country-files.com/cty-dat-format/) -> CTY.BIN for the FT8 module
(mods/ft8/src/cty.c): the country of a callsign, for the CQ lines.

    python -m tools.ft8cty.make data/cty/cty.dat OUT/CTY.BIN [FLAGS.BIN]

FLAGS.BIN (tools/ft8cty/flags.py, from flag-icons) adds the flags block after
the index (flag_trailer below): the FT8 module then
draws each country's flag. A module without flag code reads the file as before.

CTY.BIN (little-endian):
  header, 40 bytes: "CTY2", u16 entities, u16 record size (16), u32 records,
      u32 offset of the entities, u32 offset of the records, u32 offset of the
      index, 16 bytes of text (the file's version, e.g. "VER20261130", from
      its =VER... entry)
  entities: 24 bytes each, the country name, NUL-padded (at most 23 characters)
  records: 16 bytes each, sorted by (key, kind): key = 12 bytes, the alias
      prefix or the full callsign, NUL-padded; u8 kind (0 prefix, 1 full
      callsign: the '=' entries); u8 0; u16 entity number
  index: 44 * 45 + 1 numbers (u32): the first record whose key starts with
      the characters (c0, c1), in the records' order; c0 = '/'..'Z' (44
      values), c1 = none (a key of one character) or '/'..'Z' (45 values).
      The records of (c0, c1) end where the next entry starts; the last
      entry is the number of records. It saves the card reads of the first
      two steps of the search, which are the widest.
An alias longer than 12 characters, or with a character outside '/'..'Z', is
left out (counted in the summary). A
key that comes twice keeps its first entity (the file's rule: parse from top
to bottom, ignore a duplicate). The overrides after an alias ((#) [#] <#/#>
{aa} ~#~) are zones and positions: not needed for the name, dropped.

lookup() is the rule of cty.c in Python (the host test compares the two)."""
from __future__ import annotations

import re
import struct
import sys
from pathlib import Path

KEY, REC, NAME, HEAD = 12, 16, 24, 40
SUFFIXES = {"P", "M", "MM", "AM", "QRP", "A", "B", "R", "LH"}


def parse(text: str):
    """[(name, primary prefix, [(alias, exact)])] in the file's order."""
    out = []
    for block in text.replace("\r", "").split(";"):
        block = block.strip("\n")
        if not block.strip():
            continue
        head, _, rest = block.lstrip("\n").partition("\n")
        f = [x.strip() for x in head.split(":")]
        if len(f) < 8:
            raise ValueError(f"not an entity line: {head!r}")
        aliases = []
        for a in rest.replace("\n", "").split(","):
            a = re.sub(r"\(.*?\)|\[.*?\]|<.*?>|\{.*?\}|~.*?~", "", a).strip()
            if a:
                aliases.append((a[1:], True) if a[0] == "=" else (a, False))
        out.append((f[0], f[7].lstrip("*"), aliases))
    return out


def flag_trailer(ents, flags: bytes) -> tuple[bytes, int]:
    """The optional flags block after the index, from FLG1 (tools/ft8cty/flags.py)
    and tools/ft8cty/flags.csv: "FLG2", u8 flags, u8 width, u8 height, u8 0; 16 u32 colours (0xAARRGGBB);
    one u8 a entity (the flag's number, 0xFF = none), padded to 4; the flags' pixels (width * height / 2
    bytes each, as ic_gfx_image4 takes them). Flags with the same pixels are kept once."""
    from . import flags as F
    magic, n, w, h = struct.unpack_from("<4sHBB", flags)
    assert magic == b"FLG1"
    pal = struct.unpack_from("<16I", flags, 8)
    size = w * h // 2
    px = {}
    at = 8 + 64
    for _ in range(n):
        px[flags[at:at + 8].rstrip(b"\0").decode()] = flags[at + 8:at + 8 + size]
        at += 8 + size
    by_prefix = F.table()
    unique: list[bytes] = []
    idx = bytearray()
    for _, prefix, _ in ents:
        name = by_prefix.get(prefix, "")
        if not name or name not in px:
            idx.append(0xFF)
            continue
        if px[name] not in unique:
            unique.append(px[name])
        idx.append(unique.index(px[name]))
    assert len(unique) < 0xFF
    while len(idx) % 4:
        idx.append(0xFF)
    return b"FLG2" + struct.pack("<BBBB16I", len(unique), w, h, 0, *pal) + bytes(idx) + b"".join(unique), len(unique)


def build(text: str, flags: bytes | None = None) -> tuple[bytes, dict]:
    ents = parse(text)
    recs: dict[tuple[bytes, int], int] = {}
    long = dup = 0
    version = ""
    for n, (name, _, aliases) in enumerate(ents):
        for a, exact in aliases:
            a = a.upper()
            if exact and a.startswith("VER") and a[3:].isdigit():
                version = a
            k = a.encode("ascii", "replace")
            if len(k) > KEY or not k or any(c < 47 or c > 90 for c in k):
                long += 1
            elif (k, int(exact)) in recs:
                dup += 1
            else:
                recs[(k, int(exact))] = n
    keys = sorted(recs, key=lambda r: (r[0].ljust(KEY, b"\0"), r[1]))
    e_off = HEAD
    r_off = e_off + NAME * len(ents)
    i_off = r_off + REC * len(keys)
    b = bytearray(struct.pack("<4sHHIIII16s", b"CTY2", len(ents), REC, len(keys), e_off, r_off, i_off, version.encode()[:15]))
    for name, _, _ in ents:
        b += name.encode("ascii", "replace")[:NAME - 1].ljust(NAME, b"\0")
    index = [len(keys)] * (44 * 45 + 1)
    for n in range(len(keys) - 1, -1, -1):
        k = keys[n][0]
        index[(k[0] - 47) * 45 + (k[1] - 46 if len(k) > 1 else 0)] = n
    for i in range(len(index) - 2, -1, -1):               # an empty place: where the next one starts
        index[i] = min(index[i], index[i + 1])
    for k, kind in keys:
        b += struct.pack("<12sBBH", k, kind, 0, recs[(k, kind)])
    b += struct.pack(f"<{len(index)}I", *index)
    info = {"entities": len(ents), "records": len(keys), "too_long": long, "duplicates": dup, "version": version}
    if flags:
        t, info["flags"] = flag_trailer(ents, flags)
        b += t
    return bytes(b), info


class Table:
    def __init__(self, data: bytes):
        magic, self.n_ent, rec, self.n, self.e_off, self.r_off, self.i_off, ver = struct.unpack_from("<4sHHIIII16s", data)
        assert magic == b"CTY2" and rec == REC
        self.data, self.version = data, ver.rstrip(b"\0").decode()
        self.f_off = self.i_off + 4 * (44 * 45 + 1)
        self.has_flags = data[self.f_off:self.f_off + 4] == b"FLG2"

    def flag(self, ent: int):
        """(16 colours, pixels) of the entity's flag, or None."""
        if not self.has_flags:
            return None
        n, w, h = self.data[self.f_off + 4:self.f_off + 7]
        pal = struct.unpack_from("<16I", self.data, self.f_off + 8)
        idx_at = self.f_off + 8 + 64
        i = self.data[idx_at + ent]
        if i == 0xFF or i >= n:
            return None
        px_at = idx_at + (self.n_ent + 3) // 4 * 4 + i * (w * h // 2)
        return pal, self.data[px_at:px_at + w * h // 2]

    def name(self, ent: int) -> str:
        return self.data[self.e_off + NAME * ent:][:NAME].split(b"\0")[0].decode()

    def rec(self, i: int):
        k, kind, _, ent = struct.unpack_from("<12sBBH", self.data, self.r_off + REC * i)
        return k, kind, ent

    def _walk(self, s: bytes):
        """(entity of the longest alias prefix that starts s, entity of the full callsign s), -1 = none."""
        lo, hi, best, exact = 0, self.n, -1, -1
        for length in range(1, min(len(s), KEY) + 1):
            p = s[:length]
            a, b = lo, hi                                 # first record whose key is >= p ...
            while a < b:
                m = (a + b) // 2
                if self.rec(m)[0][:length] < p:
                    a = m + 1
                else:
                    b = m
            lo, b = a, hi                                 # ... and the first whose key's start is > p
            while a < b:
                m = (a + b) // 2
                if self.rec(m)[0][:length] <= p:
                    a = m + 1
                else:
                    b = m
            hi = a
            if lo >= hi:
                break
            for i in range(lo, min(lo + 2, hi)):          # the key p itself, if there: first of the range
                k, kind, ent = self.rec(i)
                if k.rstrip(b"\0") != p:
                    break
                if kind == 0:
                    best = ent
                elif length == len(s):
                    exact = ent
        return best, exact

    def lookup(self, call: str) -> int:
        """The entity number of a callsign, -1 if none."""
        s = call.upper().encode("ascii", "replace")
        if not s or len(s) > KEY or s[:1] == b"<":
            return -1
        best, exact = self._walk(s)
        if exact >= 0:
            return exact
        if b"/" not in s:
            return best
        return self._walk(base(s.decode()).encode())[0]


def base(call: str) -> str:
    """A/B: the part that says where the station is. A known suffix (/P, /QRP,
    a single digit ...) is dropped; otherwise the shorter part is the
    prefix (KH6/W1ABC, W1ABC/KH6), the first one if they are equal."""
    a, _, b = call.partition("/")
    b = b.split("/")[0]
    if not b or b in SUFFIXES or (len(b) == 1 and b.isdigit()):
        return a
    if not a:
        return b
    return a if len(a) <= len(b) else b


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) not in (2, 3):
        print(__doc__)
        return 2
    flags = Path(argv[2]).read_bytes() if len(argv) == 3 else None      # FLAGS.BIN of tools/ft8cty/flags.py
    data, info = build(Path(argv[0]).read_text(encoding="latin-1"), flags)
    Path(argv[1]).parent.mkdir(parents=True, exist_ok=True)
    Path(argv[1]).write_bytes(data)
    print(f"{argv[1]}: {len(data)} bytes, {info}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
