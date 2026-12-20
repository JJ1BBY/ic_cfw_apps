"""Convert the SOTAPOTA intermediate dataset (v0.12, prepared separately by
the user) into the radio-side files.

Needs NumPy (for the polygon simplification). Input: the extracted dataset
folder (release/*_lookup.csv, *_points.csv and the GeoJSON files named by
`preferred_file`). Nothing in the dataset is modified.

Outputs (in --out; names fit 8.3):
  sota.bin  pota.bin        indexed point tables (see build_points.py)
  sota.txt  pota.txt        line-oriented point lists (see build_points.py)
  sotazone.bin potazone.bin zone polygons with a 2nd-mesh index

Zones: only the *preferred* zone of each reference is stored, and only for
boundary_mode estimated_zone (SOTA) and candidate_only (POTA). review_only
and point_only references keep their point and get no zone. Rings are
simplified (Douglas-Peucker, --tol-sota / --tol-pota metres), rings smaller
than --min-ring-m2 are dropped (never the largest ring of a zone), vertices
are stored as i32 degrees * 1e6. No union of zones from different sources.

<kind>zone.bin: common 64-byte header (kind 6 = SOTA zones, 7 = POTA zones;
record count = zones; "aux" = the point-record index array; directory =
2nd mesh -> run in that array), then
  zone record (at the offset given by the point record):
    i32 min_lat, min_lon, max_lat, max_lon   (degrees * 1e6)
    u32 ring count
    ring: u32 vertex count n, then n * (i32 lat, i32 lon); closed (first =
          last). A point is inside when it is inside an odd number of rings
          (even-odd rule; holes and multipart zones need no flag).
  aux:  u32 point-record numbers (into <kind>.bin), grouped per 2nd mesh
  directory: 12-byte entries (u32 2nd mesh, u32 first, u32 count), sorted.
A zone is listed under every 2nd mesh its bounding box touches.
"""
import argparse
import csv
import datetime
import json
import math
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
import build_points  # noqa: E402
import geofile  # noqa: E402
from meshcode import mesh2_from_rowcol  # noqa: E402

KIND_SOTA_ZONE = 6
KIND_POTA_ZONE = 7
MODE_BITS = {"point_only": 0, "estimated_zone": 1, "candidate_only": 2,
             "review_only": 3}
ZONE_MODES = ("estimated_zone", "candidate_only")


def simplify(xy, tol):
    """Douglas-Peucker on an (n, 2) array of metres; keeps both ends."""
    n = len(xy)
    if n <= 3:
        return np.arange(n)
    keep = np.zeros(n, dtype=bool)
    keep[0] = keep[-1] = True
    stack = [(0, n - 1)]
    while stack:
        a, b = stack.pop()
        if b <= a + 1:
            continue
        p = xy[a + 1:b]
        d = xy[b] - xy[a]
        L = math.hypot(d[0], d[1])
        if L == 0:
            dist = np.hypot(p[:, 0] - xy[a, 0], p[:, 1] - xy[a, 1])
        else:
            dist = np.abs(d[0] * (p[:, 1] - xy[a, 1]) -
                          d[1] * (p[:, 0] - xy[a, 0])) / L
        i = int(dist.argmax())
        if dist[i] > tol:
            k = a + 1 + i
            keep[k] = True
            stack.append((a, k))
            stack.append((k, b))
    return np.nonzero(keep)[0]


def ring_area_m2(xy):
    x = xy[:, 0]; y = xy[:, 1]
    return abs(float((x[:-1] * y[1:] - x[1:] * y[:-1]).sum())) / 2


def zone_rings(geom, tol, min_area):
    polys = [geom["coordinates"]] if geom["type"] == "Polygon" \
        else geom["coordinates"]
    rings = []
    for poly in polys:
        for ring in poly:
            a = np.asarray(ring, dtype=np.float64)[:, :2]    # lon, lat
            lat0 = float(a[:, 1].mean())
            sx = 111320.0 * math.cos(math.radians(lat0))
            xy = np.column_stack([a[:, 0] * sx, a[:, 1] * 110574.0])
            idx = simplify(xy, tol)
            if len(idx) < 4:
                continue
            rings.append((ring_area_m2(xy[idx]), a[idx]))
    if not rings:
        return []
    big = max(range(len(rings)), key=lambda i: rings[i][0])
    return [r for i, (ar, r) in enumerate(rings)
            if i == big or ar >= min_area]


def pack_zone(rings):
    allpts = np.concatenate(rings)
    lat = allpts[:, 1]; lon = allpts[:, 0]
    out = bytearray(struct.pack(
        "<4iI", math.floor(lat.min() * 1e6), math.floor(lon.min() * 1e6),
        math.ceil(lat.max() * 1e6), math.ceil(lon.max() * 1e6), len(rings)))
    for r in rings:
        pts = np.column_stack([np.rint(r[:, 1] * 1e6),
                               np.rint(r[:, 0] * 1e6)]).astype("<i4")
        out += struct.pack("<I", len(pts)) + pts.tobytes()
    bb = (lat.min(), lon.min(), lat.max(), lon.max())
    return bytes(out), bb


def mesh2_cells(bb):
    la0, lo0, la1, lo1 = bb
    a0, a1 = int(la0 * 12), int(la1 * 12)
    b0, b1 = int((lo0 - 100) * 8), int((lo1 - 100) * 8)
    return [mesh2_from_rowcol(a, b) for a in range(a0, a1 + 1)
            for b in range(b0, b1 + 1)]


def load(dataset, name):
    with open(os.path.join(dataset, "release", name + "_lookup.csv"),
              encoding="utf-8-sig") as f:
        lookup = list(csv.DictReader(f))
    with open(os.path.join(dataset, name + "_points.csv"),
              encoding="utf-8-sig") as f:
        points = {r["reference"]: r for r in csv.DictReader(f)}
    return lookup, points


def build(dataset, name, out, date, today, tol, min_area, cache):
    lookup, points = load(dataset, name)
    items = []
    for lk in lookup:
        pt = points[lk["reference"]]
        if pt.get("active", "1") not in ("1", "true", "True"):
            raise SystemExit("inactive reference in lookup: " + lk["reference"])
        jname = " ".join((lk["name_ja"] or lk["name"]).split())
        flags = MODE_BITS[lk["boundary_mode"]] << 8
        if name == "pota":
            flags |= build_points.park_type(pt.get("park_type", ""), jname) << 4
        vt = (pt.get("valid_to") or "").strip()
        if vt and build_points.parse_date(vt) < today:
            flags |= 1
        items.append(dict(
            ref=lk["reference"], name=jname,
            name_en=" ".join(lk["name"].split()).encode("ascii", "replace").decode("ascii"),
            lat=float(lk["latitude"]), lon=float(lk["longitude"]),
            alt=int(float(pt["elevation_m"])) if pt.get("elevation_m") else 0,
            points=int(float(pt["points"])) if pt.get("points") else 0,
            flags=flags, mode=lk["boundary_mode"],
            file=lk["preferred_file"], fidx=lk["preferred_feature_index"]))
    # zones
    zone_blob = bytearray(64)         # header is written at the end
    zones = []                        # (item, bbox)
    for it in items:
        if it["mode"] not in ZONE_MODES:
            continue
        if not it["file"] or it["fidx"] == "":
            raise SystemExit("no preferred zone for " + it["ref"])
        feats = cache.get(it["file"])
        if feats is None:
            with open(os.path.join(dataset, it["file"]), encoding="utf-8") as f:
                feats = cache[it["file"]] = json.load(f)["features"]
        feat = feats[int(it["fidx"])]
        if feat["properties"]["reference"] != it["ref"]:
            raise SystemExit("reference mismatch in %s[%s]: %s != %s" % (
                it["file"], it["fidx"], feat["properties"]["reference"],
                it["ref"]))
        rings = zone_rings(feat["geometry"], tol, min_area)
        if not rings:
            raise SystemExit("zone vanished after simplification: " + it["ref"])
        blob, bb = pack_zone(rings)
        it["zone_off"] = len(zone_blob)
        it["zone_len"] = len(blob)
        zone_blob += blob
        zones.append((it, bb))
    return items, zone_blob, zones


def write_zone_file(path, kind, zone_blob, zones, order, date, tag):
    """order: ref -> point-record number in the final point table."""
    cells = {}
    for it, bb in zones:
        for m in mesh2_cells(bb):
            cells.setdefault(m, []).append(order[it["ref"]])
    aux = []
    d = []
    for m in sorted(cells):
        d.append((m, len(aux), len(cells[m])))
        aux += sorted(cells[m])
    diroff = len(zone_blob)
    auxoff = diroff + 12 * len(d)
    hdr = geofile.pack_header(kind, 0, len(zones), 0, 64, len(aux), auxoff,
                              len(d), diroff, date, tag)
    zone_blob[0:64] = hdr
    with open(path, "wb") as f:
        f.write(zone_blob)
        f.write(b"".join(struct.pack("<III", *e) for e in d))
        f.write(struct.pack("<%dI" % len(aux), *aux))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dataset", default=str(_W / "src" / "sotapota"))
    ap.add_argument("--out", default=str(_W / "tables"))
    ap.add_argument("--date", default=datetime.date.today().strftime("%Y%m%d"))
    ap.add_argument("--tol-sota", type=float, default=3.0)
    ap.add_argument("--tol-pota", type=float, default=15.0)
    ap.add_argument("--min-ring-m2", type=float, default=2000.0)
    ap.add_argument("--only", choices=("sota", "pota"))
    args = ap.parse_args()
    today = datetime.datetime.strptime(args.date, "%Y%m%d").date()
    os.makedirs(args.out, exist_ok=True)
    cache = {}
    for name, zkind, kind, tol in (
            ("sota", KIND_SOTA_ZONE, geofile.KIND_SOTA, args.tol_sota),
            ("pota", KIND_POTA_ZONE, geofile.KIND_POTA, args.tol_pota)):
        if args.only and args.only != name:
            continue
        items, blob, zones = build(args.dataset, name, args.out, args.date,
                                   today, tol, args.min_ring_m2, cache)
        for it in items:
            it["mesh2"] = None
        # record numbers follow write_bin's sort order
        from meshcode import mesh2_code
        for it in items:
            it["mesh2"] = mesh2_code(it["lat"], it["lon"])
        srt = sorted(items, key=lambda it: (it["mesh2"], it["ref"]))
        order = {it["ref"]: n for n, it in enumerate(srt)}
        build_points.write_bin(os.path.join(args.out, name + ".bin"), kind,
                               items, args.date, "SOTAPOTA-v012")
        build_points.write_txt(os.path.join(args.out, name + ".txt"), name,
                               items, args.date)
        write_zone_file(os.path.join(args.out, name + "zone.bin"), zkind, blob,
                        zones, order, args.date, "SOTAPOTA-v012")
        print("%s: %d points, %d zones, zone file %.1f MB" % (
            name, len(items), len(zones), len(blob) / 1e6))


if __name__ == "__main__":
    main()
