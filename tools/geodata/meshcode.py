"""JIS X 0410 regional mesh codes, the cell grid used by the tables, and
Maidenhead grid locators. Standard library only.

Cell grid of depth D (used by the quadtree tables):
  row Y = floor(lat * 120 * 2**D), column X = floor((lon - 100) * 80 * 2**D)
  so a 3rd-order mesh (30" x 45") is a 2**D x 2**D block of cells.
Integer arithmetic on 1e-7 degree values avoids rounding surprises; the
functions below use exact fractions for the same reason.
"""
from fractions import Fraction


def _frac(v):
    return v if isinstance(v, Fraction) else Fraction(str(v))


def cell(lat, lon, depth):
    """Return (Y, X) cell indices of the depth-`depth` grid."""
    la = _frac(lat)
    lo = _frac(lon)
    return (int((la * 120 * (1 << depth)) // 1),
            int(((lo - 100) * 80 * (1 << depth)) // 1))


def mesh3_of_cell(Y, X, depth):
    """3rd-order mesh code (int, 8 digits) and sub-cell (sy, sx) of a cell."""
    a = Y >> depth            # 3rd mesh row  (lat * 120)
    b = X >> depth            # 3rd mesh col  ((lon-100) * 80)
    m = (1 << depth) - 1
    return mesh3_code(a, b), (Y & m, X & m)


def mesh3_code(a, b):
    """3rd mesh code from 3rd-mesh row a = floor(lat*120), col b = floor((lon-100)*80)."""
    p, ra = divmod(a, 80)
    q, r = divmod(ra, 10)
    u, rb = divmod(b, 80)
    v, w = divmod(rb, 10)
    return ((p * 100 + u) * 100 + q * 10 + v) * 100 + r * 10 + w


def mesh3_rowcol(code):
    """Inverse of mesh3_code."""
    p = code // 1000000
    u = code // 10000 % 100
    q = code // 1000 % 10
    v = code // 100 % 10
    r = code // 10 % 10
    w = code % 10
    return p * 80 + q * 10 + r, u * 80 + v * 10 + w


def mesh1_code(lat, lon):
    la = _frac(lat)
    lo = _frac(lon)
    return int((la * 3 / 2) // 1) * 100 + int((lo - 100) // 1)


def mesh2_code(lat, lon):
    """2nd-order mesh (about 10 km) code, 6 digits."""
    la = _frac(lat)
    lo = _frac(lon)
    a = int((la * 12) // 1)
    b = int(((lo - 100) * 8) // 1)
    return mesh2_from_rowcol(a, b)


def mesh2_from_rowcol(a, b):
    p, q = divmod(a, 8)
    u, v = divmod(b, 8)
    return (p * 100 + u) * 100 + q * 10 + v


def mesh2_rowcol(code):
    p = code // 10000
    u = code // 100 % 100
    q = code // 10 % 10
    v = code % 10
    return p * 8 + q, u * 8 + v


def mesh3_of(lat, lon):
    Y, X = cell(lat, lon, 0)
    return mesh3_code(Y, X)


def locator(lat, lon, chars=6):
    """Maidenhead locator (6 or 8 characters)."""
    la = _frac(lat) + 90
    lo = _frac(lon) + 180
    s = ""
    a = int(lo // 20); b = int(la // 10)
    s += chr(65 + a) + chr(65 + b)
    lo -= a * 20; la -= b * 10
    a = int(lo // 2); b = int(la // 1)
    s += str(a) + str(b)
    lo -= a * 2; la -= b
    a = int(lo * 12 // 1); b = int(la * 24 // 1)
    s += chr(97 + a) + chr(97 + b)
    if chars >= 8:
        lo -= Fraction(a, 12); la -= Fraction(b, 24)
        a = int(lo * 120 // 1); b = int(la * 240 // 1)
        s += str(a) + str(b)
    return s
