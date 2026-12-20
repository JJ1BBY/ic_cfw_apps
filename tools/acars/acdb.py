# SPDX-License-Identifier: MIT
"""Makes the card's C:\\IC-705\\ACARS\\ACDB.BIN for the ACARS RX List module from the OpenSky
Network's aircraft database: DETAIL shows the aircraft's type, model,
maker, class, engines, serial and line numbers, dates, country and operator's callsign.

    python -m tools.acars.acdb aircraft-database-complete-YYYY-MM.csv OUT/ACDB.BIN

Each person downloads the CSV themselves (opensky-network.org/data/aircraft; the file is
s3.opensky-network.org/data-samples/metadata/aircraft-database-complete-YYYY-MM.csv) and runs
this. The database is unlicensed: it is kept only in the private repository (data/opensky,
gzipped) and on the card, never published or given out. Work that is published
should cite the OpenSky Network: M. Schaefer et al., "Bringing up OpenSky: A large-scale ADS-B
sensor network for research", IPSN 2014.

The CSV: a heading line of column names, fields apart by commas, text in single quotes ('').
Only the columns of FIELDS are read; "owner" (it can hold a person's name) is never read. Each
value is cut to what DETAIL can show of it (WIDTH). A registration that comes twice keeps the
row with more fields filled; a row with none of the fields filled is left out.

ACDB.BIN, "ACD2" (mods/acars/src/ac_db.h has the same; little-endian):
    header 32 bytes: "ACD2", u32 records, u32 types, u32 at: records, types, small pool, big pool, 0
    records, sorted by key, 24 bytes: key[8] (the registration in capitals without '-', '.',
        spaces, 0-filled), type u24, serial u24 (big pool), line, built, first flight, country,
        operator's callsign: u16 each (small pool)
    types (the fields aircraft of one type share), 14 bytes: typecode u16 (small), model u24,
        maker u24 (big), maker's ICAO name u16, class u16, engines u16 (small)
    small pool: 0-ended strings at even offsets; a u16 is the offset / 2 (0 = empty)
    big pool: 0-ended strings; a u24 is the offset (0 = empty)
The strings that repeat (makers, models, countries, ...) are written once."""
from __future__ import annotations

import csv
import io
import struct
import sys
from pathlib import Path

MAGIC = b"ACD2"
KEY = 8
FREC, FTYPE, HEAD = 24, 14, 32
# (column, what DETAIL can show of it): mods/acars/src/ac_db.c has the same widths
FIELDS = [
    ("typecode", 4),
    ("model", 20),
    ("manufacturerName", 21),
    ("manufacturerIcao", 19),
    ("icaoAircraftClass", 3),
    ("engines", 16),
    ("serialNumber", 20),
    ("lineNumber", 20),
    ("built", 10),
    ("firstFlightDate", 10),
    ("country", 26),
    ("operatorCallsign", 25),
]
NAMES = [c for c, _ in FIELDS]
TYPE = ["typecode", "model", "manufacturerName", "manufacturerIcao", "icaoAircraftClass", "engines"]
BIG = {"model", "manufacturerName", "serialNumber"}


def key(reg: str) -> str:
    """'JA801A', '.JA801A', 'B-KKO' -> the key: capitals, no '-', '.', space."""
    return "".join(c for c in reg.upper() if c not in "-. ")


def clean(s: str, width: int) -> str:
    return "".join(c if 32 <= ord(c) < 127 else "?" for c in s.strip())[:width].rstrip()


def read_rows(text: str) -> list[tuple[str, list[str]]]:
    """(key, values in FIELDS order, cut to their widths) for each row with a registration."""
    rd = csv.reader(io.StringIO(text), delimiter=",", quotechar="'", doublequote=True)
    head = next(rd)
    cols = {n.strip().strip("'"): i for i, n in enumerate(head)}
    if "registration" not in cols:
        raise ValueError("no registration column")
    idx = [cols.get(c) for c in NAMES]
    out = []
    for row in rd:
        r = cols["registration"]
        if r >= len(row):
            continue
        k = key(row[r])
        if not (1 <= len(k) <= KEY) or not k.isascii() or not k.isalnum():
            continue
        vals = [clean(row[i], w) if i is not None and i < len(row) else "" for i, (_, w) in zip(idx, FIELDS)]
        if any(vals):                                # a registration and nothing else: no use
            out.append((k, vals))
    return out


class Pool:
    def __init__(self, align: int):
        self.align, self.data, self.at = align, bytearray(b"\0" * align), {"": 0}

    def put(self, s: str) -> int:
        if s not in self.at:
            self.at[s] = len(self.data) // self.align
            self.data += s.encode("ascii") + b"\0"
            while len(self.data) % self.align:
                self.data += b"\0"
        return self.at[s]


def build(rows: list[tuple[str, list[str]]]) -> bytes:
    best: dict[str, list[str]] = {}
    for k, v in rows:
        if k not in best or sum(map(bool, v)) > sum(map(bool, best[k])):
            best[k] = v
    small, big = Pool(2), Pool(1)
    types: dict[tuple, int] = {}
    trecs, recs = bytearray(), bytearray()
    u16 = lambda v: struct.pack("<H", v)                       # noqa: E731
    u24 = lambda v: struct.pack("<I", v)[:3]                   # noqa: E731
    for k in sorted(best):
        f = dict(zip(NAMES, best[k]))
        t = tuple(f[c] for c in TYPE)
        if t not in types:
            types[t] = len(types)
            trecs += (u16(small.put(f["typecode"])) + u24(big.put(f["model"])) + u24(big.put(f["manufacturerName"]))
                      + u16(small.put(f["manufacturerIcao"])) + u16(small.put(f["icaoAircraftClass"]))
                      + u16(small.put(f["engines"])))
        recs += (k.encode("ascii").ljust(KEY, b"\0") + u24(types[t]) + u24(big.put(f["serialNumber"]))
                 + b"".join(u16(small.put(f[c])) for c in ("lineNumber", "built", "firstFlightDate", "country",
                                                          "operatorCallsign")))
    if len(small.data) > 2 * 65536 or len(big.data) >= 1 << 24 or len(types) >= 1 << 24:
        raise ValueError("a pool is too big for its offsets")
    at_rec = HEAD
    at_typ = at_rec + len(recs)
    at_small = at_typ + len(trecs)
    at_big = at_small + len(small.data)
    head = MAGIC + struct.pack("<7I", len(best), len(types), at_rec, at_typ, at_small, at_big, 0)
    return head + bytes(recs) + bytes(trecs) + bytes(small.data) + bytes(big.data)


def lookup(data: bytes, reg: str) -> dict[str, str] | None:
    """The fields of `reg` as the module finds them (a binary search, the type, the pools), or None."""
    if data[:4] != MAGIC:
        raise ValueError("not an ACD2 file")
    n, ntyp, at_rec, at_typ, at_small, at_big, _ = struct.unpack_from("<7I", data, 4)
    want = key(reg).encode("ascii").ljust(KEY, b"\0")
    s16 = lambda o: data[at_small + 2 * o:data.index(b"\0", at_small + 2 * o)].decode() if o else ""  # noqa: E731
    s24 = lambda o: data[at_big + o:data.index(b"\0", at_big + o)].decode() if o else ""              # noqa: E731
    lo, hi = 0, n
    while lo < hi:
        mid = (lo + hi) // 2
        r = data[at_rec + mid * FREC:at_rec + (mid + 1) * FREC]
        if r[:KEY] == want:
            t = data[at_typ + int.from_bytes(r[8:11], "little") * FTYPE:][:FTYPE]
            g = lambda b, a: int.from_bytes(b[a:a + 2], "little")        # noqa: E731
            h = lambda b, a: int.from_bytes(b[a:a + 3], "little")        # noqa: E731
            return {"typecode": s16(g(t, 0)), "model": s24(h(t, 2)), "manufacturerName": s24(h(t, 5)),
                    "manufacturerIcao": s16(g(t, 8)), "icaoAircraftClass": s16(g(t, 10)), "engines": s16(g(t, 12)),
                    "serialNumber": s24(h(r, 11)), "lineNumber": s16(g(r, 14)), "built": s16(g(r, 16)),
                    "firstFlightDate": s16(g(r, 18)), "country": s16(g(r, 20)), "operatorCallsign": s16(g(r, 22))}
        if r[:KEY] < want:
            lo = mid + 1
        else:
            hi = mid
    return None


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__)
        return 2
    src, out = Path(argv[0]), Path(argv[1])
    rows = read_rows(src.read_text(encoding="utf-8", errors="replace"))
    data = build(rows)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    n, ntyp = struct.unpack_from("<II", data, 4)
    print(f"{len(rows)} rows with a registration -> {n} aircraft, {ntyp} types, {len(data):,} bytes -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
