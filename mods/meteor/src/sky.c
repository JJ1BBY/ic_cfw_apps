/* SPDX-License-Identifier: MIT */
/* METEOR: the sky calculations. General published formulas of spherical
 * astronomy (the low-precision Sun and sidereal time as in J. Meeus,
 * "Astronomical Algorithms"); see tools/meteor/astro.py for the notes. */
#include <math.h>
#include "sky.h"

#define D2R (3.14159265358979323846 / 180.0)

double sky_norm(double a)
{
    a = fmod(a, 360.0);
    return a < 0.0 ? a + 360.0 : a;
}

static double sun_true_longitude_of_date(double t)
{
    const double c_ = t / 36525.0;
    const double l0 = 280.46646 + 36000.76983 * c_ + 0.0003032 * c_ * c_;
    const double m = (357.52911 + 35999.05029 * c_ - 0.0001537 * c_ * c_) * D2R;
    const double c = (1.914602 - 0.004817 * c_ - 0.000014 * c_ * c_) * sin(m)
                     + (0.019993 - 0.000101 * c_) * sin(2.0 * m)
                     + 0.000289 * sin(3.0 * m);
    return l0 + c;
}

double sky_solar_longitude(double t)
{
    return sky_norm(sun_true_longitude_of_date(t) - 1.3970 * (t / 36525.0));
}

static double wrap180(double d)
{
    return sky_norm(d + 180.0) - 180.0;
}

double sky_time_of_longitude(double lam, double t_near)
{
    double t = t_near + wrap180(lam - sky_solar_longitude(t_near)) / SKY_DEG_PER_DAY;
    for (int i = 0; i < 6; i++) {
        const double d = wrap180(lam - sky_solar_longitude(t));
        t += d / SKY_DEG_PER_DAY;
        if (fabs(d) < 1e-7)
            break;
    }
    return t;
}

double sky_gmst(double t)
{
    const double c = t / 36525.0;
    return sky_norm(280.46061837 + 360.98564736629 * t + 0.000387933 * c * c - c * c * c / 38710000.0);
}

void sky_precess(double ra, double dec, double t, double *ra_out, double *dec_out)
{
    const double years = t / 365.25;
    const double d = dec > 89.9 ? 89.9 : dec < -89.9 ? -89.9 : dec;
    const double dra_s = (3.075 + 1.336 * sin(ra * D2R) * tan(d * D2R)) * years;
    const double ddec_as = 20.04 * cos(ra * D2R) * years;
    *ra_out = sky_norm(ra + dra_s * 15.0 / 3600.0);
    *dec_out = dec + ddec_as / 3600.0;
}

void sky_altaz(double ra, double dec, double t, double lat, double lon, double *alt, double *az)
{
    const double h = (sky_gmst(t) + lon - ra) * D2R, la = lat * D2R, de = dec * D2R;
    double s = sin(la) * sin(de) + cos(la) * cos(de) * cos(h);
    s = s > 1.0 ? 1.0 : s < -1.0 ? -1.0 : s;
    *alt = asin(s) / D2R;
    *az = sky_norm(atan2(-cos(de) * sin(h), sin(de) * cos(la) - cos(de) * sin(la) * cos(h)) / D2R);
}

void sky_radiant_altaz(double ra, double dec, double t, double lat, double lon, double *alt, double *az)
{
    double r, d;
    sky_precess(ra, dec, t, &r, &d);
    sky_altaz(r, d, t, lat, lon, alt, az);
}

void sky_sun_altaz(double t, double lat, double lon, double *alt, double *az)
{
    const double lam = sun_true_longitude_of_date(t) * D2R;
    const double eps = (23.439291 - 0.0130042 * (t / 36525.0)) * D2R;
    const double ra = sky_norm(atan2(cos(eps) * sin(lam), cos(lam)) / D2R);
    const double dec = asin(sin(eps) * sin(lam)) / D2R;
    sky_altaz(ra, dec, t, lat, lon, alt, az);
}

char sky_day_night(double sun_alt)
{
    return sun_alt > -0.833 ? 'D' : sun_alt > -18.0 ? 'T' : 'N';
}

/* days from 2000-01-01 of a civil date, and back (the usual era-based
 * conversion of the proleptic Gregorian calendar) */
static int32_t days_of(int32_t y, uint32_t m, uint32_t d)
{
    y -= m <= 2u;
    const int32_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = (uint32_t)(y - era * 400);
    const uint32_t doy = (153u * (m + (m > 2u ? -3u : 9u)) + 2u) / 5u + d - 1u;
    const uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 730425;    /* 730425: 0000-03-01 .. 2000-01-01 */
}

int32_t sky_minutes(int32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t min)
{
    return days_of(year, month, day) * 1440 + (int32_t)(hour * 60u + min);
}

void sky_date_of(int32_t minutes, struct sky_date *o)
{
    int32_t days = minutes >= 0 ? minutes / 1440 : -((-minutes + 1439) / 1440);
    const int32_t rem = minutes - days * 1440;
    const int32_t z = days + 730425;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    const uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const uint32_t mp = (5u * doy + 2u) / 153u;
    const uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    const uint32_t m = mp < 10u ? mp + 3u : mp - 9u;
    o->year = (int32_t)yoe + era * 400 + (m <= 2u);
    o->month = (uint8_t)m;
    o->day = (uint8_t)d;
    o->hour = (uint8_t)(rem / 60);
    o->min = (uint8_t)(rem % 60);
}

double sky_t_of_minutes(int32_t utc_minutes)
{
    return (double)utc_minutes / 1440.0 - 0.5;
}

int32_t sky_minutes_of_t(double t)
{
    return (int32_t)floor((t + 0.5) * 1440.0 + 0.5);
}
