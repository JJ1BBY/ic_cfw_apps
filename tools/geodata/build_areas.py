"""Build the municipality and town tables from the boundary polygons.

Inputs (under --src, see README.md):
  n03/N03-20260101.shp/.dbf          国土数値情報 行政区域 (2026-01-01)
  jcc/munitable.csv                  JCC/JCG table (jl1nie/JCC-JCG-List)
  estat_town/shp/r2kaNN.shp/.dbf     e-Stat 2020 census small-area boundaries
Outputs (under --out):
  muni.bin, muniqt.bin, town.bin, townqt.bin, build_areas_report.txt

Method: each 1st-order mesh (40' x 1 deg) is rasterised at the cell grid of
depth D (meshcode.py) by sampling cell centres against the polygons (even-odd
rule). Sea cells are filled from the nearest land within about 1 km
(4-neighbour dilation). Each 3rd-order mesh is then stored as a quadtree whose
leaves hold a value (0 = nothing; 0 is "don't care" when merging, so the
outer edge of the sea fill does not split cells).
"""
import argparse
import csv
import datetime
import os
import re
import struct
import sys
import zipfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
import geofile  # noqa: E402
from dbf import read_dbf  # noqa: E402
from meshcode import mesh3_code  # noqa: E402
from shp import read_shp  # noqa: E402

MUNI_DEPTH = 5      # 32 x 32 cells per 3rd mesh: about 29 m x 35 m
TOWN_DEPTH = 3      # 8 x 8 cells per 3rd mesh: about 116 m x 142 m
FILL_KM = 1.0       # sea fill distance

NODE_FLAG = 0x80000000


# ---------------------------------------------------------------- loading

def load_n03(src):
    base = os.path.join(src, "n03", "N03-20260101")
    polys = read_shp(base + ".shp")
    names, rows = read_dbf(base + ".dbf", "utf-8")
    ix = {n: i for i, n in enumerate(names)}
    vals = []
    info = {}
    for r in rows:
        code = int(r[ix["N03_007"]])
        vals.append(code)
        info.setdefault(code, (r[ix["N03_001"]], r[ix["N03_002"]],
                               r[ix["N03_003"]], r[ix["N03_004"]],
                               r[ix["N03_005"]]))
    return polys, vals, info


def extract_towns(src):
    d = os.path.join(src, "estat_town")
    outd = os.path.join(d, "shp")
    os.makedirs(outd, exist_ok=True)
    for i in range(1, 48):
        z = os.path.join(d, "A002005212020DDSWC%02d-JGD2011.zip" % i)
        target = os.path.join(outd, "r2ka%02d.shp" % i)
        if os.path.exists(target):
            continue
        with zipfile.ZipFile(z) as zf:
            for n in zf.namelist():
                if os.path.basename(n) != n or "/" in n or "\\" in n:
                    raise ValueError("unexpected path in zip: %r" % n)
                zf.extract(n, outd)
    return outd


def load_towns(src):
    """Return polys, values (town index + 1, or 0 for water), town list."""
    shpdir = extract_towns(src)
    polys = []
    vals = []
    towns = {}      # key -> dict
    for i in range(1, 48):
        base = os.path.join(shpdir, "r2ka%02d" % i)
        p = read_shp(base + ".shp")
        names, rows = read_dbf(base + ".dbf", "cp932")
        ix = {n: k for k, n in enumerate(names)}
        assert len(p) == len(rows)
        for poly, r in zip(p, rows):
            hcode = r[ix["HCODE"]]
            key = r[ix["PREF"]] + r[ix["CITY"]] + r[ix["S_AREA"]]
            if hcode == "8154":          # water-surface district
                polys.append(poly)
                vals.append(("", None))
                continue
            t = towns.get(key)
            area = float(r[ix["AREA"]] or 0)
            if t is None or area > t["area"]:
                towns[key] = dict(key=key, name=r[ix["S_NAME"]],
                                  city2020=int(r[ix["PREF"]] + r[ix["CITY"]]),
                                  lon=float(r[ix["X_CODE"]]),
                                  lat=float(r[ix["Y_CODE"]]),
                                  area=area, citynm=r[ix["CITY_NAME"]])
            polys.append(poly)
            vals.append((key, None))
    keys = sorted(towns)
    kindex = {k: n + 1 for n, k in enumerate(keys)}
    v = [kindex[k] if k else 0 for k, _ in vals]
    return polys, v, [towns[k] for k in keys]


def load_munitable(src):
    out = {}
    with open(os.path.join(src, "jcc", "munitable.csv"), encoding="utf-8") as f:
        for r in csv.DictReader(f):
            out[int(r["muniCd"])] = r
    return out


# ------------------------------------------------------------ rasterising

class Rings:
    """All polygon edges in one place, with per-polygon bbox arrays."""

    def __init__(self, polys, vals):
        keep = [(p, v) for p, v in zip(polys, vals) if p is not None]
        self.polys = [p for p, _ in keep]
        self.vals = np.array([v for _, v in keep], dtype=np.uint32)
        bb = np.array([p.bbox for p in self.polys], dtype=np.float64)
        self.xmin, self.ymin, self.xmax, self.ymax = bb.T

    def select(self, lon0, lat0, lon1, lat1):
        m = ((self.xmax >= lon0) & (self.xmin <= lon1) &
             (self.ymax >= lat0) & (self.ymin <= lat1))
        return np.nonzero(m)[0]


def rasterise(rings, idxs, Y0, X0, H, W, depth, out):
    """Fill out[H, W] (uint32) with polygon values at cell centres."""
    ys = 120 * (1 << depth)
    xs = 80 * (1 << depth)
    for k in idxs:
        poly = rings.polys[k]
        v = rings.vals[k]
        ex0 = []
        ey0 = []
        ex1 = []
        ey1 = []
        for ring in poly.parts:
            gx = ring[:, 0] * xs - (100 * xs + X0)
            gy = ring[:, 1] * ys - Y0
            ex0.append(gx[:-1]); ey0.append(gy[:-1])
            ex1.append(gx[1:]); ey1.append(gy[1:])
        x0 = np.concatenate(ex0); y0 = np.concatenate(ey0)
        x1 = np.concatenate(ex1); y1 = np.concatenate(ey1)
        lo = np.minimum(y0, y1)
        hi = np.maximum(y0, y1)
        # rows j with lo <= j + 0.5 < hi
        jmin = np.maximum(np.ceil(lo - 0.5), 0).astype(np.int64)
        jmax = np.minimum(np.ceil(hi - 0.5) - 1, H - 1).astype(np.int64)
        n = jmax - jmin + 1
        sel = n > 0
        if not sel.any():
            continue
        x0 = x0[sel]; y0 = y0[sel]; x1 = x1[sel]; y1 = y1[sel]
        jmin = jmin[sel]; n = n[sel]
        rep = np.repeat(np.arange(len(n)), n)
        start = np.repeat(np.cumsum(n) - n, n)
        j = jmin[rep] + (np.arange(rep.size) - start)
        yc = j + 0.5
        xc = x0[rep] + (yc - y0[rep]) * (x1[rep] - x0[rep]) / (y1[rep] - y0[rep])
        # first cell whose centre is right of the crossing
        c = np.floor(xc - 0.5).astype(np.int64) + 1
        np.clip(c, 0, W, out=c)
        r0 = int(j.min()); r1 = int(j.max()) + 1
        c0 = int(c.min()); c1 = int(c.max())
        if c1 <= c0:
            continue
        hh = r1 - r0
        ww = c1 - c0 + 1
        cnt = np.bincount((j - r0) * ww + (c - c0), minlength=hh * ww)
        par = (np.cumsum(cnt.reshape(hh, ww), axis=1)[:, :-1] & 1).astype(bool)
        out[r0:r1, c0:c1][par] = v


def sea_fill(a, steps):
    """Fill zero cells from 4-neighbours, `steps` times (in place)."""
    for _ in range(steps):
        z = a == 0
        if not z.any():
            break
        src = np.zeros_like(a)
        src[1:, :] = a[:-1, :]
        t = np.zeros_like(a); t[:-1, :] = a[1:, :]
        np.copyto(src, t, where=(src == 0))
        t = np.zeros_like(a); t[:, 1:] = a[:, :-1]
        np.copyto(src, t, where=(src == 0))
        t = np.zeros_like(a); t[:, :-1] = a[:, 1:]
        np.copyto(src, t, where=(src == 0))
        if not (z & (src != 0)).any():
            break
        np.copyto(a, src, where=z)


# --------------------------------------------------------------- quadtree

class QuadTree:
    def __init__(self, depth):
        self.depth = depth
        self.index = []         # (mesh3, value)
        self.nodes = []         # 4-tuples
        self.node_ix = {}

    def node(self, ch):
        k = self.node_ix.get(ch)
        if k is None:
            k = len(self.nodes)
            self.nodes.append(ch)
            self.node_ix[ch] = k
        return NODE_FLAG | k

    def build(self, sub):
        nz = sub[sub != 0]
        if nz.size == 0:
            return 0
        a = nz.min()
        if a == nz.max():
            return int(a)
        h = sub.shape[0] // 2
        return self.node((self.build(sub[:h, :h]), self.build(sub[:h, h:]),
                          self.build(sub[h:, :h]), self.build(sub[h:, h:])))

    def add_block(self, p, u, a):
        """a: (80*S, 80*S) array for 1st mesh (p, u), row 0 = south."""
        S = 1 << self.depth
        big = np.uint32(0xFFFFFFFF)
        v = a.reshape(80, S, 80, S)
        mx = v.max(axis=(1, 3))
        mn = np.where(v == 0, big, v).min(axis=(1, 3))
        for i, k in zip(*np.nonzero(mx)):
            code = mesh3_code(p * 80 + int(i), u * 80 + int(k))
            if mn[i, k] == mx[i, k]:
                self.index.append((code, int(mx[i, k])))
            else:
                self.index.append((code, self.build(
                    a[i * S:(i + 1) * S, k * S:(k + 1) * S])))

    def write(self, path, date, tag):
        self.index.sort()
        # 1st-mesh directory
        d = []
        for n, (code, _) in enumerate(self.index):
            m1 = code // 10000
            if d and d[-1][0] == m1:
                d[-1][2] += 1
            else:
                d.append([m1, n, 1])
        recoff = 64
        diroff = recoff + 8 * len(self.index)
        auxoff = diroff + 12 * len(d)
        with open(path, "wb") as f:
            f.write(geofile.pack_header(
                geofile.KIND_QUADTREE, self.depth, len(self.index), 8, recoff,
                len(self.nodes), auxoff, len(d), diroff, date, tag))
            f.write(b"".join(struct.pack("<II", c, v) for c, v in self.index))
            f.write(b"".join(struct.pack("<III", *e) for e in d))
            f.write(b"".join(struct.pack("<4I", *n) for n in self.nodes))


# ------------------------------------------------------------------ tables

PREF_EN = {
    1: "Hokkaido", 2: "Aomori", 3: "Iwate", 4: "Miyagi", 5: "Akita",
    6: "Yamagata", 7: "Fukushima", 8: "Ibaraki", 9: "Tochigi", 10: "Gunma",
    11: "Saitama", 12: "Chiba", 13: "Tokyo", 14: "Kanagawa", 15: "Niigata",
    16: "Toyama", 17: "Ishikawa", 18: "Fukui", 19: "Yamanashi", 20: "Nagano",
    21: "Gifu", 22: "Shizuoka", 23: "Aichi", 24: "Mie", 25: "Shiga",
    26: "Kyoto", 27: "Osaka", 28: "Hyogo", 29: "Nara", 30: "Wakayama",
    31: "Tottori", 32: "Shimane", 33: "Okayama", 34: "Hiroshima",
    35: "Yamaguchi", 36: "Tokushima", 37: "Kagawa", 38: "Ehime", 39: "Kochi",
    40: "Fukuoka", 41: "Saga", 42: "Nagasaki", 43: "Kumamoto", 44: "Oita",
    45: "Miyazaki", 46: "Kagoshima", 47: "Okinawa"}


KANJI_NUM = {"〇": 0, "一": 1, "二": 2, "三": 3, "四": 4, "五": 5,
             "六": 6, "七": 7, "八": 8, "九": 9}


def kanji_to_int(s):
    """一..九十九 (and plain digits) -> int, or None."""
    if s.isdigit():
        return int(s)
    if not s or any(c not in KANJI_NUM and c != "十" for c in s):
        return None
    if "十" in s:
        a, _, b = s.partition("十")
        return (KANJI_NUM[a] if a else 1) * 10 + (KANJI_NUM[b] if b else 0)
    n = 0
    for c in s:
        n = n * 10 + KANJI_NUM[c]
    return n


def load_jpost(src):
    """日本郵便 KEN_ALL_ROME.CSV -> (city_en, towns).
    city_en: (pref, city text without spaces) -> romaji of the city part.
    towns:   (pref, city text without spaces) -> {town: romaji}."""
    city_en = {}
    towns = {}
    path = os.path.join(src, "jpost", "KEN_ALL_ROME.CSV")
    with open(path, encoding="cp932", newline="") as f:
        for r in csv.reader(f):
            pref, city, town, cen, ten = r[1], r[2], r[3], r[5], r[6]
            key = (pref, city.replace("\u3000", "").replace(" ", ""))
            city_en.setdefault(key, cen.title())
            if town == "以下に掲載がない場合":
                continue
            t = town.split("（")[0].split("\u3000")[0].strip()
            e = ten.split(" (")[0].split("(")[0].strip().title()
            if t and e:
                towns.setdefault(key, {}).setdefault(t, e)
    return city_en, towns


def town_romaji(name, key, towns):
    """Romaji of a census small-area name, or ("", 0). flags: bit 0 = the
    romaji covers only the longer-named postal district that the name starts
    with; bit 1 = a chome number was added."""
    cand = towns.get(key)
    if not cand:
        return "", 0
    n = name
    for p in ("大字", "字"):
        if n.startswith(p) and len(n) > len(p):
            n = n[len(p):]
            break
    chome = None
    m = re.match(r"^(.*?)([〇一二三四五六七八九十0-9]+)丁目$", n)
    if m:
        k = kanji_to_int(m.group(2))
        if k is not None:
            n, chome = m.group(1), k
    if n in cand:
        flags = 0
        en = cand[n]
    else:
        best = ""
        for t in cand:
            if n.startswith(t) and len(t) > len(best):
                best = t
        if not best:
            return "", 0
        en = cand[best]
        flags = 1
    if chome is not None:
        en += " %d-Chome" % chome
        flags |= 2
    return en[:60], flags


def load_romaji(src):
    """JCC / ward code -> romaji; JCG code -> {Japanese name: romaji}."""
    jcc = {}
    with open(os.path.join(src, "jcc", "jcc-list-utf8.csv"),
              encoding="utf-8") as f:
        for r in csv.DictReader(f):
            jcc[r["JCC"]] = r["Name1"]
    jcg = {}
    with open(os.path.join(src, "jcc", "jcg-list-utf8.csv"),
              encoding="utf-8") as f:
        for r in csv.DictReader(f):
            jcg.setdefault(r["JCG"], {})[r["Name2"]] = r["Name1"]
    return jcc, jcg


MUNI_REC = struct.Struct("<I8s8s8s4s12s24s36s24s36s24sI12s20s20s20s")


def write_muni(path, info, mt, date, report, romaji, jpost):
    rjcc, rjcg = romaji
    city_en = jpost[0]
    recs = []
    for code in sorted(info):
        pref, _shinko, gun, city, ward = info[code]
        r = mt.get(code)
        flags = 0
        if r is None:
            if city != "所属未定地":
                report.append("muni %05d %s%s%s not in munitable" %
                              (code, pref, city, ward))
            jcc = wd = jcg = ham = jcct = jcgt = ""
        else:
            jcc, wd, jcg, ham = r["JCCCd"], r["WDCd"], r["JCGCd"], r["hamlogCd"]
            jcct, jcgt = r["JCC_text"], r["JCG_text"]
            mcity = r["City"].replace(" ", "")
            if mcity != city + ward:
                report.append("name differs %05d N03=%s%s munitable=%s" %
                              (code, city, ward, r["City"]))
        if city == "所属未定地":
            flags |= 1
        jcc_en = rjcc.get(jcc, "")
        ward_en = rjcc.get(wd, "")
        if not jcc_en:                    # county towns and villages
            jcc_en = (city_en.get((pref, gun + city + ward)) or
                      city_en.get((pref, city + ward)) or "")
            if " Gun " in jcc_en:         # drop the county; JCG carries it
                jcc_en = jcc_en.split(" Gun ", 1)[1]
            jcc_en = jcc_en[:20]
        jcg_en = ""
        if jcg:
            names = rjcg.get(jcg, {})
            jcg_en = names.get(jcgt) or next(iter(names.values()), "")
        recs.append(MUNI_REC.pack(
            code, jcc.encode(), wd.encode(), jcg.encode(), ham.encode(),
            geofile.fixstr(pref, 12), geofile.fixstr(gun, 24),
            geofile.fixstr(city, 36), geofile.fixstr(ward, 24),
            geofile.fixstr(jcct, 36), geofile.fixstr(jcgt, 24), flags,
            geofile.fixstr(PREF_EN[code // 1000], 12),
            geofile.fixstr(jcc_en, 20), geofile.fixstr(ward_en, 20),
            geofile.fixstr(jcg_en, 20)))
    with open(path, "wb") as f:
        f.write(geofile.pack_header(geofile.KIND_MUNI, 0, len(recs),
                                    MUNI_REC.size, 64, 0, 0, 0, 0, date,
                                    "N03-2026+JCC"))
        f.write(b"".join(recs))


TOWN_REC = struct.Struct("<QIIiiIHHIHH")


def write_town(path, towns, dominant, date, info, jpost):
    pool = bytearray()
    recs = []
    matched = approx = 0
    for n, t in enumerate(towns):
        nm = t["name"].encode("utf-8")
        mc = dominant.get(n + 1, 0) or t["city2020"]
        en, fl = "", 0
        if mc in info and nm:
            pref, _s, gun, city, ward = info[mc]
            key = (pref, city + ward)
            en, fl = town_romaji(t["name"], key, jpost[1])
            if not en and gun:
                en, fl = town_romaji(t["name"], (pref, gun + city + ward),
                                     jpost[1])
        enb = en.encode("ascii", "replace")
        if enb:
            matched += 1
            approx += fl & 1
        recs.append(TOWN_REC.pack(int(t["key"]), dominant.get(n + 1, 0),
                                  t["city2020"], round(t["lat"] * 1e6),
                                  round(t["lon"] * 1e6), len(pool), len(nm),
                                  fl, len(pool) + len(nm), len(enb), 0))
        pool += nm + enb
    print("town romaji: %d of %d (%d by a longer postal district)" % (
        matched, len(towns), approx))
    recoff = 64
    auxoff = recoff + TOWN_REC.size * len(recs)
    with open(path, "wb") as f:
        f.write(geofile.pack_header(geofile.KIND_TOWN, 0, len(recs),
                                    TOWN_REC.size, recoff, len(pool), auxoff,
                                    0, 0, date, "eStat-2020"))
        f.write(b"".join(recs))
        f.write(pool)


# -------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=str(_W / "src"))
    ap.add_argument("--out", default=str(_W / "tables"))
    ap.add_argument("--date", default=datetime.date.today().strftime("%Y%m%d"))
    ap.add_argument("--only", help="comma list of 1st mesh codes (testing)")
    ap.add_argument("--muni-only", action="store_true",
                    help="rewrite muni.bin only (no rasterising)")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    report = []

    print("loading N03 ...", flush=True)
    mpolys, mvals, minfo = load_n03(args.src)
    if args.muni_only:
        write_muni(os.path.join(args.out, "muni.bin"), minfo,
                   load_munitable(args.src), args.date, report,
                   load_romaji(args.src), load_jpost(args.src))
        print("muni.bin written; %d report lines" % len(report))
        return
    mr = Rings(mpolys, mvals)
    print("loading e-Stat towns ...", flush=True)
    tpolys, tvals, towns = load_towns(args.src)
    tr = Rings(tpolys, tvals)
    mt = load_munitable(args.src)

    # blocks touched by any municipality polygon
    blocks = set()
    for k in range(len(mr.polys)):
        p0 = int(mr.ymin[k] * 1.5); p1 = int(mr.ymax[k] * 1.5)
        u0 = int(mr.xmin[k] - 100); u1 = int(mr.xmax[k] - 100)
        for p in range(p0, p1 + 1):
            for u in range(u0, u1 + 1):
                blocks.add((p, u))
    if args.only:
        want = {int(x) for x in args.only.split(",")}
        blocks = {b for b in blocks if b[0] * 100 + b[1] in want}
    blocks = sorted(blocks)

    mq = QuadTree(MUNI_DEPTH)
    tq = QuadTree(TOWN_DEPTH)
    pair_count = {}
    mfill = int(round(FILL_KM * 32))
    tfill = int(round(FILL_KM * 8))
    for bn, (p, u) in enumerate(blocks):
        lat0 = p / 1.5; lon0 = 100 + u
        S5 = 80 << MUNI_DEPTH
        S3 = 80 << TOWN_DEPTH
        M5 = mfill; M3 = tfill
        # margins in degrees for polygon selection
        mlat = (M5 + 1) / (120 * 32); mlon = (M5 + 1) / (80 * 32)
        idx = mr.select(lon0 - mlon, lat0 - mlat, lon0 + 1 + mlon,
                        lat0 + 2 / 3 + mlat)
        if idx.size == 0:
            continue
        a5 = np.zeros((S5 + 2 * M5, S5 + 2 * M5), dtype=np.uint32)
        rasterise(mr, idx, p * S5 - M5, u * S5 - M5, a5.shape[0], a5.shape[1],
                  MUNI_DEPTH, a5)
        land5 = a5.copy()
        sea_fill(a5, mfill)
        mq.add_block(p, u, a5[M5:M5 + S5, M5:M5 + S5])

        tidx = tr.select(lon0 - mlon, lat0 - mlat, lon0 + 1 + mlon,
                         lat0 + 2 / 3 + mlat)
        a3 = np.zeros((S3 + 2 * M3, S3 + 2 * M3), dtype=np.uint32)
        if tidx.size:
            rasterise(tr, tidx, p * S3 - M3, u * S3 - M3, a3.shape[0],
                      a3.shape[1], TOWN_DEPTH, a3)
        # dominant 2026 municipality of each town (land cells only)
        samp = land5[2::4, 2::4][:a3.shape[0], :a3.shape[1]]
        both = (a3 != 0) & (samp != 0)
        if both.any():
            comb = a3[both].astype(np.int64) << 20 | samp[both].astype(np.int64)
            uq, cn = np.unique(comb, return_counts=True)
            for c, n in zip(uq.tolist(), cn.tolist()):
                pair_count[c] = pair_count.get(c, 0) + n
        sea_fill(a3, tfill)
        tq.add_block(p, u, a3[M3:M3 + S3, M3:M3 + S3])
        print("block %d/%d %02d%02d  muni idx %d nodes %d  town idx %d nodes %d"
              % (bn + 1, len(blocks), p, u, len(mq.index), len(mq.nodes),
                 len(tq.index), len(tq.nodes)), flush=True)

    dominant = {}
    best = {}
    for c, n in pair_count.items():
        t = c >> 20; m = c & 0xFFFFF
        if n > best.get(t, 0):
            best[t] = n; dominant[t] = m
    for n, t in enumerate(towns):
        if n + 1 not in dominant:
            report.append("town %s %s%s has no cell" % (t["key"], t["citynm"],
                                                       t["name"]))

    mq.write(os.path.join(args.out, "muniqt.bin"), args.date, "N03-2026")
    tq.write(os.path.join(args.out, "townqt.bin"), args.date, "eStat-2020")
    write_muni(os.path.join(args.out, "muni.bin"), minfo, mt, args.date, report,
               load_romaji(args.src), load_jpost(args.src))
    write_town(os.path.join(args.out, "town.bin"), towns, dominant, args.date,
               minfo, load_jpost(args.src))
    with open(os.path.join(args.out, "build_areas_report.txt"), "w",
              encoding="utf-8") as f:
        f.write("muni quadtree: %d meshes, %d nodes\n" % (len(mq.index),
                                                         len(mq.nodes)))
        f.write("town quadtree: %d meshes, %d nodes, %d towns\n" % (
            len(tq.index), len(tq.nodes), len(towns)))
        f.write("\n".join(report) + "\n")
    print("done; %d report lines" % len(report))


if __name__ == "__main__":
    main()
