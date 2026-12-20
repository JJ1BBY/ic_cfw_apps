/* SPDX-License-Identifier: MIT */
/* The APRS information field (APRS Protocol Reference 1.0.1): positions
 * (ch. 6-8), compressed positions (ch. 9), Mic-E (ch. 10), objects and items
 * (ch. 11), weather (ch. 12, the main fields), messages (ch. 14) and status
 * (ch. 16). Anything else is kept as its raw text. Pure C, integers only. */
#ifndef APRS_PARSE_H
#define APRS_PARSE_H
#include <stdint.h>

enum {
    APRS_K_OTHER = 0,                        /* raw text only */
    APRS_K_POS,                              /* ! = / @ (also weather with a position) */
    APRS_K_MICE,                             /* ` ' 0x1c 0x1d */
    APRS_K_OBJECT,                           /* ; */
    APRS_K_ITEM,                             /* ) */
    APRS_K_MESSAGE,                          /* : (also ack, rej, bulletins) */
    APRS_K_STATUS,                           /* > */
    APRS_K_WX,                               /* _ (weather without a position) */
};

#define APRS_UNKNOWN (-32768)                /* course, speed, weather values not sent */
#define APRS_NO_ALT  (-2147483647 - 1)

struct aprs_info {
    uint8_t kind;                            /* APRS_K_* */
    uint8_t dti;                             /* the data type identifier (first character) */
    uint8_t has_pos;
    uint8_t compressed;
    uint8_t ambiguity;                       /* digits blanked (0..4) */
    uint8_t messaging;                       /* = and @: the station takes messages */
    uint8_t killed;                          /* object / item killed */
    uint8_t mice_msg;                        /* Mic-E: 0..6 standard M0..M6, 8..14 custom C0..C6,
                                              * 7 emergency, 15 unknown (mixed) */
    int32_t lat_e7, lon_e7;                  /* 1e-7 degrees, + = north / east */
    char sym_table, sym_code;
    int16_t course;                          /* degrees 1..360 (360 = north), APRS_UNKNOWN */
    int16_t speed_kn;                        /* knots, APRS_UNKNOWN */
    int32_t alt_m;                           /* metres, APRS_NO_ALT */
    int32_t range_km;                        /* compressed radio range or RNG, 0 = none */
    char name[10];                           /* object / item name, or message addressee (spaces cut) */
    char msg_id[6];                          /* message number after {, or of ack / rej */
    uint8_t msg_ack;                         /* 1 = ack, 2 = rej */
    char grid[7];                            /* status with a locator */
    char time[9];                            /* the timestamp as sent (DHM / HMS / MDHM), or "" */
    /* weather: wind direction (deg), wind and gust (mph), temperature (F),
     * rain last hour (1/100 inch), humidity (%), pressure (1/10 hPa) */
    int16_t wx_dir, wx_wind, wx_gust, wx_temp, wx_rain1h, wx_hum;
    int32_t wx_press;
    uint8_t has_wx;
    uint8_t non_ascii;                       /* bytes outside 0x20..0x7E in the text part */
    /* the free text (comment, status, message text, Mic-E status) in the information field */
    uint16_t text_at, text_len;
};

/* dest6: the destination's 6 characters (Mic-E carries the latitude there).
 * Always fills *o (APRS_K_OTHER and the whole field as text when nothing fits).
 * Returns o->kind. */
int aprs_parse(const char *dest6, const uint8_t *info, uint32_t n, struct aprs_info *o);

/* helpers, also for the tests */
/* round(mul * base^n) for a base in 1..2 given as base * 2^30 (1.08, 1.002);
 * 0x7FFFFFFF when it does not fit */
#define APRS_Q30_1_08  1159641170u
#define APRS_Q30_1_002 1075889308u           /* round(1.002 * 2^30) */
uint32_t aprs_pow(uint32_t base_q30, uint32_t n, uint32_t mul);

#endif
