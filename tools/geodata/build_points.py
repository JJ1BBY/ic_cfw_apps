"""Convert a SOTA or POTA point dataset (CSV) into the radio-side files.

Standard library only. The dataset itself is prepared elsewhere (by the
user) and handed over as a CSV file; this script only converts it.

Input: CSV, UTF-8 (a BOM is allowed), one header line, one point per line.
Columns are found by name; --map renames them. Required: ref, name, lat, lon.
Optional: alt (m), points, type, valid_to.
  python -I build_points.py --kind pota --in parks.csv
  python -I build_points.py --kind sota --in summits.csv --map ref=SummitCode,name=SummitName,lat=Latitude,lon=Longitude,alt=AltM,points=Points,valid_to=ValidTo --skip-lines 1

Outputs (in --out, file names fit 8.3):
  <kind>.bin  indexed table (2nd-mesh directory) for the location module
  <kind>.txt  the same points as text lines, for modules that read line by
              line (e.g. the FT8 module's nearest-park display)

<kind>.bin record (56 bytes, little-endian), sorted by (2nd mesh, ref):
  char[16] reference (ASCII, NUL padded)
  u32      2nd mesh code of the point
  i32      latitude  * 1e6
  i32      longitude * 1e6
  i16      altitude in metres (0 when unknown)
  u16      points (SOTA; 0 when unknown)
  u32      name offset in the string pool
  u16      name length in bytes (UTF-8)
  u16      flags: bit 0 not valid on the build date (valid_to in the past);
                  bits 4-7 park type: 1 国立公園, 2 国定公園,
                  3 都道府県立自然公園, 4 国営公園, 0 other / unknown;
                  bits 8-9 zone mode: 0 point only, 1 SOTA estimated zone,
                  2 POTA candidate zone, 3 zone under review (none stored)
  u32      zone record offset in <kind>zone.bin (0 = no zone stored)
  u32      zone record size in bytes
  u32      English name offset in the string pool
  u16      English name length in bytes (ASCII; 0 = none)
  u16      reserved (0)
Directory: 12-byte entries (u32 2nd mesh, u32 first record, u32 count).

<kind>.txt: UTF-8, LF line ends. First line
  #IC7PT<TAB>1<TAB><kind><TAB><YYYYMMDD><TAB><count>
then one line per point, sorted by reference:
  ref<TAB>lat*1e6<TAB>lon*1e6<TAB>alt_m<TAB>points<TAB>flags<TAB>name_ja<TAB>name_en
(integers in decimal; the names have no TAB or LF; name_en may be empty).
"""
import argparse
import csv
import datetime
import io
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
import geofile  # noqa: E402
from meshcode import mesh2_code  # noqa: E402

REC = struct.Struct("<16sIiihHIHHIIIHH")
assert REC.size == 56

TYPE_WORDS = [(1, r"国立公園$"), (2, r"国定公園$"),
              (3, r"(都|道|府|県)立.*自然公園$|自然公園$"), (4, r"^国営")]


def park_type(value, name):
    """Park type from a 'type' column (0-4 or a word), else from the name."""
    v = (value or "").strip()
    if v.isdigit():
        return int(v) & 15
    for t, pat in TYPE_WORDS:
        if v and re.search(pat, v):
            return t
    for t, pat in TYPE_WORDS:
        if re.search(pat, name):
            return t
    return 0


def parse_date(s):
    s = s.strip()
    for fmt in ("%Y-%m-%d", "%d/%m/%Y", "%Y/%m/%d", "%Y%m%d"):
        try:
            return datetime.datetime.strptime(s[:10], fmt).date()
        except ValueError:
            pass
    raise ValueError("unknown date format: %r" % s)


def read_points(path, colmap, skip_lines, today, ref_pattern):
    with open(path, encoding="utf-8-sig") as f:
        lines = f.read().splitlines()[skip_lines:]
    rdr = csv.DictReader(io.StringIO("\n".join(lines)))
    col = {k: colmap.get(k, k) for k in
           ("ref", "name", "lat", "lon", "alt", "points", "type", "valid_to")}
    for k in ("ref", "name", "lat", "lon"):
        if col[k] not in rdr.fieldnames:
            raise SystemExit("column %r (for %s) not in %s" % (
                col[k], k, rdr.fieldnames))
    out = []
    seen = set()
    for n, r in enumerate(rdr, start=2 + skip_lines):
        ref = r[col["ref"]].strip()
        if ref_pattern and not re.match(ref_pattern, ref):
            continue
        if not ref.isascii() or len(ref) > 16 or not ref:
            raise SystemExit("line %d: bad reference %r" % (n, ref))
        if ref in seen:
            raise SystemExit("line %d: duplicate reference %r" % (n, ref))
        seen.add(ref)
        name = " ".join(r[col["name"]].split())     # no TAB / LF
        lat = float(r[col["lat"]]); lon = float(r[col["lon"]])
        if not (20 <= lat <= 46.5 and 122 <= lon <= 154.5):
            raise SystemExit("line %d: %s outside Japan (%s, %s)" % (n, ref,
                                                                    lat, lon))
        alt = r.get(col["alt"], "") or ""
        pts = r.get(col["points"], "") or ""
        flags = park_type(r.get(col["type"], ""), name) << 4
        vt = (r.get(col["valid_to"], "") or "").strip()
        if vt and parse_date(vt) < today:
            flags |= 1
        out.append(dict(ref=ref, name=name, lat=lat, lon=lon,
                        alt=int(round(float(alt))) if alt.strip() else 0,
                        points=int(float(pts)) if pts.strip() else 0,
                        flags=flags))
    return out


def write_bin(path, kind, items, date, tag):
    for it in items:
        it["mesh2"] = mesh2_code(it["lat"], it["lon"])
    items = sorted(items, key=lambda it: (it["mesh2"], it["ref"]))
    pool = bytearray()
    recs = []
    d = []
    for n, it in enumerate(items):
        nm = it["name"].encode("utf-8")
        en = it.get("name_en", "").encode("ascii")
        en_off = len(pool) + len(nm)
        if len(it["ref"].encode("ascii")) > 16:
            # struct's "16s" would cut it without a word; geotab.c reads 16 bytes
            raise ValueError("reference longer than 16 bytes: %r" % it["ref"])
        recs.append(REC.pack(it["ref"].encode("ascii").ljust(16, b"\0"),
                             it["mesh2"], round(it["lat"] * 1e6),
                             round(it["lon"] * 1e6), it["alt"], it["points"],
                             len(pool), len(nm), it["flags"],
                             it.get("zone_off", 0), it.get("zone_len", 0),
                             en_off, len(en), 0))
        pool += nm + en
        if d and d[-1][0] == it["mesh2"]:
            d[-1][2] += 1
        else:
            d.append([it["mesh2"], n, 1])
    recoff = 64
    diroff = recoff + REC.size * len(recs)
    auxoff = diroff + 12 * len(d)
    with open(path, "wb") as f:
        f.write(geofile.pack_header(kind, 0, len(recs), REC.size, recoff,
                                    len(pool), auxoff, len(d), diroff, date,
                                    tag))
        f.write(b"".join(recs))
        f.write(b"".join(struct.pack("<III", *e) for e in d))
        f.write(pool)


def write_txt(path, kindname, items, date):
    items = sorted(items, key=lambda it: it["ref"])
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("#IC7PT\t2\t%s\t%s\t%d\n" % (kindname, date, len(items)))
        for it in items:
            f.write("%s\t%d\t%d\t%d\t%d\t%d\t%s\t%s\n" % (
                it["ref"], round(it["lat"] * 1e6), round(it["lon"] * 1e6),
                it["alt"], it["points"], it["flags"], it["name"],
                it.get("name_en", "")))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kind", choices=("sota", "pota"), required=True)
    ap.add_argument("--in", dest="inp", required=True)
    ap.add_argument("--map", default="",
                    help="field=column,... e.g. ref=reference,lat=latitude")
    ap.add_argument("--skip-lines", type=int, default=0,
                    help="lines before the header (a title line, say)")
    ap.add_argument("--ref-pattern", help="keep only references matching")
    ap.add_argument("--tag", help="source tag in the header (ASCII, <=16)")
    ap.add_argument("--out", default=str(_W / "tables"))
    ap.add_argument("--date", default=datetime.date.today().strftime("%Y%m%d"))
    args = ap.parse_args()
    colmap = dict(kv.split("=", 1) for kv in args.map.split(",") if kv)
    today = datetime.datetime.strptime(args.date, "%Y%m%d").date()
    items = read_points(args.inp, colmap, args.skip_lines, today,
                        args.ref_pattern)
    kind = geofile.KIND_SOTA if args.kind == "sota" else geofile.KIND_POTA
    tag = args.tag or args.kind.upper()
    write_bin(os.path.join(args.out, args.kind + ".bin"), kind, items,
              args.date, tag)
    write_txt(os.path.join(args.out, args.kind + ".txt"), args.kind, items,
              args.date)
    print("%s: %d points -> %s.bin, %s.txt" % (args.kind, len(items),
                                               args.kind, args.kind))


if __name__ == "__main__":
    main()
