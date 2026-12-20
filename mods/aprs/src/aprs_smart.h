/* SPDX-License-Identifier: MIT */
/* APRS PLUS A2: beacons by speed and turns (SmartBeaconing), plain C,
 * no SDK; the code is mods/aprsplus/src/aprs_smart.c. Only the header is here, for the send
 * engine shared with APRS RX (compiled in only with the setting "beacon").
 *
 * The rule is the one published for SmartBeaconing (created by Steve Bragg; the pseudocode
 * as reproduced by N2IXD, https://www.qsl.net/n2ixd/digitraker/smartbeaconing.htm):
 *   speed < slow_speed:  rate = slow_rate
 *   else:                turn_threshold = min_turn_angle + turn_slope / speed
 *                        heading change since the beacon > turn_threshold and
 *                        seconds since the beacon > min_turn_time: a beacon now (corner pegging)
 *                        speed > fast_speed: rate = fast_rate, else rate = fast_rate * fast_speed / speed
 *   a beacon when the seconds since the last one > rate, or a corner.
 * Speed and course: the SDK's GPS gives positions only, so they are made here from two
 * positions SPAN seconds apart (our own choice). */
#ifndef APRS_SMART_H
#define APRS_SMART_H
#include <stdint.h>

#define APRS_MOTION_N 16u                     /* positions kept, one a second */
#define APRS_MOTION_SPAN 5u                   /* s: speed over this (and the course, at least) */
#define APRS_COURSE_MM 25000u                 /* the course only from positions this far apart (25 m):
                                               * nearer, a few metres of GPS jitter turn it at random */
#define APRS_MOTION_JUMP 3000u                /* 0.1 km/h: faster between two seconds is a bad fix */

struct aprs_motion {
    uint32_t n, head;
    uint32_t t[APRS_MOTION_N];               /* seconds */
    int32_t la[APRS_MOTION_N], lo[APRS_MOTION_N];   /* 1e-7 degrees */
    uint32_t ok;                             /* speed and course known */
    uint32_t kmh10;                          /* 0.1 km/h */
    uint32_t course;                         /* degrees, 0..359 (0 north, 90 east) */
    uint32_t course_ok;                      /* the course is known (25 m apart within 15 s) */
    uint32_t jumps;                          /* bad fixes thrown away */
};

/* a GPS position at second t; valid 0: no fix (speed and course become unknown) */
void aprs_motion_add(struct aprs_motion *m, uint32_t t, int32_t lat_e7, int32_t lon_e7, uint32_t valid);

struct aprs_smart_cfg {
    uint32_t slow_kmh, fast_kmh;             /* km/h */
    uint32_t slow_s, fast_s;                 /* s: the rates (intervals) */
    uint32_t angle;                          /* degrees: min_turn_angle */
    uint32_t slope;                          /* degrees x km/h: turn_slope */
    uint32_t turn_s;                         /* s: min_turn_time */
};

/* the interval (s) for this motion (unknown motion: as stopped) */
uint32_t aprs_smart_rate(const struct aprs_smart_cfg *c, const struct aprs_motion *m);
/* 1: a corner. *course_at: the course "at the beacon": set it to 360 when a beacon goes; it is then
 * taken from the positions after the beacon only (SPAN seconds on, or moving off after a stop).
 * The course is over SPAN seconds, so at the beacon it may still be half way round a corner
 * (our choice) */
uint32_t aprs_smart_turn(const struct aprs_smart_cfg *c, const struct aprs_motion *m, uint32_t *course_at,
                         uint32_t secs_since);
/* the smaller angle between two courses, 0..180 */
uint32_t aprs_course_diff(uint32_t a, uint32_t b);

#endif
