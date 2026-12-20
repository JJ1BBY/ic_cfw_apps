/* SPDX-License-Identifier: MIT */
/* The stations heard: one entry a station, or a named
 * object / item, the newest first. Pure C (no SDK), tested on the PC. */
#ifndef APRS_TAB_H
#define APRS_TAB_H
#include <stdint.h>
#include "aprs_ax25.h"
#include "aprs_parse.h"

#define TAB_MAX 64u                         /* entries; the oldest goes when full */
#define TAB_TEXT 68u                        /* the free text kept (a message is 67 at most) */
#define TAB_RAW 240u                        /* the text line kept for DETAIL (cut, with "...") */
#define TAB_TRACK 16u                       /* positions kept a station (the newest last) */
#define TAB_TRACK_MIN 20                    /* a new track point when it moved this far (1e-5 degrees, about 20 m) */

struct tab_entry {
    char name[10];                          /* "JA1ABC-15", or the object / item name */
    char from[10];                          /* objects and items: the station that sent it */
    uint8_t hh, mm, ss;                     /* the radio's clock when it came */
    uint8_t to_me;                          /* a message to the setting mycall */
    uint8_t unread;                         /* to_me and not opened in DETAIL yet */
    uint8_t text_len;
    uint16_t raw_len;
    uint32_t heard;                         /* packets from it */
    struct aprs_info info;                  /* the last packet's fields (text_at / text_len point nowhere) */
    int32_t lat_e5, lon_e5;                 /* the last position known (1e-5 degrees), kept when a packet has none */
    uint8_t has_pos;
    uint8_t track_n;                        /* points in track (the last is the newest position) */
    char sym_table, sym_code;               /* the symbol: the packet's, else the source SSID's (ch. 20) */
    int32_t track[TAB_TRACK][2];            /* latitude, longitude, 1e-5 degrees */
    char text[TAB_TEXT + 1];                /* printable ASCII ('?' for any other byte) */
    char raw[TAB_RAW + 1];
};

struct tab {
    uint32_t n;                             /* entries in use */
    uint32_t gen;                           /* changes every time something is added */
    uint32_t unread;                        /* messages to me not opened yet */
    uint8_t order[TAB_MAX];                 /* slots, the newest first */
    struct tab_entry e[TAB_MAX];
};

void tab_init(struct tab *t);
/* a UI frame's addresses and fields (x->info is the information field; info
 * from aprs_parse of it). mycall: "" = no messages are mine. Returns the
 * slot; the entry moves to the top. */
uint32_t tab_add(struct tab *t, const struct aprs_ax25 *x, const struct aprs_info *info, const char *mycall,
                 uint32_t hh, uint32_t mm, uint32_t ss);
/* opened in DETAIL: the message is read */
void tab_read(struct tab *t, uint32_t slot);

/* text helpers */
/* bytes -> printable ASCII, others '?'; out gets at most max chars and a 0; the length */
uint32_t tab_ascii(const uint8_t *p, uint32_t n, char *out, uint32_t max);
/* 6-character locator ("PM95vq") of a position in 1e-7 degrees */
void tab_grid(int32_t lat_e7, int32_t lon_e7, char out[7]);
/* "ddmm.hhN" / "dddmm.hhE" from 1e-7 degrees (minutes rounded to 1/100) */
void tab_lat_text(int32_t lat_e7, char out[9]);
void tab_lon_text(int32_t lon_e7, char out[10]);
/* the line for LOG.TXT: "YYYY-MM-DD HH:MM:SS " and the text line (aprs_tnc2), CR LF; the length */
uint32_t tab_log_line(const struct aprs_ax25 *x, uint32_t year, uint32_t month, uint32_t day,
                      uint32_t hh, uint32_t mm, uint32_t ss, char *out, uint32_t size);

#endif
