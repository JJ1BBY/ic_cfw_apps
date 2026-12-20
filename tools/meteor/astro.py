# SPDX-License-Identifier: MIT
"""The sky calculations of the METEOR module, in Python.

Only general, published formulas of spherical astronomy (the low-precision Sun and
sidereal time of the kind in J. Meeus, "Astronomical Algorithms"); no library.
The module will do the same in C with floats; the PC tests compare the two.

Times are UTC as a Julian date (jd()). Angles are degrees.

- solar_longitude(jd): the Sun's ecliptic longitude, J2000 equinox, as meteor
  shower lists give it (IAU MDC, IMO). Accuracy about 0.01 degree (15 minutes).
- time_of_longitude(lam, jd_near): the UTC (jd) when the Sun reaches lam, the
  nearest to jd_near.
- radiant_altaz(ra, dec, jd, lat, lon): altitude and azimuth (from north,
  through east) of a J2000 position, precessed to the date (first-order).
- sun_altaz(jd, lat, lon)."""
from __future__ import annotations

import math
from datetime import datetime, timedelta, timezone

D2R = math.pi / 180.0
J2000 = 2451545.0
DEG_PER_DAY = 360.0 / 365.242189  # the Sun's mean motion in longitude


def jd(t: datetime) -> float:
    """Julian date of an aware datetime (or a naive one taken as UTC)."""
    if t.tzinfo is None:
        t = t.replace(tzinfo=timezone.utc)
    t = t.astimezone(timezone.utc)
    epoch = datetime(2000, 1, 1, 12, tzinfo=timezone.utc)
    return J2000 + (t - epoch).total_seconds() / 86400.0


def datetime_of(j: float) -> datetime:
    epoch = datetime(2000, 1, 1, 12, tzinfo=timezone.utc)
    return epoch + timedelta(days=j - J2000)


def _norm(a: float) -> float:
    return a % 360.0


def _sun_true_longitude_of_date(j: float) -> float:
    t = (j - J2000) / 36525.0
    l0 = 280.46646 + 36000.76983 * t + 0.0003032 * t * t
    m = (357.52911 + 35999.05029 * t - 0.0001537 * t * t) * D2R
    c = ((1.914602 - 0.004817 * t - 0.000014 * t * t) * math.sin(m)
         + (0.019993 - 0.000101 * t) * math.sin(2 * m)
         + 0.000289 * math.sin(3 * m))
    return l0 + c


def solar_longitude(j: float) -> float:
    """Geometric longitude, mean equinox J2000 (precession of 1.3970 deg/century
    taken back off the longitude of date)."""
    t = (j - J2000) / 36525.0
    return _norm(_sun_true_longitude_of_date(j) - 1.3970 * t)


def time_of_longitude(lam: float, j_near: float) -> float:
    """The jd nearest to j_near (within half a year) when solar_longitude is lam."""
    d = ((lam - solar_longitude(j_near) + 180.0) % 360.0) - 180.0
    j = j_near + d / DEG_PER_DAY
    for _ in range(6):
        d = ((lam - solar_longitude(j) + 180.0) % 360.0) - 180.0
        j += d / DEG_PER_DAY
        if abs(d) < 1e-7:
            break
    return j


def obliquity(j: float) -> float:
    t = (j - J2000) / 36525.0
    return 23.439291 - 0.0130042 * t


def gmst(j: float) -> float:
    """Greenwich mean sidereal time, degrees."""
    t = (j - J2000) / 36525.0
    return _norm(280.46061837 + 360.98564736629 * (j - J2000)
                 + 0.000387933 * t * t - t * t * t / 38710000.0)


def precess_from_j2000(ra: float, dec: float, j: float) -> tuple[float, float]:
    """First-order precession (annual rates m = 3.075 s, n = 1.336 s): enough for
    a meteor radiant (its own size is a degree or more)."""
    years = (j - J2000) / 365.25
    dra_s = (3.075 + 1.336 * math.sin(ra * D2R) * math.tan(max(-89.9, min(89.9, dec)) * D2R)) * years
    ddec_as = 20.04 * math.cos(ra * D2R) * years
    return _norm(ra + dra_s * 15.0 / 3600.0), dec + ddec_as / 3600.0


def altaz(ra: float, dec: float, j: float, lat: float, lon: float) -> tuple[float, float]:
    """Altitude and azimuth (0 = north, 90 = east) of an equatorial position of date."""
    h = (gmst(j) + lon - ra) * D2R
    la, de = lat * D2R, dec * D2R
    sin_alt = math.sin(la) * math.sin(de) + math.cos(la) * math.cos(de) * math.cos(h)
    alt = math.asin(max(-1.0, min(1.0, sin_alt)))
    az = math.atan2(-math.cos(de) * math.sin(h),
                    math.sin(de) * math.cos(la) - math.cos(de) * math.sin(la) * math.cos(h))
    return alt / D2R, _norm(az / D2R)


def radiant_altaz(ra: float, dec: float, j: float, lat: float, lon: float) -> tuple[float, float]:
    r, d = precess_from_j2000(ra, dec, j)
    return altaz(r, d, j, lat, lon)


def sun_radec(j: float) -> tuple[float, float]:
    """Apparent-enough Sun position of date (no nutation, no aberration)."""
    lam = _sun_true_longitude_of_date(j) * D2R
    eps = obliquity(j) * D2R
    ra = math.atan2(math.cos(eps) * math.sin(lam), math.cos(lam))
    dec = math.asin(math.sin(eps) * math.sin(lam))
    return _norm(ra / D2R), dec / D2R


def sun_altaz(j: float, lat: float, lon: float) -> tuple[float, float]:
    ra, dec = sun_radec(j)
    return altaz(ra, dec, j, lat, lon)


def day_or_night(sun_alt: float) -> str:
    """'D' Sun up, 'T' twilight (down to -18 degrees), 'N' night."""
    if sun_alt > -0.833:
        return "D"
    return "T" if sun_alt > -18.0 else "N"
