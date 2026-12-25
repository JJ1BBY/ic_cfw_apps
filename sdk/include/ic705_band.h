/* The amateur bands' names (MIT, see sdk/LICENSE), for a log or a display. Header only: no SDK
 * function, no permission.
 *
 * These are ADIF band names with edges wide enough for every region. They only name the band a
 * frequency is in: nothing here says where a radio may transmit, and nothing may use it for that
 * (the radio's own judgement alone decides).
 *
 * The numbers are kept by modules (AICW TEST: one bit of a uint16_t each, 1..15): add a band at
 * the end only, never renumber. */
#ifndef IC705_BAND_H
#define IC705_BAND_H

#include <stdint.h>

#define IC_BANDS 14                      /* the highest number */

struct ic_band_row { uint32_t lo, hi; char name[5]; };

static inline const struct ic_band_row *ic_band_rows(void)
{
    static const struct ic_band_row rows[IC_BANDS] = {
        { 1800000u, 2000000u, "160m" }, { 3500000u, 4000000u, "80m" }, { 5000000u, 5500000u, "60m" },
        { 7000000u, 7300000u, "40m" }, { 10100000u, 10150000u, "30m" }, { 14000000u, 14350000u, "20m" },
        { 18068000u, 18168000u, "17m" }, { 21000000u, 21450000u, "15m" }, { 24890000u, 24990000u, "12m" },
        { 28000000u, 29700000u, "10m" }, { 50000000u, 54000000u, "6m" }, { 144000000u, 148000000u, "2m" },
        { 420000000u, 450000000u, "70cm" }, { 1240000000u, 1300000000u, "23cm" },
    };
    return rows;
}

/* the band's number, 1..IC_BANDS (both edges are inside); 0 = in none */
static inline int ic_band(uint32_t hz)
{
    const struct ic_band_row *r = ic_band_rows();
    for (int i = 0; i < IC_BANDS; i++)
        if (hz >= r[i].lo && hz <= r[i].hi)
            return i + 1;
    return 0;
}

/* "160m" .. "23cm"; "" for a number that is no band's */
static inline const char *ic_band_name(int band)
{
    return band >= 1 && band <= IC_BANDS ? ic_band_rows()[band - 1].name : "";
}

#endif
