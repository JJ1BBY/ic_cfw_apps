# SPDX-License-Identifier: MIT
"""OpenStreetMap data -> MAP.BIN for APRS RX (format: mods/aprs/src/map_fmt.h).

    python -m tools.aprsmap.build IN.osm [IN2.osm ...] --bbox S,W,N,E -o MAP.BIN

What it does (all the heavy work, so that the radio only reads and draws):
  1. keeps main roads (motorway .. tertiary), railways (not in tunnels), rivers, water and the
     names of places and stations;
  2. per level (MAP_LEVELS tile sizes), picks the kinds that level shows;
  3. cuts every line at the tile edges, puts it in the tile's 4096 x 4096 grid, and thins its
     points (Douglas-Peucker, about half a pixel at the level's largest drawing);
  4. writes each tile (at most MAP_TILE_MAX bytes: when one is fuller, its tolerance grows
     and then the least important kinds go) and the index.
The data is OpenStreetMap's (ODbL 1.0): the file carries the credit, the radio shows it."""
from __future__ import annotations

import argparse
import math
import struct
import sys
import unicodedata
from dataclasses import dataclass
from pathlib import Path

from . import fmt as F
from . import osm

E7 = 10_000_000
ATTRIBUTION = "Map data (c) OpenStreetMap contributors, ODbL"
# a tile's edge per level (degrees) and the kinds each level shows
LEVELS = [
    (1 / 4, {F.MAP_C_WATER, F.MAP_C_RAIL, F.MAP_C_PRIMARY, F.MAP_C_MAJOR, F.MAP_C_CITY}),
    (1 / 16, {F.MAP_C_WATER, F.MAP_C_RIVER, F.MAP_C_RAIL, F.MAP_C_SECONDARY, F.MAP_C_PRIMARY, F.MAP_C_MAJOR,
              F.MAP_C_CITY, F.MAP_C_SUBURB, F.MAP_C_STATION}),
    (1 / 64, {F.MAP_C_WATER, F.MAP_C_RIVER, F.MAP_C_RAIL, F.MAP_C_MINOR, F.MAP_C_SECONDARY, F.MAP_C_PRIMARY,
              F.MAP_C_MAJOR, F.MAP_C_CITY, F.MAP_C_SUBURB, F.MAP_C_STATION, F.MAP_C_LOCAL}),
]
TOLERANCE = 4.0                     # tile units: 4096 across, drawn at up to 512 px -> half a pixel
NAME_MAX = 40                       # bytes of a name


def way_class(tags: dict[str, str]) -> int | None:
    h, r = tags.get("highway", ""), tags.get("railway", "")
    if h in ("motorway", "trunk"):
        return F.MAP_C_MAJOR
    if h == "primary":
        return F.MAP_C_PRIMARY
    if h == "secondary":
        return F.MAP_C_SECONDARY
    if h == "tertiary" or h.endswith("_link"):
        return F.MAP_C_MINOR
    if r in ("rail", "subway", "light_rail", "monorail"):
        return None if tags.get("tunnel", "no") not in ("no", "") else F.MAP_C_RAIL
    if tags.get("natural") in ("water", "coastline") or tags.get("waterway") == "riverbank":
        return F.MAP_C_WATER
    if tags.get("waterway") in ("river", "canal"):
        return F.MAP_C_RIVER
    return None


def point_class(tags: dict[str, str]) -> int | None:
    p = tags.get("place", "")
    if p in ("city", "town"):
        return F.MAP_C_CITY
    if p in ("village", "suburb", "quarter"):
        return F.MAP_C_SUBURB
    if p in ("neighbourhood", "hamlet"):
        return F.MAP_C_LOCAL
    if tags.get("railway") == "station" and tags.get("station") != "subway" and tags.get("name"):
        return F.MAP_C_STATION
    return None


def names(tags: dict[str, str]) -> tuple[bytes, bytes]:
    """(English or romanised name in ASCII, Japanese name in Shift_JIS); either may be empty."""
    en = ""
    for k in ("name:en", "name:ja-Latn", "name:ja_rm"):
        if tags.get(k):
            en = tags[k]
            break
    if not en and tags.get("name", "").isascii():
        en = tags.get("name", "")
    # long vowels and other marks dropped (Tōkyō -> Tokyo): the radio's ASCII has none
    en = "".join(c for c in unicodedata.normalize("NFKD", en) if not unicodedata.combining(c))
    en_b = en.encode("ascii", "replace")[:NAME_MAX] if en else b""
    ja = tags.get("name:ja") or tags.get("name", "")
    try:
        ja_b = ja.encode("cp932")
    except UnicodeEncodeError:
        ja_b = b""
    if len(ja_b) > NAME_MAX:                                   # cut on a character boundary
        ja_b = ja[:NAME_MAX // 2].encode("cp932", "replace")[:NAME_MAX]
    return en_b, ja_b


# ---- geometry ---------------------------------------------------------------------------
def clip(p0, p1, x0, y0, x1, y1):
    """Liang-Barsky: the part of segment p0-p1 inside the box, or None."""
    (ax, ay), (bx, by) = p0, p1
    dx, dy = bx - ax, by - ay
    t0, t1 = 0.0, 1.0
    for p, q in ((-dx, ax - x0), (dx, x1 - ax), (-dy, ay - y0), (dy, y1 - ay)):
        if p == 0:
            if q < 0:
                return None
            continue
        t = q / p
        if p < 0:
            if t > t1:
                return None
            t0 = max(t0, t)
        else:
            if t < t0:
                return None
            t1 = min(t1, t)
    return (ax + t0 * dx, ay + t0 * dy), (ax + t1 * dx, ay + t1 * dy)


def pieces(pts, box):
    """A polyline cut to a box: the runs that lie inside."""
    out, cur = [], []
    for a, b in zip(pts, pts[1:]):
        c = clip(a, b, *box)
        if c is None:
            if cur:
                out.append(cur)
                cur = []
            continue
        if cur and (abs(cur[-1][0] - c[0][0]) > 1e-9 or abs(cur[-1][1] - c[0][1]) > 1e-9):
            out.append(cur)
            cur = []
        if not cur:
            cur = [c[0]]
        cur.append(c[1])
        if c[1] != b:                                           # left the box
            out.append(cur)
            cur = []
    if cur:
        out.append(cur)
    return [p for p in out if len(p) >= 2]


def simplify(pts, tol):
    """Douglas-Peucker on integer points."""
    if len(pts) < 3:
        return pts
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        i, j = stack.pop()
        (ax, ay), (bx, by) = pts[i], pts[j]
        dx, dy = bx - ax, by - ay
        n = math.hypot(dx, dy)
        best, at = -1.0, -1
        for k in range(i + 1, j):
            px, py = pts[k]
            d = abs(dy * (px - ax) - dx * (py - ay)) / n if n else math.hypot(px - ax, py - ay)
            if d > best:
                best, at = d, k
        if best > tol:
            keep[at] = True
            stack += [(i, at), (at, j)]
    return [p for p, k in zip(pts, keep) if k]


# ---- encoding ---------------------------------------------------------------------------
def varint(v: int) -> bytes:
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def zigzag(v: int) -> int:
    return (v << 1) ^ (v >> 63) if v < 0 else v << 1


def encode_line(cls: int, pts) -> bytes:
    out = bytearray([cls]) + varint(len(pts)) + struct.pack("<HH", *pts[0])
    for (ax, ay), (bx, by) in zip(pts, pts[1:]):
        out += varint(zigzag(bx - ax)) + varint(zigzag(by - ay))
    return bytes(out)


def encode_label(cls: int, x: int, y: int, en: bytes, ja: bytes) -> bytes:
    return bytes([cls]) + struct.pack("<HH", x, y) + bytes([len(en)]) + en + bytes([len(ja)]) + ja


@dataclass
class Level:
    tile: float                     # degrees
    kinds: set
    lat0: float
    lon0: float
    nx: int
    ny: int


def make_level(tile: float, kinds: set, s: float, w: float, n: float, e: float) -> Level:
    lat0, lon0 = math.floor(s / tile) * tile, math.floor(w / tile) * tile
    nx, ny = max(1, math.ceil((e - lon0) / tile - 1e-9)), max(1, math.ceil((n - lat0) / tile - 1e-9))
    return Level(tile, kinds, lat0, lon0, nx, ny)


def to_units(lv: Level, tx: int, ty: int, lat: float, lon: float):
    """Tile (tx, ty)'s grid: x east, y south from the north-west corner, 0..4095."""
    west, north = lv.lon0 + tx * lv.tile, lv.lat0 + (ty + 1) * lv.tile
    return (lon - west) / lv.tile * F.MAP_UNITS, (north - lat) / lv.tile * F.MAP_UNITS


def build(data: osm.Data, bbox: tuple[float, float, float, float], log=print) -> bytes:
    s, w, n, e = bbox
    lines = []                                                    # (class, [(lat, lon)...])
    for tags, refs in data.ways:
        c = way_class(tags)
        if c is None:
            continue
        pts = [data.nodes[r] for r in refs if r in data.nodes]
        if len(pts) >= 2:
            lines.append((c, pts))
    labels = []
    for lat, lon, tags in data.points:
        c = point_class(tags)
        if c is not None and s <= lat <= n and w <= lon <= e:
            en, ja = names(tags)
            if en or ja:
                labels.append((c, lat, lon, en, ja))
    # the same name within about 500 m (OSM often has several points for one station): the first only
    kept, seen = [], []
    for lab in sorted(labels, key=lambda l: l[0]):
        c, lat, lon, en, ja = lab
        if any(en == e2 and ja == j2 and abs(lat - la2) < 0.0045 and abs(lon - lo2) < 0.0055 for la2, lo2, e2, j2 in seen):
            continue
        seen.append((lat, lon, en, ja))
        kept.append(lab)
    labels = kept
    levels = [make_level(t, k, s, w, n, e) for t, k in LEVELS][:F.MAP_LEVELS_MAX]
    head = bytearray(F.MAP_HEAD + F.MAP_LEVEL * len(levels))
    index_parts = []
    pos = len(head)
    for li, lv in enumerate(levels):
        # what each tile holds
        bucket: dict[tuple[int, int], list] = {}
        for c, pts in lines:
            if c not in lv.kinds:
                continue
            lats = [p[0] for p in pts]
            lons = [p[1] for p in pts]
            tx0 = max(0, int((min(lons) - lv.lon0) // lv.tile))
            tx1 = min(lv.nx - 1, int((max(lons) - lv.lon0) // lv.tile))
            ty0 = max(0, int((min(lats) - lv.lat0) // lv.tile))
            ty1 = min(lv.ny - 1, int((max(lats) - lv.lat0) // lv.tile))
            for ty in range(ty0, ty1 + 1):
                for tx in range(tx0, tx1 + 1):
                    u = [to_units(lv, tx, ty, la, lo) for la, lo in pts]
                    # the tile's box, and only the chosen area (S, W, N, E) in it
                    ax0, ay1 = to_units(lv, tx, ty, s, w)
                    ax1, ay0 = to_units(lv, tx, ty, n, e)
                    box = (max(0, ax0), max(0, ay0), min(F.MAP_UNITS - 1, ax1), min(F.MAP_UNITS - 1, ay1))
                    if box[0] >= box[2] or box[1] >= box[3]:
                        continue
                    for piece in pieces(u, box):
                        bucket.setdefault((tx, ty), []).append(("L", c, piece))
        for c, lat, lon, en, ja in labels:
            if c not in lv.kinds:
                continue
            tx, ty = int((lon - lv.lon0) // lv.tile), int((lat - lv.lat0) // lv.tile)
            if 0 <= tx < lv.nx and 0 <= ty < lv.ny:
                x, y = to_units(lv, tx, ty, lat, lon)
                bucket.setdefault((tx, ty), []).append(("P", c, (round(x), round(y)), en, ja))
        index = bytearray()
        worst = 0
        for ty in range(lv.ny):
            for tx in range(lv.nx):
                feats = bucket.get((tx, ty), [])
                blob = encode_tile(feats, log, (li, tx, ty))
                if blob is None:
                    index += struct.pack("<IH", 0, 0)
                    continue
                worst = max(worst, len(blob))
                index += struct.pack("<IH", 0x7FFFFFFF, len(blob))          # offset filled below
                index_parts.append((li, len(index) - 6, blob))
        struct.pack_into("<IiiHHII", head, F.MAP_HEAD + F.MAP_LEVEL * li, round(lv.tile * E7),
                         round(lv.lat0 * E7), round(lv.lon0 * E7), lv.nx, lv.ny, pos, 0)
        lv.index = index
        pos += len(index)
        log(f"level {li}: tile {lv.tile:.6f} deg, {lv.nx} x {lv.ny} tiles, "
            f"{sum(1 for p in index_parts if p[0] == li)} with data, largest {worst} B")
    # the indexes after the header, then the tiles
    body = bytearray()
    for lv in levels:
        body += lv.index
    data_pos = len(head) + len(body)
    tiles = bytearray()
    level_index_start = []
    acc = len(head)
    for lv in levels:
        level_index_start.append(acc)
        acc += len(lv.index)
    for li, at, blob in index_parts:
        struct.pack_into("<I", body, level_index_start[li] - len(head) + at, data_pos + len(tiles))
        tiles += blob
    struct.pack_into("<8sHHiiiiI", head, 0, b"IC7MAP1\0", F.MAP_VERSION, len(levels), round(s * E7), round(w * E7),
                     round(n * E7), round(e * E7), int(data.date or "0"))
    attr = ATTRIBUTION.encode("ascii")[:F.MAP_ATTR - 1]
    head[32:32 + len(attr)] = attr
    return bytes(head + body + tiles)


def encode_tile(feats, log, where):
    """Lines by class (drawing order), then labels by class; thinned to fit MAP_TILE_MAX."""
    if not feats:
        return None
    order = sorted(feats, key=lambda f: (f[0] == "P", f[1]))
    drop: set = set()
    tol = TOLERANCE
    for _ in range(16):
        out = []
        for f in order:
            if f[1] in drop:
                continue
            if f[0] == "L":
                pts = []
                for x, y in f[2]:
                    q = (min(F.MAP_UNITS - 1, max(0, round(x))), min(F.MAP_UNITS - 1, max(0, round(y))))
                    if not pts or pts[-1] != q:
                        pts.append(q)
                pts = simplify(pts, tol)
                if len(pts) >= 2:
                    out.append(encode_line(f[1], pts))
            else:
                out.append(encode_label(f[1], *f[2], f[3], f[4]))
        blob = struct.pack("<H", len(out)) + b"".join(out)
        if len(blob) <= F.MAP_TILE_MAX:
            if tol != TOLERANCE or drop:
                log(f"tile {where}: tolerance {tol}, left out {sorted(drop)} to fit {len(blob)} B")
            return blob if out else None
        if tol < 32:
            tol *= 2
        else:
            for c in (F.MAP_C_LOCAL, F.MAP_C_MINOR, F.MAP_C_RIVER, F.MAP_C_STATION, F.MAP_C_SECONDARY, F.MAP_C_WATER,
                      F.MAP_C_SUBURB, F.MAP_C_RAIL, F.MAP_C_PRIMARY):
                if c not in drop:
                    drop.add(c)
                    break
    raise SystemExit(f"tile {where} does not fit in {F.MAP_TILE_MAX} B")


def main(argv=None) -> None:
    ap = argparse.ArgumentParser(description="OpenStreetMap data -> MAP.BIN for APRS RX")
    ap.add_argument("inputs", nargs="+", type=Path, help=".osm (XML) or .osm.pbf")
    ap.add_argument("--bbox", required=True, help="S,W,N,E in degrees (the area to keep)")
    ap.add_argument("-o", "--out", type=Path, required=True)
    a = ap.parse_args(argv)
    bbox = tuple(float(v) for v in a.bbox.split(","))
    if len(bbox) != 4 or not (bbox[0] < bbox[2] and bbox[1] < bbox[3]):
        raise SystemExit("--bbox S,W,N,E with S < N and W < E")
    merged = osm.Data()
    for p in a.inputs:
        d = osm.read(p, bbox)
        merged.nodes.update(d.nodes)
        merged.ways += d.ways
        merged.points += d.points
        merged.date = max(merged.date, d.date)
    blob = build(merged, bbox, log=lambda m: print(m, file=sys.stderr))
    a.out.write_bytes(blob)
    print(f"{a.out}: {len(blob):,} B", file=sys.stderr)


if __name__ == "__main__":
    main()
