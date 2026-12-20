# SPDX-License-Identifier: MIT
"""data/meteor/showers.csv -> the card's C:\\IC-705\\METEOR\\SHOWERS.BIN, and the
METEOR module's rules in Python: the activity
profile, the list of peaks in time order, the outlook at a place.

    python -m tools.meteor.showersbin data/meteor/showers.csv OUT/SHOWERS.BIN

SHOWERS.BIN, "MSH1", little-endian, read whole by the module (about 7 KB):
  header, 52 bytes:
    0  char[4]  "MSH1"
    4  u16      format version (1)
    6  u16      number of showers
    8  u16      record size (32)
    10 u16      size of the name pool
    12 u32      offset of the records
    16 u32      offset of the name pool
    20 char[8]  build date YYYYMMDD
    28 char[16] source tag, NUL padded
    44 u16      ZHR per unit of peak flux (zhr_equiv = flux x this)
    46 u16      0
    48 u32      CRC-32 (zlib's) of everything after the header
  records, 32 bytes each, in the order of the peak's solar longitude:
    0  u16  IAU number
    2  char[3] code
    5  u8   flags: bit0 daytime, bit1 strength known, bit2 profile from
            Report 13, bit3 south (dec < -30), bit4 profile kind G (else L)
    6  u16  peak solar longitude x 100
    8  u8   activity starts this many degrees before the peak, x 2
    9  u8   activity ends this many degrees after the peak, x 2
    10 u16  RA x 100 (J2000)
    12 s16  Dec x 100
    14 s16  RA drift x 1000 (degrees a day)
    16 s16  Dec drift x 1000
    18 u16  a x 1000 (rise, per degree, natural log)
    20 u16  b x 1000 (decay)
    22 u16  c x 100 (G profiles; 0 for L)
    24 s16  (lambda0 - peak) x 100 (G profiles; 0 for L)
    26 u16  peak flux x 10000 (km^-2 hr^-1; 0 = unknown)
    28 u8   Vg (km/s, rounded)
    29 u8   0
    30 u16  offset of the name in the pool
  name pool: the names, ASCII, each ended by a NUL.

A value that does not fit its field stops the build (never cut silently)."""
from __future__ import annotations

import csv
import math
import struct
import sys
import zlib
from dataclasses import dataclass
from datetime import date
from pathlib import Path

from . import astro

MAGIC, VERSION, REC, HEAD = b"MSH1", 1, 32, 52
HEADER = struct.Struct("<4sHHHHII8s16sHHI")
RECORD = struct.Struct("<H3sBHBBHhhhHHHhHBBH")
assert HEADER.size == HEAD and RECORD.size == REC

F_DAY, F_STRENGTH, F_R13, F_SOUTH, F_G = 1, 2, 4, 8, 16


@dataclass
class Shower:
    iau: int
    code: str
    name: str
    flags: int
    peak: float        # solar longitude of the peak
    before: float      # degrees of activity before the peak
    after: float
    ra: float
    dec: float
    dra: float
    ddec: float
    a: float
    b: float
    c: float
    lam0_off: float    # lambda0 - peak (G)
    flux: float        # 0 = unknown
    vg: float

    @property
    def daytime(self) -> bool:
        return bool(self.flags & F_DAY)


def read_csv(path: Path) -> tuple[list[Shower], int]:
    lines = [l for l in path.read_text(encoding="utf-8").splitlines() if not l.startswith("#")]
    out = []
    for r in csv.DictReader(lines):
        peak = float(r["lambda_peak"])
        before = (peak - float(r["lambda_begin"])) % 360.0
        after = (float(r["lambda_end"]) - peak) % 360.0
        g = r["profile"] == "G"
        flags = ((F_DAY if r["daytime"] == "1" else 0) | (F_STRENGTH if r["flux_pk"] else 0)
                 | (F_R13 if r["profile"] in "LG" else 0) | (F_SOUTH if r["south"] == "1" else 0)
                 | (F_G if g else 0))
        off = ((float(r["lambda0"]) - peak + 180.0) % 360.0) - 180.0 if g else 0.0
        out.append(Shower(int(r["iau"]), r["code"], r["name"], flags, peak, before, after,
                          float(r["ra"]), float(r["dec"]), float(r["dra"]), float(r["ddec"]),
                          float(r["a"]), float(r["b"]), float(r["c"]) if g else 0.0, off,
                          float(r["flux_pk"]) if r["flux_pk"] else 0.0, float(r["vg"])))
    head = path.read_text(encoding="utf-8").splitlines()[0]
    k = int(head.split("flux x ")[1].split()[0]) if "flux x " in head else 0
    return out, k


def _fit(v: float, scale: float, lo: int, hi: int, what: str) -> int:
    n = round(v * scale)
    if not lo <= n <= hi:
        raise ValueError(f"{what} = {v} does not fit ({lo}..{hi} after x{scale})")
    return n


def make(showers: list[Shower], zhr_per_flux: int, build_date: str, tag: str) -> bytes:
    showers = sorted(showers, key=lambda s: s.peak)
    pool, names = bytearray(), []
    for s in showers:
        n = s.name.encode("ascii", "replace")
        names.append(len(pool))
        pool += n + b"\0"
    recs = bytearray()
    for s, noff in zip(showers, names):
        w = f"{s.code} "
        if len(s.code) != 3:
            raise ValueError(f"code {s.code!r} is not 3 characters")
        recs += RECORD.pack(
            s.iau, s.code.encode("ascii"), s.flags,
            _fit(s.peak % 360.0, 100, 0, 35999, w + "peak"),
            _fit(s.before, 2, 0, 255, w + "before"), _fit(s.after, 2, 0, 255, w + "after"),
            _fit(s.ra % 360.0, 100, 0, 35999, w + "RA"), _fit(s.dec, 100, -9000, 9000, w + "Dec"),
            _fit(s.dra, 1000, -32767, 32767, w + "dRA"), _fit(s.ddec, 1000, -32767, 32767, w + "dDec"),
            _fit(s.a, 1000, 0, 65535, w + "a"), _fit(s.b, 1000, 0, 65535, w + "b"),
            _fit(s.c, 100, 0, 65535, w + "c"), _fit(s.lam0_off, 100, -32767, 32767, w + "lambda0"),
            _fit(s.flux, 10000, 0, 65535, w + "flux"), _fit(s.vg, 1, 0, 255, w + "Vg"), 0,
            _fit(noff, 1, 0, 65535, w + "name offset"))
    body = bytes(recs) + bytes(pool)
    head = HEADER.pack(MAGIC, VERSION, len(showers), REC, len(pool), HEAD, HEAD + len(recs),
                       build_date.encode("ascii")[:8], tag.encode("ascii")[:15],
                       zhr_per_flux, 0, zlib.crc32(body) & 0xFFFFFFFF)
    return head + body


def read(data: bytes) -> tuple[list[Shower], dict]:
    """What the module reads; raises ValueError where it would say BAD SHOWER DATA."""
    if len(data) < HEAD:
        raise ValueError("short")
    (magic, ver, n, rec, npool, roff, poff, bdate, tag, k, _z, crc) = HEADER.unpack_from(data)
    if magic != MAGIC or ver != VERSION or rec != REC:
        raise ValueError("not MSH1 version 1")
    if roff != HEAD or poff != roff + n * REC or poff + npool != len(data):
        raise ValueError("sizes do not match")
    if zlib.crc32(data[HEAD:]) & 0xFFFFFFFF != crc:
        raise ValueError("CRC")
    out = []
    for i in range(n):
        (iau, code, flags, pk, bf, af, ra, dec, dra, ddec, a, b, c, off, flux, vg, _z2,
         noff) = RECORD.unpack_from(data, roff + i * REC)
        if noff >= npool:
            raise ValueError("name offset")
        end = data.index(b"\0", poff + noff)
        out.append(Shower(iau, code.decode("ascii"), data[poff + noff:end].decode("ascii"),
                          flags, pk / 100, bf / 2, af / 2, ra / 100, dec / 100, dra / 1000,
                          ddec / 1000, a / 1000, b / 1000, c / 100, off / 100, flux / 10000,
                          float(vg)))
    info = dict(date=bdate.decode("ascii"), tag=tag.rstrip(b"\0").decode("ascii"),
                zhr_per_flux=k)
    return out, info


# --- the module's rules -------------------------------------------------------

def activity(s: Shower, lam: float) -> float:
    """Activity relative to the peak (1 at the peak), Report 13's profile forms:
    asymmetric Laplace (eq. 9) or the type IV generalized logistic (eq. 11)."""
    x = ((lam - s.peak + 180.0) % 360.0) - 180.0
    if s.flags & F_G and s.c > 0:
        def g(y):  # log of (e^(-a y/c) + e^(b y/c))^(-c), kept in logs
            u, v = -s.a * y / s.c, s.b * y / s.c
            m = max(u, v)
            return -s.c * (m + math.log(math.exp(u - m) + math.exp(v - m)))
        y_pk = -s.lam0_off           # peak - lambda0 (the report's rounded peak)
        y_mode = s.c / (s.a + s.b) * math.log(s.a / s.b) if s.a > 0 and s.b > 0 else y_pk
        return math.exp(g(x + y_pk) - g(y_mode))  # eq. 20: 1 at the true mode
    return math.exp(s.a * x) if x < 0 else math.exp(-s.b * x)


def zhr_now(s: Shower, lam: float, k: int) -> float | None:
    if not s.flags & F_STRENGTH:
        return None
    return s.flux * k * activity(s, lam)


def radiant_at(s: Shower, lam: float) -> tuple[float, float]:
    """The radiant moved by its daily drift from the peak's position."""
    days = (((lam - s.peak + 180.0) % 360.0) - 180.0) / astro.DEG_PER_DAY
    return (s.ra + s.dra * days) % 360.0, s.dec + s.ddec * days


def peak_time(s: Shower, j_near: float) -> float:
    return astro.time_of_longitude(s.peak, j_near)


def events(showers: list[Shower], j_from: float, j_to: float) -> list[tuple[float, Shower]]:
    """Every peak between two times, in time order (the screen's list)."""
    out = []
    for s in showers:
        j = peak_time(s, j_from)
        while j > j_from:
            j -= 365.2422
        while j < j_to:
            if j >= j_from:
                out.append((j, s))
            j = astro.time_of_longitude(s.peak, j + 365.2422)
    out.sort(key=lambda e: e[0])
    return out


def nearest_future(evs: list[tuple[float, Shower]], j_now: float) -> int:
    for i, (j, _s) in enumerate(evs):
        if j >= j_now:
            return i
    return len(evs) - 1


def outlook(s: Shower, j: float, lat: float, lon: float, k: int) -> dict:
    """At one time and place: radiant altitude, Sun altitude, day/night, and the
    hourly guide = ZHR-equivalent x activity x sin(altitude) (0 below the horizon)."""
    lam = astro.solar_longitude(j)
    ra, dec = radiant_at(s, lam)
    alt, az = astro.radiant_altaz(ra, dec, j, lat, lon)
    salt, _ = astro.sun_altaz(j, lat, lon)
    z = zhr_now(s, lam, k)
    rate = None if z is None else z * max(0.0, math.sin(math.radians(alt)))
    return dict(alt=alt, az=az, sun_alt=salt, dn=astro.day_or_night(salt), zhr=z, rate=rate)


def best_hour(s: Shower, j_center: float, lat: float, lon: float, k: int,
              step_min: int = 10) -> dict:
    """Over the 24 hours centred on j_center: the highest radiant altitude and
    its time, and the hours the radiant is above the horizon (the DETAIL page)."""
    best, up = None, 0
    for i in range(0, 24 * 60, step_min):
        j = j_center - 0.5 + i / 1440.0
        o = outlook(s, j, lat, lon, k)
        if o["alt"] > 0:
            up += step_min
        if best is None or o["alt"] > best[1]["alt"]:
            best = (j, o)
    return dict(jd=best[0], alt=best[1]["alt"], rate=best[1]["rate"], hours_up=up / 60.0)


def main(argv: list[str]) -> int:
    showers, k = read_csv(Path(argv[1]))
    data = make(showers, k, date.today().strftime("%Y%m%d"), "MDC2026+MEO13")
    Path(argv[2]).write_bytes(data)
    back, info = read(data)
    print(f"{len(back)} showers, {len(data)} bytes -> {argv[2]} ({info})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
