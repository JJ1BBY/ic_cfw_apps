/* SPDX-License-Identifier: MIT */
/* METEOR: SHOWERS.BIN ("MSH1", tools/meteor/showersbin.py has the format) and
 * the module's rules on it (the activity profile, the peaks in time order, the
 * outlook at a place), as tools/meteor/showersbin.py does them. */
#ifndef METEOR_MSH_H
#define METEOR_MSH_H
#include <stdint.h>

#define MSH_HEAD 52u
#define MSH_REC 32u
#define MSH_MAX 255u                        /* showers a file may hold */

enum { MSH_DAY = 1, MSH_STRENGTH = 2, MSH_R13 = 4, MSH_SOUTH = 8, MSH_G = 16 };

struct msh_file {
    const uint8_t *data;
    uint32_t len, n, zhr_per_flux;
    const uint8_t *recs, *pool;
    uint32_t pool_len;
    char date[9], tag[17];
};

struct msh_shower {
    uint32_t iau, flags;
    char code[4];
    const char *name;
    double peak, before, after, ra, dec, dra, ddec, a, b, c, lam0_off, flux, vg;
};

uint32_t msh_crc32(const uint8_t *p, uint32_t n);
/* 1 = the file is good (magic, version, sizes, CRC, names); 0 = BAD SHOWER DATA */
int msh_open(struct msh_file *f, const uint8_t *data, uint32_t len);
void msh_get(const struct msh_file *f, uint32_t i, struct msh_shower *s);

/* the rules (floating point: worker thread only) */
double msh_activity(const struct msh_shower *s, double lam);     /* 1 at the peak */
/* the ZHR-equivalent now (radar scale), or -1 when the strength is unknown */
double msh_zhr(const struct msh_shower *s, double lam, uint32_t zhr_per_flux);
void msh_radiant_at(const struct msh_shower *s, double lam, double *ra, double *dec);

struct msh_event { int32_t utc_min; uint16_t shower; };
/* every peak of the file's showers with t_from <= t < t_to, in time order;
 * returns how many (at most max) */
uint32_t msh_events(const struct msh_file *f, double t_from, double t_to, struct msh_event *out, uint32_t max);
/* the first event at or after utc_min (n - 1 if none) */
uint32_t msh_nearest_future(const struct msh_event *e, uint32_t n, int32_t utc_min);

struct msh_outlook { double alt, az, sun_alt, zhr, rate; char dn; };
void msh_outlook(const struct msh_shower *s, double t, double lat, double lon, uint32_t k, struct msh_outlook *o);
/* over the 24 hours centred on t, every step_min: the highest radiant
 * altitude, its time, the minutes above the horizon */
struct msh_best { double t, alt, rate; uint32_t minutes_up; };
void msh_best(const struct msh_shower *s, double t, double lat, double lon, uint32_t k, uint32_t step_min, struct msh_best *b);

#endif
