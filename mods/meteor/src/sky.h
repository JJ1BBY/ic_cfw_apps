/* SPDX-License-Identifier: MIT */
/* METEOR: the sky calculations (the same formulas, in the same order, as
 * tools/meteor/astro.py; tests/test_meteor_c.py compares the two on the PC).
 * Times: days from 2000-01-01 12:00 UTC (J2000.0) as a double ("t"); angles in
 * degrees. Worker thread only (floating point). */
#ifndef METEOR_SKY_H
#define METEOR_SKY_H
#include <stdint.h>

#define SKY_DEG_PER_DAY (360.0 / 365.242189)

double sky_norm(double a);                          /* 0 <= a < 360 */
double sky_solar_longitude(double t);               /* J2000 equinox */
double sky_time_of_longitude(double lam, double t_near);
double sky_gmst(double t);
void sky_precess(double ra, double dec, double t, double *ra_out, double *dec_out);
void sky_altaz(double ra, double dec, double t, double lat, double lon, double *alt, double *az);
void sky_radiant_altaz(double ra, double dec, double t, double lat, double lon, double *alt, double *az);
void sky_sun_altaz(double t, double lat, double lon, double *alt, double *az);
/* 'D' Sun up, 'T' twilight, 'N' night */
char sky_day_night(double sun_alt);

/* civil dates: minutes from 2000-01-01 00:00 (any time zone) <-> fields */
struct sky_date { int32_t year; uint8_t month, day, hour, min; };
int32_t sky_minutes(int32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t min);
void sky_date_of(int32_t minutes, struct sky_date *d);
double sky_t_of_minutes(int32_t utc_minutes);       /* -> t */
int32_t sky_minutes_of_t(double t);                 /* rounded to the minute */

#endif
