# SPDX-License-Identifier: MIT
"""Reading OpenStreetMap data for the map: OSM XML (.osm, as Overpass gives it). Only what the
map uses is kept: node positions, ways with their tags and node ids, and tagged nodes.
(.osm.pbf: tools/aprsmap/pbf.py.)"""
from __future__ import annotations

import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class Data:
    nodes: dict[int, tuple[float, float]] = field(default_factory=dict)       # id -> (lat, lon)
    ways: list[tuple[dict[str, str], list[int]]] = field(default_factory=list)
    points: list[tuple[float, float, dict[str, str]]] = field(default_factory=list)   # tagged nodes
    date: str = ""                                                            # yyyymmdd of the data


def read_xml(path: Path) -> Data:
    d = Data()
    for _, el in ET.iterparse(str(path), events=("end",)):
        tag = el.tag
        if tag == "node":
            lat, lon = float(el.get("lat")), float(el.get("lon"))
            d.nodes[int(el.get("id"))] = (lat, lon)
            tags = {t.get("k"): t.get("v") for t in el.findall("tag")}
            if tags:
                d.points.append((lat, lon, tags))
            el.clear()
        elif tag == "way":
            tags = {t.get("k"): t.get("v") for t in el.findall("tag")}
            refs = [int(n.get("ref")) for n in el.findall("nd")]
            d.ways.append((tags, refs))
            el.clear()
        elif tag == "meta" and el.get("osm_base"):
            d.date = el.get("osm_base")[:10].replace("-", "")
    return d


def read(path: Path, bbox=None) -> Data:
    """.osm (XML) or .osm.pbf (pyosmium: only what reaches bbox, S, W, N, E)."""
    path = Path(path)
    if path.name.lower().endswith(".pbf"):
        from . import pbf
        return pbf.read(path, bbox)
    return read_xml(path)
