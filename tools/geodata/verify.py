"""Check the built tables against the source polygons and write the test pairs.

1. Hand-picked points (testpoints.csv) with an expected prefecture and
   municipality written by hand: the table must give the same answer.
2. Points near municipality boundaries, picked automatically from the
   quadtree cells at the finest level, where the table agrees with an exact
   point-in-polygon test on the source data.
3. Accuracy statistics: random points in all meshes, and in boundary meshes
   only, compared with the exact point-in-polygon answer.

Writes <out>/tests/testpairs.csv and <out>/tests/verify_report.txt.
"""
import argparse
import csv
import os
import random
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
import build_areas  # noqa: E402
from lookup import GeoTables, NODE_FLAG  # noqa: E402
from meshcode import locator, mesh3_of, mesh3_rowcol  # noqa: E402
from shp import point_in_polygon  # noqa: E402


class Truth:
    def __init__(self, polys, vals):
        self.r = build_areas.Rings(polys, vals)

    def at(self, lat, lon):
        r = self.r
        m = ((r.xmin <= lon) & (r.xmax >= lon) & (r.ymin <= lat) & (r.ymax >= lat))
        for k in np.nonzero(m)[0]:
            if point_in_polygon(r.polys[k], lon, lat):
                return int(r.vals[k])
        return 0


def muni_label(m):
    if not m:
        return ""
    return m["city"] + m["wardname"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=str(_W / "src"))
    ap.add_argument("--out", default=str(_W))
    ap.add_argument("--random", type=int, default=20000)
    ap.add_argument("--edge", type=int, default=5000)
    args = ap.parse_args()
    tables = os.path.join(args.out, "tables")
    tdir = os.path.join(args.out, "tests")
    os.makedirs(tdir, exist_ok=True)
    g = GeoTables(tables)

    print("loading polygons ...", flush=True)
    mp, mv, _ = build_areas.load_n03(args.src)
    mtruth = Truth(mp, mv)
    tp, tv, towns = build_areas.load_towns(args.src)
    ttruth = Truth(tp, tv)

    # quadtree index in memory (for sampling only)
    h = g.muniqt.h
    raw = g.muniqt.read(h["recoff"], 8 * h["nrec"])
    index = [struct.unpack_from("<II", raw, 8 * i) for i in range(h["nrec"])]
    edge_meshes = [c for c, v in index if v & NODE_FLAG]
    rnd = random.Random(20261128)

    def rand_in(code):
        a, b = mesh3_rowcol(code)
        return ((a + rnd.random()) / 120, 100 + (b + rnd.random()) / 80)

    report = []

    # ---- accuracy statistics
    def stats(name, codes, n):
        eq = ne = sea_fill = sea_none = land_none = 0
        teq = tne = tnone = 0
        bad = []
        for _ in range(n):
            lat, lon = rand_in(rnd.choice(codes))
            q = g.query(lat, lon)
            t = mtruth.at(lat, lon)
            if t == 0:
                if q["muni_code"]:
                    sea_fill += 1
                else:
                    sea_none += 1
                continue
            if q["muni_code"] == 0:
                land_none += 1
            elif q["muni_code"] == t:
                eq += 1
            else:
                ne += 1
                if len(bad) < 5:
                    bad.append((lat, lon, t, q["muni_code"]))
            tt = ttruth.at(lat, lon)
            if tt:
                if q["town"] and q["town"]["key"] == towns[tt - 1]["key"]:
                    teq += 1
                else:
                    tne += 1
            else:
                tnone += 1
        land = eq + ne + land_none
        report.append("[%s] %d points: land %d, sea %d" % (name, n, land,
                                                         sea_fill + sea_none))
        report.append("  municipality: same %d (%.3f%%), different %d, "
                      "none %d" % (eq, 100.0 * eq / max(land, 1), ne, land_none))
        report.append("  sea points: filled from nearby land %d, none %d" % (
            sea_fill, sea_none))
        report.append("  town (land points with a town polygon): same %d "
                      "(%.2f%%), different %d; no town polygon %d" % (
                          teq, 100.0 * teq / max(teq + tne, 1), tne, tnone))
        for b in bad:
            report.append("  e.g. %.6f,%.6f truth %05d table %05d" % b)

    all_codes = [c for c, _ in index]
    print("random sample ...", flush=True)
    stats("all meshes", all_codes, args.random)
    print("edge sample ...", flush=True)
    stats("boundary meshes", edge_meshes, args.edge)

    # ---- test pairs
    rows = []
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "testpoints.csv"), encoding="utf-8") as f:
        hand = list(csv.DictReader(f))
    pts = [(r["id"], float(r["lat"]), float(r["lon"]), r["note"],
            r["expect_pref"], r["expect_city"]) for r in hand]
    # boundary points: finest-level leaves where the table agrees with truth
    nid = len(pts)
    seen_pref = set()
    tries = 0
    while len(pts) < nid + 16 and tries < 5000:
        tries += 1
        lat, lon = rand_in(rnd.choice(edge_meshes))
        q = g.query(lat, lon)
        if not q["muni_edge"] or not q["muni_code"]:
            continue
        pref = q["muni_code"] // 1000
        if pref in seen_pref:
            continue
        t = mtruth.at(lat, lon)
        if t != q["muni_code"]:
            continue
        seen_pref.add(pref)
        pts.append((str(len(pts) + 1), round(lat, 6), round(lon, 6),
                    "境界の近く（自動で選んだ点、最も細かい格子）", "", ""))

    # points near SOTA summits / POTA parks (when the tables exist)
    for nm, pf, zf, tag in (("SOTA", g.sota, g.sota_zone, "S"),
                            ("POTA", g.pota, g.pota_zone, "P")):
        if not pf:
            continue
        zoned = [i for i in range(pf.h["nrec"])
                 if pf.get_index(i)["zone_len"]]
        plain = [i for i in range(pf.h["nrec"])
                 if not pf.get_index(i)["zone_len"]]
        picks = ([("代表点（区域の中のはず）", rnd.choice(zoned)) for _ in range(6)] +
                 [("区域のある公園／山頂から約 1 km 離れた点", rnd.choice(zoned))
                  for _ in range(4)] +
                 [("区域なし（距離と方位だけ）", rnd.choice(plain))
                  for _ in range(4)])
        for what, i in picks:
            r = pf.get_index(i)
            lat, lon = r["lat"], r["lon"]
            if "1 km" in what:
                ang = rnd.random() * 6.2831853
                lat += 0.009 * __import__("math").cos(ang)
                lon += 0.011 * __import__("math").sin(ang)
            pts.append((str(len(pts) + 1), round(lat, 6), round(lon, 6),
                        "%s %s %s %s" % (nm, r["ref"], r["name"], what), "", ""))

    hand_ok = hand_ng = 0
    for pid, lat, lon, note, epref, ecity in pts:
        q = g.query(lat, lon)
        m = q["muni"]
        t = q["town"]
        tm = mtruth.at(lat, lon)
        tt = ttruth.at(lat, lon)
        check = ""
        if epref and epref != "?":
            ok = m is not None and m["pref"] == epref and muni_label(m) == ecity
            check = "OK" if ok else "NG"
            if ok:
                hand_ok += 1
            else:
                hand_ng += 1
        rows.append(dict(
            id=pid, lat="%.6f" % lat, lon="%.6f" % lon, note=note,
            locator=locator(lat, lon), mesh3=mesh3_of(lat, lon),
            muni_code="%05d" % q["muni_code"] if q["muni_code"] else "",
            pref=m["pref"] if m else "", gun=m["gun"] if m else "",
            city=m["city"] if m else "", ward=m["wardname"] if m else "",
            jcc=m["jcc"] if m else "", jcc_ward=m["ward"] if m else "",
            jcg=m["jcg"] if m else "", hamlog=m["hamlog"] if m else "",
            pref_en=m["pref_en"] if m else "", city_en=m["jcc_en"] if m else "",
            ward_en=m["ward_en"] if m else "", jcg_en=m["jcg_en"] if m else "",
            town_en=t["name_en"] if t else "",
            town_en_approx="1" if t and t["en_flags"] & 1 else "",
            near_boundary="1" if q["muni_edge"] else "",
            town=t["name"] if t else "", town_key=t["key"] if t else "",
            town_other_muni="1" if q.get("town_other_muni") else "",
            sota_near=";".join("%s %.0fm %.0fdeg" % (p["ref"], p["dist_m"],
                                                     p["bearing"])
                               for p in q.get("sota_near", [])[:3]),
            pota_near=";".join("%s %.0fm %.0fdeg" % (p["ref"], p["dist_m"],
                                                     p["bearing"])
                               for p in q.get("pota_near", [])[:3]),
            sota_zone=";".join(h["ref"] for h in q.get("sota_zone_hit", [])),
            pota_zone=";".join(h["ref"] for h in q.get("pota_zone_hit", [])),
            truth_muni_code="%05d" % tm if tm else "",
            truth_town_key=towns[tt - 1]["key"] if tt else "",
            hand_check=check))
    with open(os.path.join(tdir, "testpairs.csv"), "w", encoding="utf-8",
              newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    agree_m = sum(1 for r in rows if r["muni_code"] == r["truth_muni_code"])
    agree_t = sum(1 for r in rows if r["town_key"] == r["truth_town_key"])
    report.insert(0, "test pairs: %d (hand-checked OK %d, NG %d); "
                  "table = polygon truth: municipality %d, town %d" % (
                      len(rows), hand_ok, hand_ng, agree_m, agree_t))
    for r in rows:
        if r["hand_check"] == "NG" or r["muni_code"] != r["truth_muni_code"]:
            report.append("  check id %s %s: table %s %s%s, truth %s, hand %s" % (
                r["id"], r["note"], r["muni_code"], r["city"], r["ward"],
                r["truth_muni_code"], r["hand_check"]))
    with open(os.path.join(tdir, "verify_report.txt"), "w",
              encoding="utf-8") as f:
        f.write("\n".join(report) + "\n")
    sys.stdout.reconfigure(encoding="utf-8")
    print("\n".join(report))


if __name__ == "__main__":
    main()
