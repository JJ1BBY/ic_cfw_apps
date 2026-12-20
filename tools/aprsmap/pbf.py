# SPDX-License-Identifier: MIT
"""Reading a region's .osm.pbf (e.g. Geofabrik's) for the map, with pyosmium (BSD-2-Clause,
`pip install osmium`): only the ways and points the map uses, and only those that reach the
chosen box. Ways get their points' coordinates from libosmium's location index, so the whole
file is read once; a region of several hundred MB takes some minutes and memory in GB.

    python -m tools.aprsmap.build chubu-latest.osm.pbf --bbox 35.19,137.32,37.03,138.74 -o MAP.BIN

(build.py calls read() here for a name ending in .pbf.)"""
from __future__ import annotations

from pathlib import Path

from . import build as B
from . import osm


def read(path: Path, bbox: tuple[float, float, float, float] | None = None) -> osm.Data:
    try:
        import osmium
    except ImportError:
        raise SystemExit("reading .osm.pbf needs pyosmium: python -m pip install osmium")
    s, w, n, e = bbox if bbox else (-90.0, -180.0, 90.0, 180.0)
    d = osm.Data()
    nid = [1]

    def inside(lat: float, lon: float) -> bool:
        return s <= lat <= n and w <= lon <= e

    class Handler(osmium.SimpleHandler):
        def node(self, node):
            if not node.tags or B.point_class({t.k: t.v for t in node.tags}) is None:
                return
            lat, lon = node.location.lat, node.location.lon
            if inside(lat, lon):
                d.points.append((lat, lon, {t.k: t.v for t in node.tags}))

        def way(self, way):
            tags = {t.k: t.v for t in way.tags}
            if B.way_class(tags) is None:
                return
            pts = [(nd.location.lat, nd.location.lon) for nd in way.nodes if nd.location.valid()]
            if len(pts) < 2 or not any(inside(la, lo) for la, lo in pts):
                # a way that only crosses the box (no point in it) is kept when its bounds cover it
                if len(pts) < 2 or max(p[0] for p in pts) < s or min(p[0] for p in pts) > n \
                        or max(p[1] for p in pts) < w or min(p[1] for p in pts) > e:
                    return
            refs = []
            for p in pts:
                d.nodes[nid[0]] = p
                refs.append(nid[0])
                nid[0] += 1
            d.ways.append((tags, refs))

    h = Handler()
    h.apply_file(str(path), locations=True, idx="flex_mem")
    try:
        r = osmium.io.Reader(str(path), osmium.osm.osm_entity_bits.NOTHING)
        stamp = r.header().get("osmosis_replication_timestamp") or r.header().get("timestamp") or ""
        r.close()
        d.date = stamp[:10].replace("-", "")
    except Exception:
        d.date = ""
    return d
