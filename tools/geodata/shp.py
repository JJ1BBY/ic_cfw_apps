"""Minimal ESRI Shapefile (.shp) polygon reader.

Only shape type 5 (Polygon) and 0 (Null) are handled; that is all the
boundary files used here contain. Coordinates are returned as given
(longitude = x, latitude = y, degrees).
"""
import struct

import numpy as np


class Polygon:
    __slots__ = ("bbox", "parts")

    def __init__(self, bbox, parts):
        self.bbox = bbox          # (xmin, ymin, xmax, ymax)
        self.parts = parts        # list of (n, 2) float64 arrays (rings)


def read_shp(path):
    """Return a list with one Polygon (or None for a null shape) per record."""
    with open(path, "rb") as f:
        data = f.read()
    code, = struct.unpack(">i", data[0:4])
    if code != 9994:
        raise ValueError("not a shapefile: %s" % path)
    out = []
    off = 100
    end = len(data)
    while off < end:
        _recno, clen = struct.unpack(">ii", data[off:off + 8])
        body = off + 8
        stype, = struct.unpack("<i", data[body:body + 4])
        if stype == 0:
            out.append(None)
        elif stype == 5:
            xmin, ymin, xmax, ymax, nparts, npoints = struct.unpack(
                "<4dii", data[body + 4:body + 44])
            pidx = np.frombuffer(data, dtype="<i4", count=nparts,
                                 offset=body + 44)
            pts = np.frombuffer(data, dtype="<f8", count=npoints * 2,
                                offset=body + 44 + 4 * nparts).reshape(-1, 2)
            bounds = list(pidx) + [npoints]
            parts = [pts[bounds[i]:bounds[i + 1]] for i in range(nparts)]
            out.append(Polygon((xmin, ymin, xmax, ymax), parts))
        else:
            raise ValueError("unsupported shape type %d" % stype)
        off = body + clen * 2
    return out


def point_in_polygon(poly, x, y):
    """Even-odd test over all rings (holes included). Pure Python."""
    xmin, ymin, xmax, ymax = poly.bbox
    if not (xmin <= x <= xmax and ymin <= y <= ymax):
        return False
    inside = False
    for ring in poly.parts:
        xs = ring[:, 0]
        ys = ring[:, 1]
        y0 = ys[:-1]
        y1 = ys[1:]
        x0 = xs[:-1]
        x1 = xs[1:]
        crosses = (y0 <= y) != (y1 <= y)
        if not crosses.any():
            continue
        xi = x0[crosses] + (y - y0[crosses]) * (x1[crosses] - x0[crosses]) / (
            y1[crosses] - y0[crosses])
        if int((xi > x).sum()) & 1:
            inside = not inside
    return inside
