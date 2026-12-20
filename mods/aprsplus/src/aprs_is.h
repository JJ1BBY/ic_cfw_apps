/* SPDX-License-Identifier: MIT */
/* APRS PLUS B2/B3: the APRS-IS client as plain C, no SDK and no network:
 * the caller (later the module, through the resident's ic_tcp_* asked for)
 * opens and closes the TCP connection when told, gives the bytes
 * that come, and sends the bytes this gives. Time in ms (may wrap).
 *
 * From the public APRS-IS pages (aprs-is.net: Connecting, ServerDesign, javAPRSFilter):
 *   login: "user CALL pass PASSCODE vers SOFT VERS[ filter ...]" CR LF; CALL upper case, no "-0";
 *     passcode -1: receive only. The passcode is given by the user (never computed here).
 *   the server: "# softwarename version" on connect; "# logresp CALL verified|unverified,
 *     server SERVERCALL..." after the login; other lines starting with '#' are comments.
 *   only verified clients may send; lines end CR LF and are at most 512 bytes with it;
 *   the range filter "r/lat/lon/km" (14580); "#filter ..." changes it after the login.
 * Our own choices (the pages give none): no line from the server for 90 s: the link is taken
 * as dead and closed; no logresp 30 s after the login: closed; reconnect after 10 s, doubled
 * each failure up to 10 min, back to 10 s after a session that lasted 5 min; the filter sent
 * again at most every 5 min and only after moving a quarter of its radius. */
#ifndef APRS_IS_H
#define APRS_IS_H
#include <stdint.h>

#define APRS_IS_LINE 512u                     /* with CR LF (the APRS-IS limit) */
#define APRS_IS_OUT 1024u

enum { IS_OFF, IS_WAIT_NET, IS_IDLE, IS_CONNECTING, IS_LOGIN, IS_VERIFIED, IS_RXONLY };
/* what the caller must do (aprs_is_tick) */
enum { IS_DO_NOTHING, IS_DO_CONNECT, IS_DO_CLOSE };
/* why the last connection ended */
enum { IS_WHY_NONE, IS_WHY_FAILED, IS_WHY_SILENT, IS_WHY_NO_LOGRESP, IS_WHY_CLOSED, IS_WHY_NET, IS_WHY_OFF };

typedef void (*aprs_is_line_fn)(void *ctx, const char *line, uint32_t n);

struct aprs_is {
    /* settings (aprs_is_init) */
    char call[10], pass[8], filter[48];
    uint32_t range_km;                        /* 0: no range filter */
    aprs_is_line_fn on_line;                  /* data lines from the server (not '#'), without CR LF */
    void *ctx;
    /* state */
    uint32_t state, why;
    uint32_t t_state, t_rx, t_retry, backoff;
    uint32_t have_pos, t_filter;
    int32_t lat_e7, lon_e7, flat_e7, flon_e7; /* now; where the filter was centred */
    char in[APRS_IS_LINE];
    uint32_t n_in, skip;
    char out[APRS_IS_OUT];
    uint32_t n_out;
    /* counts */
    uint32_t connects, lines, comments, too_long, bad_bytes, sent, refused, filters;
};

/* call "JJ1BBY-7"; pass digits or empty (= -1: receive only); range_km 0: no range filter */
void aprs_is_init(struct aprs_is *s, const char *call, const char *pass, uint32_t range_km,
                  aprs_is_line_fn on_line, void *ctx);
/* every now and then (at least once a second): on 0/1 the user's switch; net_ok 1 when the radio
 * is a WLAN station with an address, a gateway and a DNS (else nothing is tried). */
uint32_t aprs_is_tick(struct aprs_is *s, uint32_t now, uint32_t on, uint32_t net_ok);
/* the caller's TCP: connected / could not / closed by the other side */
void aprs_is_connected(struct aprs_is *s, uint32_t now);
void aprs_is_failed(struct aprs_is *s, uint32_t now);
void aprs_is_closed(struct aprs_is *s, uint32_t now);
/* bytes from the server */
void aprs_is_feed(struct aprs_is *s, const char *b, uint32_t n, uint32_t now);
/* our position (for the range filter) */
void aprs_is_position(struct aprs_is *s, int32_t lat_e7, int32_t lon_e7);
/* a packet line to send (without CR LF): only when verified; 1 = queued */
uint32_t aprs_is_send(struct aprs_is *s, const char *line, uint32_t n);
/* the bytes to send now (taken out); the length */
uint32_t aprs_is_take(struct aprs_is *s, char *buf, uint32_t max);

#endif
