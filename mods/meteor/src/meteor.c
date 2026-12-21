/* SPDX-License-Identifier: MIT */
/* METEOR: the meteor showers seen from here.
 * Receives nothing and sends nothing: it reads SHOWERS.BIN from the card, the
 * GPS position and the radio's clock, and computes. The worker (a thread below
 * the radio's) does every floating-point step and fills a struct ui_view
 * (two of them: the one shown and the next); ui.tick only draws it. */
#include <math.h>
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "sky.h"
#include "msh.h"
#include "echo.h"
#include "ui.h"

#define FILE_MAX 65536u
#define EV_MAX 1024u
#define DAY_MIN 1440

static const char path[] = "C:\\IC-705\\METEOR\\SHOWERS.BIN";
static const char echo_path[] = "C:\\IC-705\\METEOR\\ECHO.CSV";

/* the echo counter: audio.rx (an interrupt) puts the receive audio at 12 kHz
 * (48 kHz / 4, the mean of 4) into the ring; the worker reads it */
#define RING 8192u                          /* 0.68 s */
#define DECIM 4u
static int16_t *ring;
static volatile uint32_t wr;
static uint32_t rd;
static int32_t dec_sum;
static uint32_t dec_n;
static volatile uint32_t echo_run;          /* the interrupt fills the ring */
static struct echo_det det;
static struct ui_echo echo_ui;
static uint32_t cfg_echo = 1, cfg_echo_log = 1, cfg_dial_hz = 53754000u, cfg_tone = 1000u, cfg_thr = 10u;
static uint32_t cfg_kind = ECHO_TONE, cfg_mode = 1;

/* the frequency list: built in, or the card's C:\IC-705\METEOR\FREQS.TXT
 * ("name,dial MHz,mode,TONE|WIDE,tone Hz,threshold dB" a line; # = a note).
 * Choosing one tunes the radio (frequency, band and mode, as CI-V does). */
struct freq_entry { char name[14]; uint32_t dial_hz; uint8_t mode, kind, thr; uint16_t tone; };
static const char freqs_path[] = "C:\\IC-705\\METEOR\\FREQS.TXT";
static const struct freq_entry builtin[] = {
    { "FUKUI 53.755", 53754000u, 1, ECHO_TONE, 10, 1000 },  /* JH9YYA's beacon, as a 1000 Hz tone in USB */
    { "FUKUI 53.750", 53749000u, 1, ECHO_TONE, 10, 1000 },  /* the same if it is on 53.750 (sources differ) */
    { "MSK144 6M", 50260000u, 1, ECHO_WIDE, 4, 0 },         /* the 6 m MS calling frequency (QEX 2017) */
    { "MSK144 10M", 28145000u, 1, ECHO_WIDE, 4, 0 },        /* MSQP's 10 m frequency */
    { "NCDXF 28.200", 28199000u, 1, ECHO_TONE, 10, 1000 },  /* the beacon network's 10 m frequency */
};
static struct freq_entry freqs[UI_FREQS];
static uint32_t n_freqs, active;
static volatile int32_t pick_freq = -1;     /* asked by the list page (touch) */
static volatile uint32_t freq_changed;      /* the worker re-reads the entry */
volatile uint32_t meteor_freq_active;       /* the entry in use (tests) */
volatile int32_t meteor_tune_r = 1;         /* the last ic_radio_tune answer (tests) */
volatile uint32_t meteor_echoes;            /* echoes counted since started (the tests read it) */
volatile uint32_t meteor_echo_state;        /* UI_ECHO_* */
volatile uint32_t meteor_echo_last_ms;      /* the last echo's length */
volatile uint32_t meteor_echo_lines;        /* lines written to ECHO.CSV */
volatile uint32_t meteor_echo_samples;      /* samples the counter has taken (tests) */
volatile uint32_t meteor_echo_overruns;     /* times the worker fell a ring behind */

static uint8_t *fbuf;
static struct msh_file mf;
static struct msh_event *ev;
static uint32_t ev_n;
static int32_t ev_from, ev_to;              /* the window the events cover (UTC minutes) */

static struct ui_view views[2];
static volatile uint32_t shown_view;        /* the one ui.tick draws */
static uint32_t gen;

volatile uint32_t meteor_on;                /* chosen in the launcher */
volatile uint32_t meteor_ready;
volatile uint32_t meteor_status = UI_LOADING;
volatile uint32_t meteor_events;
volatile uint32_t meteor_cursor;
volatile uint32_t meteor_page;              /* 0 the band, 1 DETAIL, 2 the frequency list */
volatile uint32_t meteor_sky_now;
volatile uint32_t meteor_hidden;            /* the radio draws where the band is */
volatile uint32_t meteor_views;             /* views made (the tests read it) */
volatile int32_t meteor_tz_min;             /* the local time's offset from UTC */
volatile int32_t meteor_now_min;            /* the view's "now", UTC minutes from 2000-01-01 (tests) */
volatile int32_t meteor_cursor_min;         /* the chosen peak, UTC minutes (tests) */
volatile uint32_t meteor_cursor_iau;        /* the chosen shower's IAU number (tests) */
volatile int32_t meteor_now_alt, meteor_now_az;   /* the chosen radiant now, from here (tests) */
static volatile uint32_t want, redo, cursor_set, started_thread;
static volatile int32_t step;               /* cursor moves asked by the touches */
static volatile int32_t row_pick = -1;
static uint32_t touching;

/* ---- small text helpers (no C library in the drawing part) ---- */
static char *put(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put2(char *p, uint32_t v)
{
    *p++ = (char)('0' + v / 10u % 10u);
    *p++ = (char)('0' + v % 10u);
    return p;
}

static char *putn(char *p, int32_t v)
{
    char b[12];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0)
        *p++ = '-';
    do {
        b[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u);
    while (n)
        *p++ = b[--n];
    return p;
}

static int32_t iround(double v)
{
    return (int32_t)(v < 0.0 ? v - 0.5 : v + 0.5);
}

/* "53.754": MHz -> Hz, 0 = not a frequency */
static uint32_t parse_mhz(const char *s)
{
    uint32_t mhz = 0, frac = 0, digits = 0, any = 0;
    if (!s)
        return 0;
    while (*s == ' ')
        s++;
    while (*s >= '0' && *s <= '9') {
        mhz = mhz * 10u + (uint32_t)(*s++ - '0');
        any = 1;
    }
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++)
            if (digits < 6u) {
                frac = frac * 10u + (uint32_t)(*s - '0');
                digits++;
            }
    while (digits < 6u) {
        frac *= 10u;
        digits++;
    }
    return any && mhz > 0u && mhz < 1000u ? mhz * 1000000u + frac : 0u;
}

void on_audio(const int16_t *x)
{
    int16_t *const r = ring;
    if (!r || !echo_run)
        return;
    uint32_t w = wr, k = dec_n;
    int32_t sum = dec_sum;
    for (uint32_t i = 0; i < IC_AUDIO_RX_BLOCK; i++) {
        sum += x[i];
        if (++k == DECIM) {
            r[w++ % RING] = (int16_t)(sum / (int32_t)DECIM);
            sum = 0;
            k = 0;
        }
    }
    dec_sum = sum;
    dec_n = k;
    wr = w;
}

/* "35.68" / "-139.7": degrees, 1 = taken */
static int parse_deg(const char *s, double lim, double *out)
{
    double v = 0.0, f = 0.0, sc = 1.0;
    int neg = 0, any = 0;
    if (!s)
        return 0;
    while (*s == ' ')
        s++;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    while (*s >= '0' && *s <= '9') {
        v = v * 10.0 + (*s++ - '0');
        any = 1;
    }
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++) {
            sc /= 10.0;
            f += (*s - '0') * sc;
            any = 1;
        }
    v += f;
    if (!any || v > lim)
        return 0;
    *out = neg ? -v : v;
    return 1;
}

/* ---- where and when ---- */
static double cfg_lat = 35.68, cfg_lon = 139.77;
static int32_t cfg_tz = 9;
static double here_lat, here_lon;
static uint32_t gps_ok;

/* the time now in UTC minutes, and the local offset (from GPS when it has a
 * fix: the radio's clock is UTC plus its time-zone setting) */
static int32_t now_utc(void)
{
    struct ic_clock c;
    struct ic_gps_fix g;
    ic_clock(&c);
    const int32_t local = sky_minutes(c.year, c.month ? c.month : 1u, c.day ? c.day : 1u, c.hour, c.min);
    int32_t tz = cfg_tz * 60;
    gps_ok = (uint32_t)ic_gps_fix(&g);
    if (gps_ok) {
        here_lat = g.lat_e7 / 1e7;
        here_lon = g.lon_e7 / 1e7;
        const int32_t utc = sky_minutes(2000 + g.year, g.month ? g.month : 1u, g.day ? g.day : 1u, g.hour, g.min);
        const int32_t d = local - utc;
        if (d > -15 * 60 && d < 15 * 60)
            tz = iround(d / 60.0) * 60;     /* whole hours (the fix may be a little old) */
    } else {
        here_lat = cfg_lat;
        here_lon = cfg_lon;
    }
    meteor_tz_min = tz;
    return local - tz;
}

/* ---- the view ---- */
static void date_text(char *o, int32_t local_min)    /* "12/14 11h" */
{
    struct sky_date d;
    sky_date_of(local_min, &d);
    char *p = put2(o, d.month);
    *p++ = '/';
    p = put2(p, d.day);
    *p++ = ' ';
    p = put2(p, d.hour);
    *p++ = 'h';
    *p = 0;
}

static int32_t day_of(int32_t m)
{
    return m >= 0 ? m / DAY_MIN : -((-m + DAY_MIN - 1) / DAY_MIN);
}

static void chart_xy(double alt, double az, int16_t *x, int16_t *y, uint8_t *up)
{
    /* the zenith in the middle, the horizon on the circle, north up, east right */
    const double r = alt > 0.0 ? UI_SKY_R * (90.0 - alt) / 90.0 : (double)UI_SKY_R;
    const double a = az * (3.14159265358979323846 / 180.0);
    *x = (int16_t)iround(UI_SKY_CX + r * sin(a));
    *y = (int16_t)iround(UI_SKY_CY - r * cos(a));
    *up = alt > 0.0;
}

static void make_view(int32_t now)
{
    struct ui_view *v = &views[shown_view ^ 1u];
    struct msh_shower s;
    struct msh_outlook o;
    const int32_t tz = meteor_tz_min;
    v->status = meteor_status;
    v->n = meteor_status == UI_OK ? ev_n : 0u;
    v->sky_now = meteor_sky_now;
    v->gps_ok = (uint8_t)gps_ok;
    for (uint32_t i = 0; i < UI_ROWS; i++)
        v->row[i].used = 0;
    if (v->n) {
        uint32_t c = meteor_cursor < v->n ? meteor_cursor : v->n - 1u;
        v->cursor = c;
        v->top = c >= 2u ? c - 2u : 0u;
        if (v->top + UI_ROWS > v->n)
            v->top = v->n > UI_ROWS ? v->n - UI_ROWS : 0u;
        for (uint32_t i = 0; i < UI_ROWS && v->top + i < v->n; i++) {
            const struct msh_event *e = &ev[v->top + i];
            struct ui_row *r = &v->row[i];
            msh_get(&mf, e->shower, &s);
            msh_outlook(&s, sky_t_of_minutes(e->utc_min), here_lat, here_lon, mf.zhr_per_flux, &o);
            date_text(r->date, e->utc_min + tz);
            r->code[0] = s.code[0];
            r->code[1] = s.code[1];
            r->code[2] = s.code[2];
            r->code[3] = (s.flags & MSH_DAY) ? '*' : 0;
            r->code[4] = 0;
            if (o.zhr < 0.0) {
                r->str[0] = '?';
                r->str[1] = 0;
            } else {
                int32_t z = iround(o.zhr);
                *putn(r->str, z > 999 ? 999 : z) = 0;
            }
            r->alt = (int16_t)iround(o.alt);
            r->dn = o.dn;
            r->past = e->utc_min < now;
            /* active now: within the period and at a tenth of the peak or more */
            const double lam = sky_solar_longitude(sky_t_of_minutes(now));
            double x = sky_norm(lam - s.peak + 180.0) - 180.0;
            r->active = x >= -s.before && x <= s.after && msh_activity(&s, lam) >= 0.1;
            r->used = 1;
        }
        /* the chosen one */
        const struct msh_event *e = &ev[c];
        msh_get(&mf, e->shower, &s);
        meteor_cursor_min = e->utc_min;
        meteor_cursor_iau = s.iau;
        /* "+3D Geminids", "TODAY Daytime Ar...": the day first, the name in what is left */
        char *p = v->info;
        const int32_t dd = day_of(e->utc_min + tz) - day_of(now + tz);
        if (dd == 0) {
            p = put(p, "TODAY");
        } else {
            *p++ = dd > 0 ? '+' : '-';
            p = putn(p, dd > 0 ? (dd > 999 ? 999 : dd) : (-dd > 999 ? 999 : -dd));
            *p++ = 'D';
        }
        *p++ = ' ';
        for (const char *q = s.name; *q && p < v->info + 16; q++)
            *p++ = *q;
        *p = 0;
        uint32_t k;
        const double tc = sky_t_of_minutes(v->sky_now ? now : e->utc_min);
        msh_outlook(&s, tc, here_lat, here_lon, mf.zhr_per_flux, &o);
        chart_xy(o.alt, o.az, &v->rad_x, &v->rad_y, &v->rad_up);
        v->rad_alt = (int16_t)iround(o.alt);
        v->rad_az = (int16_t)(iround(o.az) % 360);
        double sa, sz;
        sky_sun_altaz(tc, here_lat, here_lon, &sa, &sz);
        chart_xy(sa, sz, &v->sun_x, &v->sun_y, &v->sun_up);
        v->rad_code[0] = s.code[0];
        v->rad_code[1] = s.code[1];
        v->rad_code[2] = s.code[2];
        v->rad_code[3] = 0;
        /* DETAIL */
        struct sky_date d;
        struct msh_best b;
        msh_outlook(&s, sky_t_of_minutes(e->utc_min), here_lat, here_lon, mf.zhr_per_flux, &o);
        msh_best(&s, sky_t_of_minutes(e->utc_min), here_lat, here_lon, mf.zhr_per_flux, 10, &b);
        p = v->line[0];
        p = put(p, s.code);
        *p++ = ' ';
        k = 0;
        for (const char *q = s.name; *q && k < UI_COLS - 4u; q++, k++)
            *p++ = *q;
        *p = 0;
        sky_date_of(e->utc_min + tz, &d);
        p = put(v->line[1], "PEAK ");
        p = putn(p, d.year);
        *p++ = '-';
        p = put2(p, d.month);
        *p++ = '-';
        p = put2(p, d.day);
        *p++ = ' ';
        p = put2(p, d.hour);
        *p++ = ':';
        p = put2(p, d.min);
        p = put(p, " UTC");
        *p++ = tz < 0 ? '-' : '+';
        p = putn(p, (tz < 0 ? -tz : tz) / 60);
        *p = 0;
        p = put(v->line[2], "STR ");
        if (o.zhr < 0.0) {
            p = put(p, "? (UNKNOWN)");
        } else {
            p = putn(p, iround(o.zhr));
            p = put(p, " (RADAR)");
        }
        p = put(p, " VG ");
        p = putn(p, iround(s.vg));
        p = put(p, "KM/S");
        *p = 0;
        struct sky_date bd;
        sky_date_of(sky_minutes_of_t(b.t) + tz, &bd);
        p = put(v->line[3], "BEST ");
        p = put2(p, bd.hour);
        *p++ = ':';
        p = put2(p, bd.min);
        p = put(p, " ALT ");
        p = putn(p, iround(b.alt));
        p = put(p, " UP ");
        p = putn(p, (int32_t)(b.minutes_up / 60u));
        *p++ = '.';
        p = putn(p, (int32_t)(b.minutes_up % 60u / 6u));
        *p++ = 'H';
        if (b.rate >= 0.0) {
            p = put(p, " ~");
            p = putn(p, iround(b.rate));
            p = put(p, "/H");
        }
        *p = 0;
        struct sky_date d0, d1;
        sky_date_of(sky_minutes_of_t(sky_time_of_longitude(s.peak - s.before, sky_t_of_minutes(e->utc_min) - s.before / SKY_DEG_PER_DAY)) + tz, &d0);
        sky_date_of(sky_minutes_of_t(sky_time_of_longitude(s.peak + s.after, sky_t_of_minutes(e->utc_min) + s.after / SKY_DEG_PER_DAY)) + tz, &d1);
        p = put(v->line[4], "ACTIVE ");
        p = put2(p, d0.month);
        *p++ = '/';
        p = put2(p, d0.day);
        *p++ = '-';
        p = put2(p, d1.month);
        *p++ = '/';
        p = put2(p, d1.day);
        p = put(p, " RA");
        p = putn(p, iround(s.ra));
        p = put(p, " DEC");
        if (s.dec >= 0.0)
            *p++ = '+';
        p = putn(p, iround(s.dec));
        *p = 0;
        /* the radiant now, from here: altitude, azimuth and its compass point */
        {
            static const char pts[16][4] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                             "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
            struct msh_outlook q;
            msh_outlook(&s, sky_t_of_minutes(now), here_lat, here_lon, mf.zhr_per_flux, &q);
            const int32_t az = iround(q.az) % 360;
            meteor_now_alt = iround(q.alt);
            meteor_now_az = az;
            p = put(v->line[5], "NOW ALT ");
            p = putn(p, iround(q.alt));
            p = put(p, " AZ ");
            p = putn(p, az);
            *p++ = ' ';
            p = put(p, pts[((az * 2 + 22) / 45) % 16]);
            if (q.rate >= 0.0) {
                p = put(p, " ~");
                p = putn(p, iround(q.rate));
                p = put(p, "/H");
            }
            *p = 0;
        }
        /* the local day of the peak, every 30 minutes */
        const int32_t day0 = day_of(e->utc_min + tz) * DAY_MIN - tz;      /* its 00:00 in UTC minutes */
        for (uint32_t i = 0; i < UI_CURVE; i++) {
            struct msh_outlook q;
            msh_outlook(&s, sky_t_of_minutes(day0 + (int32_t)i * 30), here_lat, here_lon, mf.zhr_per_flux, &q);
            v->alt_curve[i] = (int8_t)iround(q.alt);
            v->sun_curve[i] = (int8_t)iround(q.sun_alt);
        }
        v->peak_x = (int16_t)((e->utc_min - day0) * UI_GRAPH_W / DAY_MIN);
        v->now_x = (int16_t)(now >= day0 && now < day0 + DAY_MIN ? (now - day0) * UI_GRAPH_W / DAY_MIN : -1);
        p = putn(v->day, d.year);
        *p++ = '-';
        p = put2(p, d.month);
        *p++ = '-';
        p = put2(p, d.day);
        *p = 0;
    }
    meteor_now_min = now;
    v->gen = ++gen;
    shown_view ^= 1u;
    meteor_views++;
}

/* ---- the echo counter (worker) ---- */
static int32_t hist_hour;                   /* the UTC hour (minutes / 60) of hist[23] */
static int32_t ten_slot = -1;               /* the 10 minutes (minutes / 10) being counted */
static uint32_t ten_peak10;                 /* their highest peak, dB x 10 */
static uint32_t ping_loops, level_loops;

static int32_t utc_sec(void)                /* seconds from 2000-01-01 UTC, from the radio's clock */
{
    struct ic_clock c;
    ic_clock(&c);
    return (sky_minutes(c.year, c.month ? c.month : 1u, c.day ? c.day : 1u, c.hour, c.min) - meteor_tz_min) * 60
           + (int32_t)c.sec;
}

static void echo_line(const char *line, uint32_t n)
{
    if (!cfg_echo_log)
        return;
    int h = ic_file_open(echo_path, 2);
    if (h < 0) {
        h = ic_file_open(echo_path, 1);
        if (h < 0) {
            ic_log_u32("meteor.echo_log_err", (uint32_t)h);
            return;
        }
        static const char head[] = "type,utc_date,utc_time,value,peak_db\r\n";
        ic_file_write(h, head, sizeof head - 1u);
    }
    ic_file_write(h, line, n);
    ic_file_close(h);
    meteor_echo_lines++;
}

/* "2026-12-13,09:12:33.4" of a time in tenths of seconds */
static char *put_when(char *p, int64_t tenths, int with_sec)
{
    struct sky_date d;
    const int32_t sec = (int32_t)(tenths / 10);
    sky_date_of(sec >= 0 ? sec / 60 : -((-sec + 59) / 60), &d);
    p = putn(p, d.year);
    *p++ = '-';
    p = put2(p, d.month);
    *p++ = '-';
    p = put2(p, d.day);
    *p++ = ',';
    p = put2(p, d.hour);
    *p++ = ':';
    p = put2(p, d.min);
    if (with_sec) {
        const int32_t s = sec - (sec >= 0 ? sec / 60 : -((-sec + 59) / 60)) * 60;
        *p++ = ':';
        p = put2(p, (uint32_t)s);
        *p++ = '.';
        *p++ = (char)('0' + (uint32_t)(tenths % 10));
    }
    return p;
}

static char *put_db(char *p, float db)
{
    int32_t t = (int32_t)(db * 10.0f + (db < 0.0f ? -0.5f : 0.5f));
    if (t < 0) {
        *p++ = '-';
        t = -t;
    }
    p = putn(p, t / 10);
    *p++ = '.';
    *p++ = (char)('0' + t % 10);
    return p;
}

/* move the hours of the histogram (and the 10 minutes) on to now */
static void echo_clock(int32_t now_min)
{
    const int32_t hh = now_min >= 0 ? now_min / 60 : -((-now_min + 59) / 60);
    if (hh != hist_hour) {
        int32_t d = hh - hist_hour;
        if (d < 0 || d >= 24)
            d = 24;
        for (int32_t i = 0; i < 24; i++)
            echo_ui.hist[i] = i + d < 24 ? echo_ui.hist[i + d] : 0;
        hist_hour = hh;
        echo_ui.gen++;
    }
    echo_ui.hour = echo_ui.hist[23];
    const int32_t slot = now_min >= 0 ? now_min / 10 : -((-now_min + 9) / 10);
    if (slot != ten_slot) {
        if (ten_slot >= 0 && meteor_echo_state == UI_ECHO_COUNTING) {
            char line[64], *p = line;
            *p++ = 'C';
            *p++ = ',';
            p = put_when(p, (int64_t)ten_slot * 6000, 0);
            *p++ = ',';
            p = putn(p, (int32_t)echo_ui.ten);
            *p++ = ',';
            if (echo_ui.ten)
                p = put_db(p, ten_peak10 / 10.0f);
            *p++ = '\r';
            *p++ = '\n';
            echo_line(line, (uint32_t)(p - line));
        }
        ten_slot = slot;
        echo_ui.ten = 0;
        ten_peak10 = 0;
        echo_ui.gen++;
    }
}

static void echo_found(const struct echo_event *e)
{
    const int32_t now_s = utc_sec();
    const int64_t start = (int64_t)now_s * 10 - (int64_t)(det.blocks - e->start_block) / 10;
    meteor_echoes++;
    meteor_echo_last_ms = e->ms;
    echo_clock((int32_t)(start / 600));
    echo_ui.hist[23]++;
    echo_ui.hour = echo_ui.hist[23];
    echo_ui.ten++;
    echo_ui.total++;
    const uint32_t p10 = e->peak_db > 0.0f ? (uint32_t)(e->peak_db * 10.0f) : 0u;
    if (p10 > ten_peak10)
        ten_peak10 = p10;
    echo_ui.ping = 1;
    ping_loops = 50;                        /* about a second */
    echo_ui.gen++;
    ic_log_u32("meteor.echo_ms", e->ms);
    char line[64], *p = line;
    *p++ = 'E';
    *p++ = ',';
    p = put_when(p, start, 1);
    *p++ = ',';
    p = putn(p, (int32_t)e->ms);
    *p++ = ',';
    p = put_db(p, e->peak_db);
    *p++ = '\r';
    *p++ = '\n';
    echo_line(line, (uint32_t)(p - line));
}

/* one step of the worker's loop: whether to count, and the ring's samples */
static void echo_step(void)
{
    const uint32_t f = ic_frequency_hz();
    const uint32_t tuned = f + 100u >= cfg_dial_hz && f <= cfg_dial_hz + 100u;
    const uint32_t st = !cfg_echo || !ring ? UI_ECHO_OFF : !tuned ? UI_ECHO_TUNE : UI_ECHO_COUNTING;
    uint32_t run = meteor_on && st == UI_ECHO_COUNTING;
    if (freq_changed) {                     /* another entry: start counting again */
        freq_changed = 0;
        if (echo_run) {
            echo_run = 0;
            ic_log("meteor.echo_stop");
        }
    }
    if (st != meteor_echo_state) {
        meteor_echo_state = st;
        echo_ui.state = st;
        echo_ui.gen++;
        ic_log_u32("meteor.echo_state", st);
    }
    if (run && !echo_run) {
        echo_init_kind(&det, cfg_kind, 12000.0f, (float)cfg_tone, (float)cfg_thr);
        rd = wr;
        echo_run = 1;
        char line[64], *p = line;
        *p++ = 'S';
        *p++ = ',';
        p = put_when(p, (int64_t)utc_sec() * 10, 1);
        *p++ = ',';
        p = putn(p, (int32_t)(cfg_dial_hz / 1000u));
        *p++ = ',';
        p = cfg_kind == ECHO_WIDE ? put(p, "WIDE") : putn(p, (int32_t)cfg_tone);
        *p++ = '\r';
        *p++ = '\n';
        echo_line(line, (uint32_t)(p - line));
        ic_log("meteor.echo_start");
    } else if (!run && echo_run) {
        echo_run = 0;
        ic_log("meteor.echo_stop");
    }
    if (echo_run) {
        struct echo_event e;
        uint32_t end = wr;
        if (end - rd > RING) {
            rd = end - RING;
            meteor_echo_overruns++;
        }
        meteor_echo_samples += end - rd;
        while (rd != end) {
            if (echo_sample(&det, ring[rd % RING] / 32768.0f, &e))
                echo_found(&e);
            rd++;
        }
        if (++level_loops >= 10u) {         /* the level, about 5 times a second */
            level_loops = 0;
            const int32_t lv = (int32_t)(det.snr_db + (det.snr_db < 0.0f ? -0.5f : 0.5f));
            if (lv != echo_ui.level_db) {
                echo_ui.level_db = lv;
                if (meteor_sky_now == 2u)
                    echo_ui.gen++;
            }
        }
    }
    if (ping_loops && !--ping_loops) {
        echo_ui.ping = 0;
        echo_ui.gen++;
    }
}

/* ---- the frequency list (worker) ---- */
static const char *mode_name(uint32_t m)
{
    return m == 0 ? "LSB" : m == 1 ? "USB" : m == 2 ? "AM" : m == 3 ? "CW" : m == 5 ? "FM" : "?";
}

static void freq_text(uint32_t i)
{
    const struct freq_entry *f = &freqs[i];
    char *p = echo_ui.value[i];
    const uint32_t khz = f->dial_hz / 1000u;
    p = putn(p, (int32_t)(khz / 1000u));
    *p++ = '.';
    *p++ = (char)('0' + khz / 100u % 10u);
    *p++ = (char)('0' + khz / 10u % 10u);
    *p++ = (char)('0' + khz % 10u);
    p = put(p, " ");                        /* MHz: the value is right-aligned in a short space */
    p = put(p, mode_name(f->mode));
    if (f->kind == ECHO_WIDE) {
        p = put(p, " WIDE");
    } else {
        p = put(p, " TONE ");
        p = putn(p, f->tone);
    }
    *p = 0;
    uint32_t k = 0;
    for (; f->name[k] && k < 13u; k++)
        echo_ui.name[i][k] = f->name[k];
    echo_ui.name[i][k] = 0;
}

/* one line of FREQS.TXT: 1 = an entry */
static int freq_parse(const char *s, struct freq_entry *f)
{
    char field[6][16];
    uint32_t n = 0, k = 0;
    for (; *s && *s != '\r' && *s != '\n'; s++) {
        if (*s == ',') {
            if (n < 6u)
                field[n][k < 15u ? k : 15u] = 0;
            n++;
            k = 0;
            continue;
        }
        if (n < 6u && k < 15u)
            field[n][k++] = *s;
    }
    if (n < 6u)
        field[n][k < 15u ? k : 15u] = 0;
    n++;
    if (n < 4u || field[0][0] == 0 || field[0][0] == '#')
        return 0;
    const uint32_t hz = parse_mhz(field[1]);
    if (!hz)
        return 0;
    for (k = 0; k < 13u && field[0][k]; k++)
        f->name[k] = field[0][k];
    f->name[k] = 0;
    f->dial_hz = hz;
    const char *m = field[2];
    f->mode = (uint8_t)(m[0] == 'L' ? 0 : m[0] == 'A' ? 2 : m[0] == 'C' ? 3 : m[0] == 'F' ? 5 : 1);
    f->kind = (uint8_t)(field[3][0] == 'W' ? ECHO_WIDE : ECHO_TONE);
    uint32_t tone = 0, thr = 0;
    for (const char *q = n > 4u ? field[4] : ""; *q >= '0' && *q <= '9'; q++)
        tone = tone * 10u + (uint32_t)(*q - '0');
    for (const char *q = n > 5u ? field[5] : ""; *q >= '0' && *q <= '9'; q++)
        thr = thr * 10u + (uint32_t)(*q - '0');
    f->tone = (uint16_t)(tone >= 300u && tone <= 2700u ? tone : 1000u);
    f->thr = (uint8_t)(thr >= 2u && thr <= 30u ? thr : f->kind == ECHO_WIDE ? 4u : 10u);
    return 1;
}

static void freqs_load(void)
{
    n_freqs = 0;
    char buf[1536];                         /* on the worker's stack (8 KiB) */
    int h = ic_file_open(freqs_path, 0);
    if (h >= 0) {
        int got = ic_file_read(h, buf, sizeof buf - 1u);
        ic_file_close(h);
        if (got > 0) {
            buf[got] = 0;
            for (const char *s = buf; *s && n_freqs < UI_FREQS; ) {
                if (freq_parse(s, &freqs[n_freqs]))
                    n_freqs++;
                while (*s && *s != '\n')
                    s++;
                if (*s)
                    s++;
            }
        }
        ic_log_u32("meteor.freqs_file", n_freqs);
    }
    if (!n_freqs) {
        for (uint32_t i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
            freqs[n_freqs++] = builtin[i];
    }
    for (uint32_t i = 0; i < n_freqs; i++)
        freq_text(i);
    echo_ui.n_freqs = n_freqs;
}

static void freq_use(uint32_t i)
{
    if (i >= n_freqs)
        i = 0;
    active = i;
    cfg_dial_hz = freqs[i].dial_hz;
    cfg_tone = freqs[i].tone;
    cfg_thr = freqs[i].thr;
    cfg_kind = freqs[i].kind;
    cfg_mode = freqs[i].mode;
    echo_ui.active = i;
    echo_ui.dial_khz = cfg_dial_hz / 1000u;
    meteor_freq_active = i;
    freq_changed = 1;
    echo_ui.gen++;
}

/* ---- the worker ---- */
static void load(void)
{
    ring = (int16_t *)ic_alloc(RING * 2u);
    fbuf = (uint8_t *)ic_alloc(FILE_MAX);
    ev = (struct msh_event *)ic_alloc(EV_MAX * sizeof *ev);
    if (!fbuf || !ev) {
        meteor_status = UI_NO_MEMORY;
        ic_log("meteor.no_memory");
        return;
    }
    int h = ic_file_open(path, 0);
    if (h < 0) {
        meteor_status = UI_NO_FILE;
        ic_log_u32("meteor.no_file", (uint32_t)h);
        return;
    }
    uint32_t len = 0;
    for (;;) {
        int got = ic_file_read(h, fbuf + len, FILE_MAX - len < 4096u ? FILE_MAX - len : 4096u);
        if (got <= 0)
            break;
        len += (uint32_t)got;
        if (len >= FILE_MAX)
            break;
    }
    ic_file_close(h);
    if (len >= FILE_MAX || !msh_open(&mf, fbuf, len)) {
        meteor_status = UI_BAD_FILE;
        ic_log_u32("meteor.bad_file", len);
        return;
    }
    ic_log_u32("meteor.showers", mf.n);
    meteor_status = UI_OK;
}

static void events_for(int32_t now)
{
    ev_from = now - 366 * DAY_MIN;
    ev_to = now + 366 * DAY_MIN;
    ev_n = msh_events(&mf, sky_t_of_minutes(ev_from), sky_t_of_minutes(ev_to), ev, EV_MAX);
    meteor_events = ev_n;
    ic_log_u32("meteor.events", ev_n);
}

static void worker(void *arg)
{
    (void)arg;
    ic_log_u32("meteor.cfg_lines", (uint32_t)ic_settings_load());
    double v;
    if (parse_deg(ic_setting_str("lat"), 90.0, &v))
        cfg_lat = v;
    if (parse_deg(ic_setting_str("lon"), 180.0, &v))
        cfg_lon = v;
    cfg_tz = ic_setting_int("tz");
    cfg_echo = (uint32_t)ic_setting_int("echo");
    cfg_echo_log = (uint32_t)ic_setting_int("echo_log");
    echo_ui.tune_r = 1;
    freqs_load();
    freq_use((uint32_t)ic_setting_int("echo_entry"));
    load();
    int32_t now = now_utc();
    if (meteor_status == UI_OK) {
        events_for(now);
        meteor_cursor = msh_nearest_future(ev, ev_n, now);
    }
    make_view(now);
    hist_hour = now / 60;
    echo_clock(now);
    meteor_ready = 1;
    ic_log("meteor.ready");
    struct ic_clock ck;
    ic_clock(&ck);
    uint32_t last_min = ck.min, was_gps = gps_ok;
    double was_lat = here_lat, was_lon = here_lon;
    int32_t was_tz = meteor_tz_min;
    for (;;) {
        if (ic_module_stopping()) {
            ic_log("meteor.worker_done");
            return;
        }
        uint32_t again = redo;
        if (want) {
            want = 0;
            again = 1;
        }
        if (meteor_status == UI_OK && ev_n) {
            int32_t st = step;
            if (st) {
                step -= st;
                int32_t c = (int32_t)meteor_cursor + st;
                meteor_cursor = (uint32_t)(c < 0 ? 0 : c >= (int32_t)ev_n ? (int32_t)ev_n - 1 : c);
                again = 1;
            }
            int32_t rp = row_pick;
            if (rp >= 0) {
                row_pick = -1;
                const struct ui_view *cv = &views[shown_view];
                if (cv->top + (uint32_t)rp < ev_n)
                    meteor_cursor = cv->top + (uint32_t)rp;
                again = 1;
            }
            if (cursor_set) {               /* back to the nearest future one */
                cursor_set = 0;
                meteor_cursor = msh_nearest_future(ev, ev_n, now);
                again = 1;
            }
        }
        /* once a minute (the radio's clock): the time, the position, the time zone */
        ic_clock(&ck);
        if (ck.min != last_min) {
            last_min = ck.min;
            now = now_utc();
            if (meteor_status == UI_OK && (now < ev_from + 30 * DAY_MIN || now > ev_to - 30 * DAY_MIN)) {
                const int32_t keep = ev[meteor_cursor].utc_min;
                events_for(now);
                meteor_cursor = msh_nearest_future(ev, ev_n, keep);
            }
            again = 1;
        }
        if (gps_ok != was_gps || meteor_tz_min != was_tz || here_lat - was_lat > 0.05 || was_lat - here_lat > 0.05
            || here_lon - was_lon > 0.05 || was_lon - here_lon > 0.05) {
            was_gps = gps_ok;
            was_tz = meteor_tz_min;
            was_lat = here_lat;
            was_lon = here_lon;
            again = 1;
        }
        if (again) {
            redo = 0;
            make_view(now);
        }
        if (pick_freq >= 0) {               /* chosen in the list (the touch hook tuned the radio) */
            const uint32_t i = (uint32_t)pick_freq;
            pick_freq = -1;
            freq_use(i);
            char b[4];
            *putn(b, (int32_t)i) = 0;
            ic_setting_set("echo_entry", b);
            ic_log_u32("meteor.saved", (uint32_t)ic_settings_save());
        }
        echo_step();
        if (again)
            echo_clock(now);
        ic_sleep_ms(20);
    }
}

/* ---- hooks ---- */
void on_tick(void)
{
    if (!started_thread) {
        started_thread = 1;
        ui_open();
        ic_log_u32("meteor.thread", ic_thread_start(worker, 0, 8192));
    }
    if (!meteor_ready)
        return;
    if (meteor_page && !ic_input_grabbed())  /* released by EXIT twice (the harness) */
        meteor_page = 0;
    ui_draw(&views[shown_view], &echo_ui, (int)meteor_on, meteor_page, meteor_hidden);
}

static void page_close(void)
{
    if (meteor_page) {
        meteor_page = 0;
        ic_input_grab(0);
    }
}

void on_touch(void)
{
    uint32_t x, y, r = 0;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
    if (!press || !meteor_ready || !meteor_on || ic_launcher_open())
        return;
    if (meteor_page == 2u) {                /* the frequency list */
        const int side = ui_detail_side(x, y);
        const int r = ui_list_row(x, y);
        if (side == 3) {
            page_close();
        } else if (side == 1 && echo_ui.list_top >= UI_LIST_ROWS) {
            echo_ui.list_top -= UI_LIST_ROWS;
            echo_ui.gen++;
        } else if (side == 2 && echo_ui.list_top + UI_LIST_ROWS < n_freqs) {
            echo_ui.list_top += UI_LIST_ROWS;
            echo_ui.gen++;
        } else if (r >= 0 && echo_ui.list_top + (uint32_t)r < n_freqs) {
            /* tune the radio: frequency (and band), then the mode; the radio's own checks apply */
            const struct freq_entry *f = &freqs[echo_ui.list_top + (uint32_t)r];
            int t = ic_radio_tune(f->dial_hz);
            if (t == 0)
                ic_radio_mode(f->mode, 0);
            meteor_tune_r = t;
            echo_ui.tune_r = t;
            ic_log_u32("meteor.tune", (uint32_t)t);
            pick_freq = (int32_t)(echo_ui.list_top + (uint32_t)r);
            page_close();
        }
        return;
    }
    if (meteor_page) {
        const int side = ui_detail_side(x, y);
        if (side == 3)
            page_close();
        else if (side == 1)
            step--;
        else if (side == 2)
            step++;
        return;
    }
    if (meteor_hidden || ic_ui_mode_list_open())
        return;
    switch (ui_hit(x, y, &r, meteor_sky_now == 2u)) {
    case UI_HIT_ECHO_NAME:                  /* the echo counter's name: the frequency list */
        echo_ui.list_top = active / UI_LIST_ROWS * UI_LIST_ROWS;
        echo_ui.gen++;
        ic_input_grab(1);
        meteor_page = 2;
        break;
    case UI_HIT_SKY:                        /* the peak's sky, now's sky, the echo counter */
        meteor_sky_now = (meteor_sky_now + 1u) % 3u;
        redo = 1;
        break;
    case UI_HIT_ROW:
        row_pick = (int32_t)r;
        break;
    case UI_HIT_DETAIL:
        if (meteor_status == UI_OK && meteor_events) {
            ic_input_grab(1);               /* the page's touches and EXIT are ours */
            meteor_page = 1;
        }
        break;
    case UI_HIT_UP:
        step--;                             /* toward the past */
        break;
    case UI_HIT_DOWN:
        step++;                             /* toward the future */
        break;
    default:
        break;
    }
}

/* key.filter: on the DETAIL page EXIT goes back; the radio sees no key */
uint32_t on_key(uint32_t k)
{
    static uint32_t prev;
    uint32_t edge = k && k != prev;
    prev = k;
    if (!meteor_page)
        return k;
    if (edge && k == IC_KEY_EXIT)
        page_close();
    return 0;
}

/* display.flip: does the radio draw where the band is? (as AICW TEST, ACARS) */
void on_flip(const uint32_t *next)
{
    if (!meteor_on || meteor_page || !next || !*next || ic_ui_mode_list_open())
        return;
    const uint16_t *fb = (const uint16_t *)*next;
    const uint16_t bg = ic_screen_background(fb);   /* black, or the IC-7300's blue (display type B) */
    uint32_t busy = 0;
    for (uint32_t y = UI_TOP + 4u; y < 272u && !busy; y += 24u)
        busy = (uint32_t)ic_screen_row_drawn(fb, y, bg);
    meteor_hidden = busy;
}

/* the launcher's entry (ui.tick): show, or hide when shown; opening again
 * starts at the nearest future peak */
void on_launch(void)
{
    if (meteor_on) {
        page_close();
        meteor_on = 0;
        ic_log("meteor.off");
    } else {
        cursor_set = 1;
        meteor_on = 1;
        ic_log("meteor.on");
    }
}

/* [launcher] stop (SD builds): another module was chosen */
void on_stop(void)
{
    page_close();
    meteor_on = 0;
    ic_log("meteor.stop_for_swap");
}
