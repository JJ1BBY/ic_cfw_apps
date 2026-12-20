/* SPDX-License-Identifier: MIT */
/* APRS PLUS A2: the receiver's own speed and course for SmartBeaconing, from the hook
 * gps.nmea (the resident part) through the RMC reader (aprs_nmea.c).
 * The hook runs in the firmware's GPS thread: copy and return. The latest RMC is handed to
 * ui.tick with a sequence number (odd while it is being written). */
#include <stdint.h>
#include "aprs_nmea.h"
#include "../../aprs/src/aprs_send.h"

static struct aprs_nmea nm;
volatile uint32_t aprs_gps_seq;              /* RMC taken, x 2 (odd: being written) */
volatile uint32_t aprs_gps_lines, aprs_gps_bad, aprs_gps_too_fast;
static volatile uint32_t g_valid, g_speed_ok, g_kmh10, g_course_ok, g_course10;

void on_nmea(const char *bytes, uint32_t n)
{
    const uint32_t before = nm.rmc;
    aprs_nmea_feed(&nm, bytes, n);
    if (nm.rmc != before) {
        aprs_gps_seq++;
        g_valid = nm.valid;
        g_speed_ok = nm.speed_ok;
        g_kmh10 = nm.kmh10;
        g_course_ok = nm.course_ok;
        g_course10 = nm.course10;
        aprs_gps_seq++;
    }
    aprs_gps_lines = nm.lines;
    aprs_gps_bad = nm.bad;
    aprs_gps_too_fast = nm.too_fast;
}

uint32_t aprs_gps_read(struct gps_rx *g)
{
    for (int tries = 0; tries < 4; tries++) {
        const uint32_t s = aprs_gps_seq;
        if (s & 1u)
            continue;
        g->valid = g_valid;
        g->speed_ok = g_speed_ok;
        g->kmh10 = g_kmh10;
        g->course_ok = g_course_ok;
        g->course10 = g_course10;
        if (aprs_gps_seq == s) {
            g->seq = s;
            return 1;
        }
    }
    return 0;
}
