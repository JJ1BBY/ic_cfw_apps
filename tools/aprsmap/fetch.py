# SPDX-License-Identifier: MIT
"""One Overpass API query for the map's data of a small area (a city, a prefecture's main
roads), saved as OSM XML for tools/aprsmap/build.py:

    python -m tools.aprsmap.fetch --bbox 35.900,138.050,36.060,138.400 -o chino.osm
    python -m tools.aprsmap.fetch --area 長野県 -o nagano.osm

The public Overpass servers are for one-off manual queries (about 10,000 a day and 1 GB a day
in all; https://dev.overpass-api.de/overpass-doc/en/preface/commons.html): run this by hand,
once per area, never in a loop. Large regions: download a region's .osm.pbf instead
(tools/aprsmap/README.md). The data is OpenStreetMap's, ODbL 1.0."""
from __future__ import annotations

import argparse
import sys
import urllib.parse
import urllib.request
from pathlib import Path

URL = "https://overpass-api.de/api/interpreter"
AGENT = "ic_cfw_apps-aprsmap/0.1"

SELECT = """( way[highway~"^(motorway|trunk|primary|secondary|tertiary)(_link)?$"]{f};
  way[railway~"^(rail|subway|light_rail|monorail)$"]{f};
  way[natural=water]{f}; way[waterway~"^(river|canal|riverbank)$"]{f}; way[natural=coastline]{f};
  node[place~"^(city|town|village|suburb|quarter|neighbourhood|hamlet)$"]{f};
  node[railway=station][name]{f}; );
(._;>;); out body qt;"""


def query(bbox: str | None, area: str | None, timeout: int = 300) -> str:
    """The Overpass QL text: everything the map uses, in a box or in a named administrative area."""
    if area:
        name = area.replace('"', "")
        return (f'[out:xml][timeout:{timeout}];\narea["name"="{name}"]["boundary"="administrative"]->.a;\n'
                + SELECT.format(f="(area.a)"))
    s, w, n, e = (float(v) for v in bbox.split(","))
    if not (s < n and w < e):
        raise SystemExit("--bbox S,W,N,E with S < N and W < E")
    return f"[out:xml][timeout:{timeout}][bbox:{s},{w},{n},{e}];\n" + SELECT.format(f="")


def main(argv=None) -> None:
    ap = argparse.ArgumentParser(description="one Overpass query for the APRS map's data")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--bbox", help="S,W,N,E in degrees")
    g.add_argument("--area", help='an administrative area by its OSM name, e.g. 長野県 or 茅野市')
    ap.add_argument("-o", "--out", type=Path, required=True)
    ap.add_argument("--print", action="store_true", help="only print the query (to paste into overpass-turbo.eu)")
    a = ap.parse_args(argv)
    q = query(a.bbox, a.area)
    if a.print:
        sys.stdout.buffer.write(q.encode("utf-8") + b"\n")       # UTF-8, as overpass-turbo takes it
        return
    print(f"asking {URL} once (this may take a few minutes)...", file=sys.stderr)
    req = urllib.request.Request(URL, data=urllib.parse.urlencode({"data": q}).encode(), headers={"User-Agent": AGENT})
    with urllib.request.urlopen(req, timeout=600) as r, open(a.out, "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
    n = a.out.stat().st_size
    head = a.out.read_bytes()[:400]
    if b"<osm" not in head:
        raise SystemExit(f"{a.out}: not OSM data (the server said: {head[:200]!r})")
    print(f"{a.out}: {n:,} B (OpenStreetMap data, ODbL)", file=sys.stderr)


if __name__ == "__main__":
    main()
