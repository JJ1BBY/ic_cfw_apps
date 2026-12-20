"""Render a sample location screen (ASCII only, red and white on black, in
the 480 x 272 proportion of the IC-705 display) from the tables.

This is a design sample drawn from real table lookups; it is NOT a capture
of the radio or the emulator. Standard library only.

  python -I render_screen.py --lat 35.9724 --lon 138.3588 --out screen.svg
"""
import argparse
import os
import sys
import textwrap

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
_W = __import__("pathlib").Path(__file__).resolve().parents[2] / "work" / "geodata"   # the sources you downloaded, and the tables
from lookup import GeoTables  # noqa: E402
from meshcode import locator  # noqa: E402

RED = "#ff3b30"
WHITE = "#ffffff"


def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")


def build_lines(g, lat, lon):
    """Return a list of (left, right, colour) rows."""
    q = g.query(lat, lon)
    m = q["muni"]
    t = q["town"]
    rows = []
    ns = "N" if lat >= 0 else "S"
    ew = "E" if lon >= 0 else "W"
    rows.append(("%.5f%s %.5f%s" % (abs(lat), ns, abs(lon), ew),
                 locator(lat, lon), WHITE, RED))
    if m:
        city = m["jcc_en"] or m["jcg_en"] or m["city"]
        place = m["pref_en"] + "  " + city
        if m["ward_en"]:
            place += " " + m["ward_en"]
        jcc = ("JCC " + (m["ward"] or m["jcc"])) if m["jcc"] else ""
        rows.append((place, jcc, WHITE, RED))
        sub = "CODE %05d" % m["code"]
        if m["jcg"]:
            sub += "  JCG " + m["jcg"]
        if t and t["name_en"] and not q.get("town_other_muni"):
            sub = t["name_en"] + ("~" if t["en_flags"] & 1 else "") + "  " + sub
        rows.append((sub, "", WHITE, WHITE))
    else:
        rows.append(("(no municipality: sea or outside Japan)", "", WHITE, WHITE))
    rows.append(None)
    # SOTA
    hit = {h["ref"] for h in q.get("sota_zone_hit", [])}
    zone = "ZONE: EST. IN" if hit else "ZONE: EST. NONE"
    rows.append(("SOTA", zone, RED, RED))
    near = q.get("sota_near", [])
    shown = [p for p in near if p["ref"] in hit] + \
        [p for p in near if p["ref"] not in hit]
    for i, p in enumerate(shown[:3]):
        mark = "*" if p["ref"] in hit else " "
        name = "%s %s %s" % (mark, p["ref"], p["name_en"])
        right = ("%dm %dpt" % (p["alt"], p["points"])
                 if p["dist_m"] < 1 else "%.1fkm %ddeg" % (p["dist_m"] / 1000, round(p["bearing"]) % 360))
        rows.append((name, right, WHITE, WHITE))
    rows.append(None)
    # POTA
    hit = {h["ref"] for h in q.get("pota_zone_hit", [])}
    zone = "ZONE: CAND. HIT" if hit else "ZONE: CAND. NONE"
    rows.append(("POTA", zone, RED, RED))
    near = q.get("pota_near", [])
    shown = [p for p in near if p["ref"] in hit] + \
        [p for p in near if p["ref"] not in hit]
    for p in shown[:2]:
        mark = "*" if p["ref"] in hit else " "
        right = "%.1fkm %ddeg" % (p["dist_m"] / 1000, round(p["bearing"]) % 360)
        lines = textwrap.wrap("%s %s" % (p["ref"], p["name_en"]), 30)[:2]
        for j, ln in enumerate(lines):
            first = j == 0
            rows.append(((mark if first else " ") + " " + ln,
                         right if j == len(lines) - 1 else "", WHITE, WHITE))
    return rows


def render(rows):
    W, H = 680, 420
    x0, x1 = 64, 616
    y = 62
    out = []
    for r in rows:
        if r is None:
            out.append('<line x1="62" y1="%d" x2="618" y2="%d" stroke="%s" '
                       'stroke-width="0.8"/>' % (y - 14, y - 14, RED))
            y += 8
            continue
        left, right, lc, rc = r
        out.append('<text x="%d" y="%d" fill="%s" font-size="14" '
                   'font-family="Consolas, Menlo, monospace" '
                   'xml:space="preserve">%s</text>' % (x0, y, lc, esc(left)))
        if right:
            out.append('<text x="%d" y="%d" fill="%s" font-size="14" '
                       'font-family="Consolas, Menlo, monospace" '
                       'text-anchor="end">%s</text>' % (x1, y, rc, esc(right)))
        y += 21
    foot = [
        ("ZONES ARE ESTIMATES/CANDIDATES, NOT OFFICIAL", RED),
        ("DIST/BRG TO REF POINT   * IN ZONE   ~ APPROX TOWN", WHITE)]
    fy = 352
    for text, c in foot:
        out.append('<text x="%d" y="%d" fill="%s" font-size="12" '
                   'font-family="Consolas, Menlo, monospace">%s</text>' % (
                       x0, fy, c, esc(text)))
        fy += 18
    out.append('<text x="%d" y="372" fill="%s" font-size="12" text-anchor="end" '
               'font-family="Consolas, Menlo, monospace">EXIT</text>' % (x1, WHITE))
    if y > 340:
        raise SystemExit("too many rows for the screen (y=%d)" % y)
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
            'viewBox="0 0 %d %d"><rect width="%d" height="%d" fill="#ffffff"/>'
            '<rect x="30" y="20" width="620" height="380" rx="14" fill="#2a2a2a" '
            'stroke="#555"/><rect x="50" y="36" width="580" height="348" rx="4" '
            'fill="#000000"/>%s</svg>' % (W, H, W, H, W, H, "".join(out)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lat", type=float, required=True)
    ap.add_argument("--lon", type=float, required=True)
    ap.add_argument("--tables", default=str(_W / "tables"))
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    g = GeoTables(a.tables)
    svg = render(build_lines(g, a.lat, a.lon))
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(svg)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
