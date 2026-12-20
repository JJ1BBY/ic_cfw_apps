"""Reference lookup for the geodata tables (standard library only).

This is the PC-side model of what the radio-side module does: it reads the
files with seek/read only (no whole-file load), the same way a small device
would. See README.md in the output folder for the format.
"""
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import geofile  # noqa: E402
from meshcode import cell, mesh2_code, mesh2_rowcol, mesh2_from_rowcol  # noqa: E402

NODE_FLAG = 0x80000000


class _File:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.h = geofile.unpack_header(self.f.read(64))

    def read(self, off, n):
        self.f.seek(off)
        return self.f.read(n)

    def directory(self):
        h = self.h
        raw = self.read(h["diroff"], 12 * h["ndir"])
        return [struct.unpack_from("<III", raw, 12 * i) for i in range(h["ndir"])]


def _bsearch(read_key, lo, hi, key):
    """Index of key in [lo, hi) using read_key(i), or -1."""
    while lo < hi:
        mid = (lo + hi) // 2
        k = read_key(mid)
        if k < key:
            lo = mid + 1
        elif k > key:
            hi = mid
        else:
            return mid
    return -1


class QuadTreeFile(_File):
    def __init__(self, path):
        super().__init__(path)
        self.depth = self.h["depth"]
        self.dir = {k: (a, n) for k, a, n in self.directory()}

    def _rec(self, i):
        return struct.unpack("<II", self.read(self.h["recoff"] + 8 * i, 8))

    def lookup(self, lat, lon):
        """Return (value, level). value 0 = no data. level = depth of the leaf
        (depth == self.depth means the leaf is one finest cell)."""
        D = self.depth
        Y, X = cell(lat, lon, D)
        a = Y >> D
        b = X >> D
        p, ra = divmod(a, 80); q, r = divmod(ra, 10)
        u, rb = divmod(b, 80); v, w = divmod(rb, 10)
        m1 = p * 100 + u
        code = m1 * 10000 + (q * 10 + v) * 100 + r * 10 + w
        if m1 not in self.dir:
            return 0, 0
        first, count = self.dir[m1]
        i = _bsearch(lambda k: self._rec(k)[0], first, first + count, code)
        if i < 0:
            return 0, 0
        val = self._rec(i)[1]
        sy = Y & ((1 << D) - 1)
        sx = X & ((1 << D) - 1)
        level = 0
        while val & NODE_FLAG:
            n = val & ~NODE_FLAG
            bit = D - 1 - level
            child = ((sy >> bit) & 1) * 2 + ((sx >> bit) & 1)
            val, = struct.unpack("<I", self.read(
                self.h["auxoff"] + 16 * n + 4 * child, 4))
            level += 1
        return val, level


MUNI_REC = struct.Struct("<I8s8s8s4s12s24s36s24s36s24sI12s20s20s20s")


class MuniFile(_File):
    def get(self, code):
        h = self.h
        i = _bsearch(lambda k: struct.unpack(
            "<I", self.read(h["recoff"] + h["recsize"] * k, 4))[0],
            0, h["nrec"], code)
        if i < 0:
            return None
        t = MUNI_REC.unpack(self.read(h["recoff"] + h["recsize"] * i,
                                      h["recsize"]))
        s = geofile.getstr
        return dict(code=t[0], jcc=s(t[1]), ward=s(t[2]), jcg=s(t[3]),
                    hamlog=s(t[4]), pref=s(t[5]), gun=s(t[6]), city=s(t[7]),
                    wardname=s(t[8]), jcc_text=s(t[9]), jcg_text=s(t[10]),
                    flags=t[11], pref_en=s(t[12]), jcc_en=s(t[13]),
                    ward_en=s(t[14]), jcg_en=s(t[15]))


TOWN_REC = struct.Struct("<QIIiiIHHIHH")


class TownFile(_File):
    def get_index(self, i):
        h = self.h
        t = TOWN_REC.unpack(self.read(h["recoff"] + h["recsize"] * i,
                                      h["recsize"]))
        name = self.read(h["auxoff"] + t[5], t[6]).decode("utf-8")
        name_en = self.read(h["auxoff"] + t[8], t[9]).decode("ascii")
        return dict(key="%011d" % t[0], muni=t[1], city2020=t[2],
                    lat=t[3] / 1e6, lon=t[4] / 1e6, name=name,
                    name_en=name_en, en_flags=t[7])


POINT_REC = struct.Struct("<16sIiihHIHHIIIHH")


class PointFile(_File):
    """SOTA / POTA points, sorted by 2nd mesh, with a 2nd-mesh directory."""

    def __init__(self, path):
        super().__init__(path)
        self.dir = {k: (a, n) for k, a, n in self.directory()}

    def get_index(self, i):
        h = self.h
        t = POINT_REC.unpack(self.read(h["recoff"] + h["recsize"] * i,
                                       h["recsize"]))
        name = self.read(h["auxoff"] + t[6], t[7]).decode("utf-8")
        name_en = self.read(h["auxoff"] + t[11], t[12]).decode("ascii")
        return dict(ref=geofile.getstr(t[0]), mesh2=t[1], lat=t[2] / 1e6,
                    lon=t[3] / 1e6, alt=t[4], points=t[5], name=name,
                    flags=t[8], zone_off=t[9], zone_len=t[10],
                    mode=(t[8] >> 8) & 3, name_en=name_en)

    def near(self, lat, lon, radius_cells=2, k=5):
        """Nearest k points from the (2r+1)^2 2nd meshes around (lat, lon)."""
        a, b = mesh2_rowcol(mesh2_code(lat, lon))
        cands = []
        for da in range(-radius_cells, radius_cells + 1):
            for db in range(-radius_cells, radius_cells + 1):
                m = mesh2_from_rowcol(a + da, b + db)
                if m in self.dir:
                    first, count = self.dir[m]
                    for i in range(first, first + count):
                        pt = self.get_index(i)
                        d, az = distance_bearing(lat, lon, pt["lat"], pt["lon"])
                        pt["dist_m"] = d
                        pt["bearing"] = az
                        cands.append(pt)
        cands.sort(key=lambda p: p["dist_m"])
        return cands[:k]


class ZoneFile(_File):
    """sotazone.bin / potazone.bin: zones containing a position."""

    def __init__(self, path, points):
        super().__init__(path)
        self.points = points
        self.dir = {k: (a, n) for k, a, n in self.directory()}

    def containing(self, lat, lon):
        """Point records (dicts) whose stored zone contains (lat, lon)."""
        la = round(lat * 1e6); lo = round(lon * 1e6)
        m = mesh2_code(lat, lon)
        if m not in self.dir:
            return []
        first, count = self.dir[m]
        nums = struct.unpack("<%dI" % count, self.read(
            self.h["auxoff"] + 4 * first, 4 * count))
        hits = []
        for n in nums:
            pt = self.points.get_index(n)
            blob = self.read(pt["zone_off"], pt["zone_len"])
            a0, o0, a1, o1, nr = struct.unpack_from("<4iI", blob)
            if not (a0 <= la <= a1 and o0 <= lo <= o1):
                continue
            pos = 20
            inside = False
            for _ in range(nr):
                npts, = struct.unpack_from("<I", blob, pos)
                pos += 4
                v = struct.unpack_from("<%di" % (2 * npts), blob, pos)
                pos += 8 * npts
                for i in range(npts - 1):
                    y0, x0, y1, x1 = v[2 * i], v[2 * i + 1], v[2 * i + 2], v[2 * i + 3]
                    if (y0 <= la) != (y1 <= la):
                        xi = x0 + (la - y0) * (x1 - x0) / (y1 - y0)
                        if xi > lo:
                            inside = not inside
            if inside:
                hits.append(pt)
        return hits


def distance_bearing(lat1, lon1, lat2, lon2):
    """Great-circle distance (m, sphere R = 6371 km) and initial bearing (deg)."""
    R = 6371000.0
    p1 = math.radians(lat1); p2 = math.radians(lat2)
    dl = math.radians(lon2 - lon1)
    a = (math.sin((p2 - p1) / 2) ** 2 +
         math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2)
    d = 2 * R * math.asin(min(1.0, math.sqrt(a)))
    y = math.sin(dl) * math.cos(p2)
    x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)
    return d, (math.degrees(math.atan2(y, x)) + 360) % 360


def in_mesh_area(lat, lon):
    """The area the mesh codes cover (JIS X 0410: two digits each for
    latitude * 1.5 and longitude - 100): latitude 0 to under 66 2/3,
    longitude 100 to under 200. geotab.c has the same check."""
    return 0 <= lat * 3 < 200 and 100 <= lon < 200


class GeoTables:
    def __init__(self, folder):
        j = lambda n: os.path.join(folder, n)  # noqa: E731
        self.muniqt = QuadTreeFile(j("muniqt.bin"))
        self.muni = MuniFile(j("muni.bin"))
        self.townqt = QuadTreeFile(j("townqt.bin"))
        self.town = TownFile(j("town.bin"))
        self.sota = PointFile(j("sota.bin")) if os.path.exists(j("sota.bin")) else None
        self.pota = PointFile(j("pota.bin")) if os.path.exists(j("pota.bin")) else None
        self.sota_zone = (ZoneFile(j("sotazone.bin"), self.sota)
                          if self.sota and os.path.exists(j("sotazone.bin")) else None)
        self.pota_zone = (ZoneFile(j("potazone.bin"), self.pota)
                          if self.pota and os.path.exists(j("potazone.bin")) else None)

    def query(self, lat, lon):
        out = {}
        if not in_mesh_area(lat, lon):
            # no table has an answer there, and the mesh codes of such a
            # point wrap into Japan's (36N 40E gave a town of the Kanto plain)
            out.update(muni_code=0, muni_level=0, muni_edge=False, muni=None, town=None)
            if self.sota:
                out["sota_near"] = []
            if self.pota:
                out["pota_near"] = []
            if self.sota_zone:
                out["sota_zone_hit"] = []
            if self.pota_zone:
                out["pota_zone_hit"] = []
            return out
        code, lvl = self.muniqt.lookup(lat, lon)
        out["muni_code"] = code
        out["muni_level"] = lvl
        out["muni_edge"] = lvl == self.muniqt.depth
        out["muni"] = self.muni.get(code) if code else None
        tv, tl = self.townqt.lookup(lat, lon)
        out["town"] = self.town.get_index(tv - 1) if tv else None
        if out["town"] and code and out["town"]["muni"] != code:
            out["town_other_muni"] = True
        if self.sota:
            out["sota_near"] = self.sota.near(lat, lon)
        if self.pota:
            out["pota_near"] = self.pota.near(lat, lon)
        if self.sota_zone:
            out["sota_zone_hit"] = self.sota_zone.containing(lat, lon)
        if self.pota_zone:
            out["pota_zone_hit"] = self.pota_zone.containing(lat, lon)
        return out
