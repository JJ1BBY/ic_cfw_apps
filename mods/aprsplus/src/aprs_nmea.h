/* SPDX-License-Identifier: MIT */
/* APRS PLUS A2: the receiver's own speed and course, read from the GPS
 * sentences (NMEA 0183 RMC) as the firmware passes them on. Plain C, no SDK; the one way in
 * is aprs_nmea_feed(bytes, count), so whatever form the resident's hook takes (being made by
 * the "DAT 基本ツール" session) only a call to it is needed.
 *
 * The sentence form: the gpsd project's public description "NMEA Revealed"
 * (https://gpsd.gitlab.io/gpsd/NMEA.html):
 *   $ttRMC,time,status,lat,N/S,lon,E/W,speed (knots),course (degrees true),date,var,E/W[,mode[,nav]]*hh CR LF
 *   status A valid, V warning; mode (NMEA 2.3) N = not valid; empty fields = no data;
 *   the checksum: XOR of the characters between '$' and '*', two hex digits. */
#ifndef APRS_NMEA_H
#define APRS_NMEA_H
#include <stdint.h>

#define APRS_NMEA_LINE 100u                   /* the standard says 82 with $ and CR LF; vendors go over */
#define APRS_NMEA_MAX_KMH10 3000u             /* faster than 300 km/h: a bad value (taken as no speed) */

struct aprs_nmea {
    char line[APRS_NMEA_LINE];
    uint32_t n, skip;                         /* the line so far; 1: thrown away until the next '$' */
    uint32_t lines, bad, rmc, too_fast;       /* whole sentences, thrown away, RMC taken, speeds over the limit */
    /* the latest RMC */
    uint32_t valid;                           /* status A and the mode (if given) not N */
    uint32_t speed_ok, kmh10;                 /* 0.1 km/h (from knots, to the nearest) */
    uint32_t course_ok, course10;             /* 0.1 degree, 0..3599 */
};

/* the next bytes of the stream, in pieces of any length */
void aprs_nmea_feed(struct aprs_nmea *p, const char *bytes, uint32_t count);

#endif
