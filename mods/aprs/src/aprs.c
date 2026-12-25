/* SPDX-License-Identifier: MIT */
/* APRS RX: the module's hooks and its worker. Sending a
 * beacon: aprs_send.c (off at every start). The radio is changed only when the owner says YES
 * to "TUNE 144.660 MHz FM?" (radio.tune: the frequency and FM, as CI-V does).
 * audio.rx (an interrupt): 36 samples at 48 kHz -> 7 or 8 at 9.6 kHz into a ring.
 * The worker (a thread below the radio's): ring -> aprs_rx.c -> aprs_ax25.c ->
 * aprs_parse.c -> the stations (aprs_tab.c), and a line a packet into
 * C:\IC-705\APRS\LOG.TXT. ui.tick draws (ui.c). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "ic705_afsk.h"                  /* the common AFSK part (AFSK.ICL): demodulator, DCD */
#include "aprs_ax25.h"
#include "aprs_parse.h"
#include "aprs_tab.h"
#include "ui.h"
#include "map_view.h"
#include "icon_draw.h"
#include "aprs_send.h"
#ifdef IC_CFG_IGATE
#include "aprs_net.h"
#endif
#ifdef IC_CFG_MSG
#include "aprs_msgio.h"
#include "aprs_msgui.h"
struct msgui aprs_msgui = {0, -1, {{0}, {0}, 0, 0}, 0, 0, 0};
#endif

/* the module's clock: the receive audio's samples at 9.6 kHz (audio.rx counts them; the common AFSK
 * part demodulates the same audio) */
static volatile uint32_t wr;
static struct tab *tab;

volatile uint32_t aprs_on;                  /* running (chosen in the launcher) */
volatile uint32_t aprs_want;                /* 1 start, 2 stop */
volatile uint32_t aprs_frames;              /* good frames */
volatile uint32_t aprs_ui;                  /* of them, UI frames with PID 0xF0 */
volatile uint32_t aprs_overruns;            /* times the worker fell a ring behind */
volatile uint32_t aprs_mem_ok;
volatile uint32_t aprs_samples;             /* 9.6 kHz samples the worker took */
volatile uint32_t aprs_logged;              /* lines written to LOG.TXT */
volatile uint32_t aprs_log_err;             /* the last write failed */
volatile uint32_t aprs_page;                /* 0 the list, 1 DETAIL, 2 the question, 3 the map */
volatile uint32_t aprs_map_req;             /* 1: open the map (K3: the MAP button; the tests write it now) */
volatile uint32_t aprs_map_seq;             /* maps drawn */
volatile int32_t aprs_map_err;              /* the last drawing's MAPV_* */
volatile uint32_t aprs_map_busy;            /* the worker is drawing the map */
volatile int32_t aprs_map_lat, aprs_map_lon;  /* the map's centre (1e-7 degrees); both 0: not chosen yet */
volatile uint32_t aprs_map_z = 4;
static volatile uint32_t map_dirty;
static uint32_t map_kanji;
volatile int32_t aprs_sel = -1;
volatile uint32_t aprs_top;
volatile uint32_t aprs_detail_top;
volatile uint32_t aprs_hidden;
volatile uint32_t aprs_own_ok;
volatile uint32_t aprs_gps_fix;             /* the radio's GPS has a fix (else the map says NO GPS DATA) */
volatile uint32_t aprs_map_nogps;           /* the last map drawn showed NO GPS DATA (the tests) */
#define TOKYO_LAT 356811110                 /* Tokyo station: the map's centre without a GPS fix (the owner) */
#define TOKYO_LON 1397672220
volatile uint32_t aprs_tune_hz;
volatile int32_t aprs_tune_r = 1;
static volatile int32_t own[2];
static int32_t cfg_own[2];
static uint32_t cfg_own_ok;
static volatile uint32_t read_req;          /* slot + 1: mark its message read (the worker owns the table) */
static char mycall[10];
static uint32_t log_on;
static char sel_name[10];

/* the last frames, for the emulator tests: FCS, length, FCS order, kind, position */
#define REC 32u
struct aprs_rec {
    uint16_t crc, len;
    uint8_t order, kind, ax25, pad;
    int32_t lat_e7, lon_e7;
};
#ifdef APRS_BIG
struct aprs_rec *aprs_rec;                  /* these two from the heap (the worker) */
#else
struct aprs_rec aprs_rec[REC];
#endif
volatile uint32_t aprs_rec_n;
#define APRS_LINE_MAX 600u
#ifdef APRS_ICON_FILE
extern const uint8_t (*aprs_icon_bits)[];
uint32_t icon_bits_size(void);
#endif
#ifdef APRS_BIG
char *aprs_line;
extern char *tab_line;
#else
char aprs_line[APRS_LINE_MAX];              /* the text line of the last frame */
#endif
volatile uint32_t aprs_line_len;

#define TUNE_MAX 4u
static uint32_t tune_list[TUNE_MAX], tune_n;
static volatile uint32_t ready;
static uint32_t started, touching;

#ifdef IC_CFG_IGATE
/* APRS IGATE: 1 = the station in this slot came from APRS-IS last (not heard on the radio) */
uint8_t aprs_net_slot[TAB_MAX];
volatile uint32_t aprs_net_added;
/* APRS IGATE's network thread (aprs_net.h): its clock and our position */
uint32_t aprs_net_clock(void)
{
    return wr;
}

uint32_t aprs_net_own(int32_t *lat_e7, int32_t *lon_e7)
{
    *lat_e7 = own[0] * 100;
    *lon_e7 = own[1] * 100;
    return aprs_own_ok;
}
#endif

void on_audio(const int16_t *s)
{
    static uint32_t c48;                    /* 48 kHz samples not yet a whole 9.6 kHz one */
    (void)s;
    if (!aprs_on)
        return;
    c48 += IC_AUDIO_RX_BLOCK;
    wr += c48 / 5u;
    c48 %= 5u;
}

static void log_line(const struct aprs_ax25 *x, const struct ic_clock *c)
{
    static const char path[] = "C:\\IC-705\\APRS\\LOG.TXT";
#ifdef APRS_BIG
    static char *line;
    if (!line && !(line = (char *)ic_alloc(640)))
        return;
    uint32_t n = tab_log_line(x, c->year, c->month, c->day, c->hour, c->min, c->sec, line, 640);
#else
    static char line[640];
    uint32_t n = tab_log_line(x, c->year, c->month, c->day, c->hour, c->min, c->sec, line, sizeof line);
#endif
    int h = ic_file_open(path, 2);
    if (h < 0)
        h = ic_file_open(path, 1);
    if (h < 0) {
        if (!aprs_log_err)
            ic_log_u32("aprs.log_err", (uint32_t)h);
        aprs_log_err = 1;
        return;
    }
    int w = ic_file_write(h, line, n);
    ic_file_close(h);
    aprs_log_err = w != (int)n;
    if (!aprs_log_err)
        aprs_logged++;
}

static void frame_in(const uint8_t *fb, uint32_t flen)
{
    static struct aprs_ax25 x;
    static struct aprs_info info;
    aprs_frames++;
    struct aprs_rec *e = &aprs_rec[aprs_rec_n % REC];
    e->crc = aprs_fcs(fb, flen);
    e->len = (uint16_t)flen;
    e->order = 0;                          /* (the AFSK part does not tell the FCS order) */
    int r = aprs_ax25_parse(fb, flen, &x);
    e->ax25 = (uint8_t)(int8_t)r;
    e->kind = 0xFF;
    e->lat_e7 = e->lon_e7 = 0;
    if (r == 0) {
        aprs_ui++;
        aprs_parse(x.dest6, x.info, x.info_len, &info);
        e->kind = info.kind;
        e->lat_e7 = info.has_pos ? info.lat_e7 : 0;
        e->lon_e7 = info.has_pos ? info.lon_e7 : 0;
        aprs_line_len = aprs_tnc2(&x, aprs_line, APRS_LINE_MAX);
        struct ic_clock c;
        ic_clock(&c);
        if (tab) {
#ifdef IC_CFG_IGATE
            aprs_net_slot[tab_add(tab, &x, &info, mycall, c.hour, c.min, c.sec)] = 0;
#else
            tab_add(tab, &x, &info, mycall, c.hour, c.min, c.sec);
#endif
        }
        if (log_on)
            log_line(&x, &c);
#ifdef IC_CFG_IGATE
        net_heard(&x);                      /* only frames from the radio's audio go to the IGate */
#endif
#ifdef IC_CFG_MSG
        msgio_heard(&x, &info);
#endif
    }
    aprs_rec_n++;
    ic_log_u32("aprs.rx", aprs_frames);
}

/* "144.660 431.040": MHz (up to 4294, what 32 bits of Hz hold) with up to 6 decimals, apart by
 * spaces or commas */
static void tune_parse(const char *s)
{
    tune_n = 0;
    while (s && *s && tune_n < TUNE_MAX) {
        uint32_t mhz = 0, frac = 0, digits = 0, any = 0;
        while (*s == ' ' || *s == ',')
            s++;
        while (*s >= '0' && *s <= '9') {
            if (mhz < 10000u)
                mhz = mhz * 10u + (uint32_t)(*s - '0');
            s++;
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
        if (any && mhz > 0u && mhz < 4294u)
            tune_list[tune_n++] = mhz * 1000000u + frac;
        while (*s && *s != ' ' && *s != ',')
            s++;
    }
}

/* "35.9724" -> 1e-5 degrees; 1 = ok */
static int parse_deg(const char *s, int32_t lim, int32_t *out)
{
    int neg = 0;
    uint32_t whole = 0, frac = 0, digits = 0, any = 0;
    if (!s)
        return 0;
    while (*s == ' ')
        s++;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    while (*s >= '0' && *s <= '9' && whole < 1000u)
        whole = whole * 10u + (uint32_t)(*s++ - '0'), any = 1;
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++)
            if (digits < 5u)
                frac = frac * 10u + (uint32_t)(*s - '0'), digits++, any = 1;
    while (digits < 5u)
        frac *= 10u, digits++;
    if (!any || whole > (uint32_t)lim || (whole == (uint32_t)lim && frac))
        return 0;
    int32_t v = (int32_t)(whole * 100000u + frac);
    *out = neg ? -v : v;
    return 1;
}

/* ---- the map page (page 3), drawn by the worker ---- */
#ifndef APRS_NO_MAP
#define MARKS 40u
int16_t aprs_mark_x[MARKS], aprs_mark_y[MARKS];  /* the stations drawn (the tests touch them) */
uint8_t aprs_mark_slot[MARKS];
volatile uint32_t aprs_nmarks;
static volatile uint32_t map_held;          /* a finger is on the map: no drawing until it lifts */
static volatile int32_t pan_dx, pan_dy;     /* the finger moved the map by this much (pixels) */
static volatile uint32_t map_to_own;         /* [GPS]: the centre to the station */
static uint32_t map_gen;                     /* the stations' table generation last drawn */
#define MAP_W 420                            /* the map's width; the buttons right of it */
#define APRS_ICON_HALF 7                     /* half a picture (aprs_icons.h: 15) */
#endif

#ifndef APRS_NO_MAP
/* the stations on the map (newest first) and our own place: before the names */
static void stations(const struct map_view *v, const struct map_head *h)
{
    int32_t x, y;
    aprs_nmarks = 0;
    int32_t la, lo;
    /* a receiver is all this radio itself has for its place: its fix is what counts, and NO GPS DATA tells of
     * it. Where the receiver is the user's to add (the radio has a menu to type the place into), or there is
     * none, only "no place at all" is told */
    const int gps = ic_has("gps.read") && ic_my_position(&la, &lo) < 0;
    aprs_map_nogps = gps ? !aprs_gps_fix : !aprs_own_ok;
    if (aprs_map_nogps) {
        /* no GPS fix (NO POSITION: none from a receiver, the settings or the radio's menu):
         * said at the top left, on a dark backing, kept free of names */
        const char *text = gps ? "NO GPS DATA" : "NO POSITION";
        const int w = (int)ic_gfx_text_width(text, 2) - 2;
        ic_gfx_fill(2, 2, (uint32_t)w + 8u, 20, 0xE0000000u);
        ic_gfx_text(6, 5, text, 2, IC_COL_WARN);
        mapv_take(2, 2, w + 9, 21);
    }
    if (aprs_own_ok) {
        map_to_screen(h, v, own[0] * 100, own[1] * 100, &x, &y);
        if (x >= 6 && y >= 6 && x < MAP_W - 6 && y < 266) {
            ic_gfx_fill((uint32_t)(x - 6), (uint32_t)(y - 1), 13, 3, IC_COL_TEXT);
            ic_gfx_fill((uint32_t)(x - 1), (uint32_t)(y - 6), 3, 13, IC_COL_TEXT);
            mapv_take(x - 6, y - 6, x + 6, y + 6);
        }
    }
    if (!tab)
        return;
    /* the tracks first (under everything): the path through each station's last positions */
    for (uint32_t i = 0; i < tab->n && !aprs_map_nolines; i++) {
        const struct tab_entry *e = &tab->e[tab->order[i]];
        if (e->track_n < 2u)
            continue;
        const uint32_t ink = e->to_me ? 0xFFA05020u : 0xFF20A070u;
        int32_t px, py;
        map_to_screen(h, v, e->track[0][0] * 100, e->track[0][1] * 100, &px, &py);
        for (uint32_t k = 1; k < e->track_n; k++) {
            int32_t qx, qy;
            map_to_screen(h, v, e->track[k][0] * 100, e->track[k][1] * 100, &qx, &qy);
            int32_t a = px, b = py, c = qx, d = qy;
            if ((a != c || b != d) && map_clip(v, &a, &b, &c, &d))
                ic_gfx_line(a, b, c, d, ink);
            if (px >= 1 && py >= 1 && px < MAP_W - 1 && py < (int)IC_SCREEN_H - 1)
                ic_gfx_fill((uint32_t)(px - 1), (uint32_t)(py - 1), 3, 3, ink);
            px = qx;
            py = qy;
        }
    }
    /* then the stations' pictures and call signs, the newest first */
    const int hn = APRS_ICON_HALF;
    for (uint32_t i = 0; i < tab->n && aprs_nmarks < MARKS; i++) {
        const uint32_t slot = tab->order[i];
        const struct tab_entry *e = &tab->e[slot];
        if (!e->has_pos)
            continue;
        map_to_screen(h, v, e->lat_e5 * 100, e->lon_e5 * 100, &x, &y);
        if (x < hn + 2 || y < hn + 2 || x >= MAP_W - hn - 2 || y >= 270 - hn || !mapv_free(x - hn - 1, y - hn - 1, x + hn + 1, y + hn + 1))
            continue;
        const int sel = (int32_t)slot == aprs_sel;
#ifdef IC_CFG_IGATE
        const uint32_t ink = e->to_me ? IC_COL_ORANGE : sel ? IC_COL_SELECT : aprs_net_slot[slot] ? 0xFF80B0FFu : 0xFF30E0A0u;
#else
        const uint32_t ink = e->to_me ? IC_COL_ORANGE : sel ? IC_COL_SELECT : 0xFF30E0A0u;
#endif
        if (e->to_me || sel)                /* a frame: a message to me (orange), the chosen one (blue) */
            ic_gfx_fill((uint32_t)(x - hn - 1), (uint32_t)(y - hn - 1), (uint32_t)(2 * hn + 3), (uint32_t)(2 * hn + 3), ink);
        icon_draw(x, y, e->sym_table, e->sym_code);
        mapv_take(x - hn - 1, y - hn - 1, x + hn + 1, y + hn + 1);
        aprs_mark_x[aprs_nmarks] = (int16_t)x;
        aprs_mark_y[aprs_nmarks] = (int16_t)y;
        aprs_mark_slot[aprs_nmarks] = (uint8_t)slot;
        aprs_nmarks++;
        /* its call sign in the small letters on a dark backing: right, left, above, below */
        const int w = (int)ic_gfx_text_width(e->name, 1) - 1;
        const int at[4][2] = {{x + hn + 4, y - 3}, {x - hn - 4 - w, y - 3}, {x - w / 2, y - hn - 11}, {x - w / 2, y + hn + 4}};
        for (uint32_t k = 0; k < 4; k++)
            if (mapv_free(at[k][0] - 1, at[k][1] - 1, at[k][0] + w, at[k][1] + 7)) {
                ic_gfx_fill((uint32_t)(at[k][0] - 1), (uint32_t)(at[k][1] - 1), (uint32_t)w + 2u, 9, 0xD0000000u);
                ic_gfx_text((uint32_t)at[k][0], (uint32_t)at[k][1], e->name, 1, ink);
                mapv_take(at[k][0] - 1, at[k][1] - 1, at[k][0] + w, at[k][1] + 7);
                break;
            }
    }
}

static void map_draw_now(void)
{
    static struct map_view v;
    int r = mapv_open();
    const struct map_head *h = mapv_head();
    map_gen = tab ? tab->gen : 0u;          /* also without a map: no drawing again for the same stations */
    if (r == MAPV_OK) {
        if (!aprs_map_lat && !aprs_map_lon) {
            /* the first centre: our place from the GPS, else Tokyo station (the owner, 2026-12-15) */
            aprs_map_lat = aprs_gps_fix ? own[0] * 100 : TOKYO_LAT;
            aprs_map_lon = aprs_gps_fix ? own[1] * 100 : TOKYO_LON;
        }
        if (map_to_own) {                   /* [GPS]: our place (the GPS, or the settings' lat / lon) */
            if (aprs_own_ok) {
                aprs_map_lat = own[0] * 100;
                aprs_map_lon = own[1] * 100;
            }
            map_to_own = 0;
        }
        int32_t dx = pan_dx, dy = pan_dy;
        if ((dx || dy) && v.w) {
            int32_t la, lo;
            pan_dx -= dx;
            pan_dy -= dy;
            map_from_screen(h, &v, v.w / 2 - dx, v.h / 2 - dy, &la, &lo);
            /* not past the map's edges */
            aprs_map_lat = la < h->lat_min ? h->lat_min : la > h->lat_max ? h->lat_max : la;
            aprs_map_lon = lo < h->lon_min ? h->lon_min : lo > h->lon_max ? h->lon_max : lo;
        }
        if (aprs_map_z >= MAP_ZOOMS)
            aprs_map_z = MAP_ZOOMS - 1u;
        v.lat = aprs_map_lat;
        v.lon = aprs_map_lon;
        v.z = aprs_map_z;
        v.x0 = 0;
        v.y0 = 0;
        v.w = MAP_W;
        v.h = IC_SCREEN_H;
        r = mapv_draw(&v, (int)map_kanji, stations);
    }
    aprs_map_err = r;
    if (r != MAPV_OK) {
        ic_overlay_window(0, IC_SCREEN_H);
        ui_rec_reset();
        ic_gfx_fill(0, 0, IC_SCREEN_W, IC_SCREEN_H, IC_COL_BG);
        ic_gfx_text(24, 120, r == MAPV_NO_FILE ? "NO MAP (APRS\\MAP.BIN)" : r == MAPV_NO_MEMORY ? "NO MEMORY FOR MAP"
                    : "MAP.BIN NOT READABLE", 2, IC_COL_WARN);
        ic_overlay_show(1);
    }
    ui_map_column(aprs_map_z, MAP_ZOOMS - 1u, aprs_own_ok);
    ic_log_u32("aprs.map", (uint32_t)r);
}
#endif

static void worker(void *arg)
{
    (void)arg;
    tab = (struct tab *)ic_alloc(sizeof(struct tab));
#ifdef APRS_BIG
    aprs_rec = (struct aprs_rec *)ic_alloc(sizeof(struct aprs_rec) * REC);
    aprs_line = (char *)ic_alloc(APRS_LINE_MAX);
    tab_line = (char *)ic_alloc(600);
    if (!aprs_rec || !aprs_line || !tab_line || !ui_big())
        tab = 0;
#endif
#ifdef APRS_ICON_FILE
    {                                       /* the station pictures: APRS\ICONS.BIN, whole or not at all */
        const uint32_t size = icon_bits_size();
        uint8_t *bits = (uint8_t *)ic_alloc(size);
        int h = bits ? ic_file_open("C:\\IC-705\\APRS\\ICONS.BIN", 0) : -1;
        int got = h >= 0 ? ic_file_read(h, bits, size) : -1;
        if (h >= 0)
            ic_file_close(h);
        if (got == (int)size)
            aprs_icon_bits = (const uint8_t (*)[])bits;
        ic_log_u32("aprs.icons", (uint32_t)got);
    }
#endif
    if (tab) {
        tab_init(tab);
        aprs_mem_ok = 1;
    } else {
        tab = 0;
        ic_log("aprs.no_memory");
    }
    ic_log_u32("aprs.heap_left", ic_alloc_left());
    ic_log_u32("aprs.cfg_lines", (uint32_t)ic_settings_load());
    log_on = (uint32_t)ic_setting_int("log");
    map_kanji = (uint32_t)ic_setting_int("map_kanji");
    {
        const char *m = ic_setting_str("mycall");
        uint32_t i = 0;
        while (m && m[i] && m[i] != ' ' && i < 9u) {
            char c = m[i];
            mycall[i++] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
        }
        mycall[i] = 0;
    }
    cfg_own_ok = (uint32_t)(parse_deg(ic_setting_str("lat"), 90, &cfg_own[0])
                            && parse_deg(ic_setting_str("lon"), 180, &cfg_own[1]));
    ic_log_u32("aprs.cfg_position", cfg_own_ok);
#ifdef IC_CFG_MSG
    {                                       /* message numbers from the clock: a restart does not begin at 1 again */
        struct ic_clock c;
        ic_clock(&c);
        ic_log_u32("aprs.msg_ready", (uint32_t)msgio_init(mycall, ((uint32_t)c.hour * 60u + c.min) * 60u + c.sec));
    }
#endif
    tune_parse(ic_setting_str("freq"));
    ic_log_u32("aprs.cfg_freqs", tune_n);
    send_init();
    ready = 1;
    ic_log("aprs.ready");
    for (;;) {
        uint32_t w = aprs_want;
        if (w) {
            aprs_want = 0;
            if (w == 1u && !aprs_on) {
                if (!ic_afsk_listen(1))
                    aprs_mem_ok = 0;        /* the demodulator's 16 KB not there */
                aprs_on = 1;
                ic_log(aprs_mem_ok ? "aprs.started" : "aprs.started_no_memory");
            } else if (w == 2u && aprs_on) {
                ic_afsk_listen(0);
                aprs_on = 0;
                ic_log("aprs.stopped");
            }
        }
        send_files();
#ifdef IC_CFG_BEACON
        if (aprs_set_save) {                /* the settings page changed something: to the card */
            aprs_set_save = 0;
            aprs_set_state = ic_settings_save() ? 2u : 3u;
            ic_log_u32("aprs.settings_saved", aprs_set_state);
        }
#endif
        if (ic_module_stopping() && !aprs_on) {
            send_files_off();
            ic_log("aprs.worker_done");
            return;
        }
#ifndef APRS_NO_MAP
        static uint32_t loops;
        if (aprs_page == 3u && tab && tab->gen != map_gen && ++loops >= 250u) {
            loops = 0;                      /* new stations: draw again, at most every 5 s */
            map_dirty = 1;
        }
        if (aprs_page == 3u && map_dirty && !map_held) {
            map_dirty = 0;
            aprs_map_busy = 1;
            map_draw_now();
            aprs_map_busy = 0;
            aprs_map_seq++;
            aprs_layout_seq++;              /* the tests' overlap check: the map's boxes are whole */
        }
#endif
#ifdef IC_CFG_IGATE
        {                                   /* stations from APRS-IS: shown, never gated (net_take) */
            static struct aprs_ax25 nx;
            static struct aprs_info ni;
            while (tab && net_take(&nx)) {
                struct ic_clock c;
                ic_clock(&c);
                aprs_parse(nx.dest6, nx.info, nx.info_len, &ni);
                aprs_net_slot[tab_add(tab, &nx, &ni, mycall, c.hour, c.min, c.sec)] = 1;
                aprs_net_added++;
            }
        }
#endif
        uint32_t rr = read_req;
        if (rr && tab) {
            read_req = 0;
            tab_read(tab, rr - 1u);
        }
        if (aprs_on && aprs_mem_ok) {
            static uint8_t fb[IC_AFSK_FRAME_MAX];
            int n;
            while ((n = ic_afsk_recv(fb, sizeof fb)) > 0)
                frame_in(fb, (uint32_t)n);
            aprs_samples = wr;
        }
        ic_sleep_ms(20);
    }
}

static void map_open(void);
static volatile uint32_t detail_from_map;

static void page_close(void)
{
#ifndef APRS_NO_MAP
    aprs_map_abort = 0;
#endif
    if (aprs_page == 1u && detail_from_map) {   /* DETAIL opened from the map: back to it */
        detail_from_map = 0;
        aprs_page = 3;
        map_dirty = 1;
        return;
    }
    if (aprs_page) {
        aprs_page = 0;
        ic_input_grab(0);
    }
}

#ifdef IC_CFG_MSG
/* [MSG] in the list: with a station chosen there, the keyboard to it at once, the addressee
 * filled in (the owner, 2026-12-17); without one, the messages page. CANCEL on the keyboard
 * goes to the messages page. */
static void msg_open(void)
{
    page_close();
    ic_input_grab(1);
    if (aprs_sel >= 0 && aprs_mem_ok && tab) {
        kb_open(&aprs_msgui.kb, tab->e[aprs_sel].name);
        aprs_msgui.notice = 0;
        aprs_msgui.kb_gen++;
        aprs_page = UI_KB_PAGE;
    } else {
        aprs_page = UI_MSG_PAGE;
    }
}
#endif

static void map_open(void)
{
#ifdef APRS_NO_MAP
    msg_open();                             /* APRS MSG: [MSG] in the place of [MAP] */
#else
    page_close();
    ic_input_grab(1);                       /* the map's touches and EXIT are ours */
    detail_from_map = 0;
    aprs_page = 3;
    map_dirty = 1;
#endif
}

static void select_slot(uint32_t slot)
{
    for (uint32_t i = 0; i < 10; i++)
        sel_name[i] = tab->e[slot].name[i];
    aprs_sel = (int32_t)slot;
}

static void detail_open(void)
{
    ic_input_grab(1);                       /* the page's touches and EXIT are ours */
    aprs_detail_top = 0;
    aprs_page = 1;
    if (aprs_sel >= 0 && tab->e[aprs_sel].unread)
        read_req = (uint32_t)aprs_sel + 1u;
}

/* "TUNE <f> FM?": the list's frequency after the one the radio is on (the first when on none) */
static int tune_ask(void)
{
    const uint32_t f = ic_frequency_hz();
    uint32_t i = 0;
    if (!tune_n)
        return 0;
    while (i < tune_n && tune_list[i] != f)
        i++;
    aprs_tune_hz = tune_list[i < tune_n ? (i + 1u) % tune_n : 0u];
    ic_log_u32("aprs.ask", aprs_tune_hz / 1000u);
    page_close();
    ic_input_grab(1);
    aprs_page = 2;
    return 1;
}

static int on_list(void)
{
    const uint32_t f = ic_frequency_hz();
    for (uint32_t i = 0; i < tune_n; i++)
        if (tune_list[i] == f)
            return 1;
    return 0;
}

void on_tick(void)
{
    static struct ui_state st;
    if (!started) {
        started = 1;
        ui_open();
        ic_log_u32("aprs.thread", ic_thread_start(worker, 0, 4096));
    }
    if (!ready)
        return;
#ifdef IC_CFG_IGATE
    {                                       /* the network thread: once the settings are read */
        static uint32_t net_started;
        if (!net_started) {
            net_started = 1;
            ic_log_u32("aprs.net_thread", ic_thread_start(net_worker, 0, 4096));
        }
    }
#endif
    if (aprs_map_req) {                     /* (APRS MSG: the messages page) */
        aprs_map_req = 0;
        if (aprs_on && aprs_mem_ok)
            map_open();
    }
    static uint32_t was_on;
    if (aprs_on && !was_on && !aprs_page && !on_list())
        tune_ask();
    was_on = aprs_on;
    static uint32_t ticks;
    if ((ticks++ & 255u) == 0u) {
        struct ic_gps_fix g;
        int32_t la = cfg_own[0], lo = cfg_own[1];
        uint32_t ok = cfg_own_ok;
        const uint32_t fix = ic_gps_fix(&g) == 1 ? 1u : 0u;   /* -1: a radio with no GPS, g not filled */
        if (fix) {
            la = g.lat_e7 / 100;
            lo = g.lon_e7 / 100;
            ok = 1;
        } else if (!ok && ic_my_position(&g.lat_e7, &g.lon_e7) == 1) {   /* typed into the radio's own menu (IC-9700) */
            la = g.lat_e7 / 100;
            lo = g.lon_e7 / 100;
            ok = 1;
        }
        const int told = fix != aprs_gps_fix || ok != aprs_own_ok;
        aprs_gps_fix = fix;
        if (ok != aprs_own_ok || la - own[0] >= 100 || own[0] - la >= 100 || lo - own[1] >= 100 || own[1] - lo >= 100) {
            own[0] = la;
            own[1] = lo;
            aprs_own_ok = ok;
        }
        if (told && aprs_page == 3u)
            map_dirty = 1;                  /* the map shows or drops NO GPS DATA / NO POSITION */
    }
    const struct tab *t = aprs_mem_ok ? tab : 0;
    const uint32_t n = t ? t->n : 0u;
    /* the selected slot was given to another station (the table was full) */
    if (aprs_sel >= 0) {
        const char *a = t->e[aprs_sel].name;
        for (uint32_t i = 0; i < 10; i++) {
            if (a[i] != sel_name[i]) {
                aprs_sel = -1;
                page_close();
                break;
            }
            if (!a[i])
                break;
        }
    }
    if (aprs_page && !ic_input_grabbed())   /* released by EXIT twice (the harness) */
        aprs_page = 0;
    if (aprs_top + UI_ROWS > n)
        aprs_top = n > UI_ROWS ? n - UI_ROWS : 0u;
    st.t = t;
    st.sel = aprs_sel;
    st.top = aprs_top;
    st.freq_hz = ic_frequency_hz();
    st.page = aprs_page;
    st.tune_hz = aprs_tune_hz;
    st.hidden = aprs_hidden;
    st.own_ok = aprs_own_ok;
    st.own[0] = own[0];
    st.own[1] = own[1];
    st.detail_top = aprs_detail_top;
    st.log_err = aprs_log_err;
    st.map_busy = aprs_map_busy;
    st.gps_fix = aprs_gps_fix;
    st.tx_on = aprs_tx_on;
    st.tx_ready = aprs_tx_ready;
    st.tx_step = aprs_tx_step;
    st.tx_why = aprs_tx_why;
    st.tx_sent = aprs_tx_sent;
    st.tx_locked = aprs_tx_locked;
    st.tx_hz = tune_n ? tune_list[0] : 0u;
    st.txf_hz = st.tx_hz && st.freq_hz == st.tx_hz ? ic_tx_frequency_hz() : 0u;
#ifdef IC_CFG_MSG
    {
        struct ic_clock c;
        ic_clock(&c);
        msgio_tick(wr, c.hour, c.min, aprs_tx_on && !aprs_tx_locked);
        aprs_msgui.tx_on = aprs_tx_on && !aprs_tx_locked;
        st.msg_unread = aprs_msg_unread;
    }
#endif
#ifdef IC_CFG_IGATE
    st.net_on = aprs_net_on;
    st.net_link = aprs_net_link;
    st.net_sum = aprs_net_sum;
    st.net_slot = aprs_net_slot;
#endif
#ifdef IC_CFG_BEACON
    st.auto_on = aprs_auto_on;
    st.auto_wait = aprs_auto_wait;
    st.auto_left_s = aprs_auto_left_s;
    st.auto_min = aprs_auto_min;
    st.smart = aprs_smart_on;
    st.smart_ok = aprs_smart_ok;
    st.smart_kmh10 = aprs_smart_kmh10;
    st.set_state = aprs_set_state;
#endif
    {
        /* a beacon goes out under a full-screen page: a red mark on it, the page drawn again after */
        static uint32_t marked, mark_ticks;
        const uint32_t sending = aprs_tx_step >= STEP_KEYED;
        if (sending && (aprs_page == 1u || aprs_page == 3u)) {
            if (!marked || (++mark_ticks & 63u) == 0u)   /* again now and then: the map may be drawn over it */
                ui_tx_mark();
            marked = 1;
        } else if (!sending && marked) {
            marked = 0;
            if (aprs_page == 3u)
                map_dirty = 1;
            else
                aprs_redraw = 1;
        }
    }
    if (aprs_on) {
        struct send_in in;
        in.now = wr;
        in.freq_ok = send_freq_ok(st.tx_hz, st.freq_hz, st.txf_hz);
        in.busy = (uint32_t)ic_afsk_busy();
        in.own_ok = aprs_own_ok;
        in.lat = own[0] * 100;
        in.lon = own[1] * 100;
        struct ic_gps_fix g;
#ifdef IC_CFG_BEACON
        {                                   /* A2: the receiver's own speed and course (its latest RMC) */
            static uint32_t seen = 0xFFFFFFFFu;
            struct gps_rx r;
            in.rx_new = 0;
            if (aprs_gps_read(&r) && r.seq != seen) {
                seen = r.seq;
                in.rx_new = 1;
                in.rx_ok = r.valid && r.speed_ok;
                in.rx_kmh10 = r.kmh10;
                in.rx_course_ok = r.course_ok;
                in.rx_course = (r.course10 + 5u) / 10u % 360u;
            }
        }
#endif
        if (aprs_tx_step == STEP_MODE && ic_gps_fix(&g) == 1) {   /* the beacon is made now: the GPS as it is */
            in.own_ok = 1;
            in.lat = g.lat_e7;
            in.lon = g.lon_e7;
        }
        send_tick(&in);
    } else if (aprs_tx_step != STEP_IDLE) {
        send_stop();
    }
    ui_draw(&st, (int)aprs_on);
}

#ifndef APRS_NO_MAP
/* the map page: a drag moves the map (drawn again when the finger lifts); a touch is a button
 * of the column (+, -, GPS, back) or the station nearest to it (its DETAIL) */
static void map_touch(int down, uint32_t x, uint32_t y)
{
    static uint32_t sx, sy, lx, ly, held;
    if (down) {
        if (!held) {
            held = 1;
            sx = lx = x;
            sy = ly = y;
            if (sx < MAP_W) {
                aprs_map_abort = 1;         /* a drawing in progress stops; none starts while held */
                map_held = 1;
            }
        } else {
            lx = x;
            ly = y;
        }
        return;
    }
    if (!held)
        return;
    held = 0;
    map_held = 0;
    if (aprs_map_abort) {                   /* the drawing was stopped: draw again in any case */
        aprs_map_abort = 0;
        map_dirty = 1;
    }
    const int32_t dx = (int32_t)lx - (int32_t)sx, dy = (int32_t)ly - (int32_t)sy;
    if (sx < MAP_W && (dx * dx + dy * dy) >= 100) {    /* moved 10 px or more: a drag */
        pan_dx += dx;
        pan_dy += dy;
        map_dirty = 1;
        ic_log("aprs.map_pan");
        return;
    }
    switch (ui_map_hit(sx, sy)) {
    case 1:
        if (aprs_map_z + 1u < MAP_ZOOMS) {
            aprs_map_z++;
            map_dirty = 1;
        }
        return;
    case 2:
        if (aprs_map_z > 0) {
            aprs_map_z--;
            map_dirty = 1;
        }
        return;
    case 3:
        if (aprs_own_ok) {
            map_to_own = 1;
            map_dirty = 1;
        }
        return;
    case 4:
        page_close();
        return;
    default:
        break;
    }
    /* the nearest station within 12 px: its DETAIL, and back comes here */
    uint32_t best = 197u, at = MARKS;     /* within 14 px */
    for (uint32_t i = 0; i < aprs_nmarks; i++) {
        int32_t ex = aprs_mark_x[i] - (int32_t)sx, ey = aprs_mark_y[i] - (int32_t)sy;
        if ((uint32_t)(ex * ex + ey * ey) < best) {
            best = (uint32_t)(ex * ex + ey * ey);
            at = i;
        }
    }
    if (at < MARKS && aprs_mem_ok) {
        select_slot(aprs_mark_slot[at]);
        aprs_detail_top = 0;
        aprs_page = 1;
        detail_from_map = 1;
        if (tab->e[aprs_sel].unread)
            read_req = (uint32_t)aprs_sel + 1u;
        ic_log_u32("aprs.map_station", (uint32_t)aprs_sel);
    }
}
#endif

#ifdef IC_CFG_MSG
/* the messages page and the keyboard */
static void msg_touch(uint32_t x, uint32_t y)
{
    struct msgui *u = &aprs_msgui;
    const struct aprs_msg *m = msgio_state();
    if (aprs_page == UI_KB_PAGE) {
        const int r = kb_press(&u->kb, kb_hit(&u->kb, x, y));
        if (r == 2) {                       /* ENT on the text: to the rules, only while sending is on */
            if (!aprs_tx_on || aprs_tx_locked) {
                u->notice = 1;
                u->kb_gen++;
                return;
            }
            msgio_new(u->kb.to, u->kb.text);
            u->top = 0;
            u->sel = -1;
            aprs_page = UI_MSG_PAGE;
        } else if (r == 3) {
            aprs_page = UI_MSG_PAGE;
        } else if (r == 1) {
            u->notice = 0;
            u->kb_gen++;
        }
        return;
    }
    int32_t i;
    const int h = msgui_hit(u, x, y, &i);
    switch (h) {
    case MSGUI_ROW:
        if (i >= 0) {
            u->sel = i;
            if (m && m->item[i].unread)
                msgio_read((uint32_t)i);
            aprs_msg_gen++;
        }
        break;
    case MSGUI_NEW:                         /* to the station chosen in the list, if there is one */
    case MSGUI_REPLY:
        if (h == MSGUI_REPLY && (u->sel < 0 || !m || (uint32_t)u->sel >= m->n))
            break;
        kb_open(&u->kb, h == MSGUI_REPLY ? m->item[u->sel].peer : aprs_sel >= 0 && aprs_mem_ok ? tab->e[aprs_sel].name : "");
        u->notice = 0;
        u->kb_gen++;
        aprs_page = UI_KB_PAGE;
        break;
    case MSGUI_CANCEL:
        if (u->sel >= 0)
            msgio_cancel((uint32_t)u->sel);
        break;
    case MSGUI_UP:
        if (u->top)
            u->top--;
        aprs_msg_gen++;
        break;
    case MSGUI_DOWN:
        if (m && u->top + MSGUI_ROWS < m->n)
            u->top++;
        aprs_msg_gen++;
        break;
    case MSGUI_BACK:
        page_close();
        break;
    default:
        break;
    }
}
#endif

void on_touch(void)
{
    uint32_t x, y, row = 0;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
#ifndef APRS_NO_MAP
    static uint32_t began_on;               /* the page a touch began on: a page that opens under the */
    if (press)                              /* finger does not get the rest of that touch */
        began_on = aprs_page;
#endif
    if (!ready || !aprs_on || ic_launcher_open())
        return;
#ifndef APRS_NO_MAP
    if (aprs_page == 3u) {
        if (began_on == 3u)                 /* also while the map is being drawn (that stops it) */
            map_touch(t, x, y);
        return;
    }
#endif
    if (!press)
        return;
#ifdef IC_CFG_MSG
    if (aprs_page == UI_MSG_PAGE || aprs_page == UI_KB_PAGE) {
        msg_touch(x, y);
        return;
    }
#endif
#ifdef IC_CFG_IGATE
    if (aprs_page == UI_NET_PAGE) {         /* the APRS NET page: [NET: OFF/ON], [IGATE: OFF/ON] and back */
        const int h = ui_net_hit(x, y);
        if (h == 1) {
            aprs_net_on = !aprs_net_on;
            ic_log(aprs_net_on ? "aprs.net_on" : "aprs.net_off");
        } else if (h == 2) {                /* [IGATE]: off at once; on only while verified */
            if (aprs_net_igate)
                aprs_net_igate = 0;
            else if (aprs_net_link == 2u && ic_setting_int("igate"))
                aprs_net_igate = 1;
            ic_log(aprs_net_igate ? "aprs.igate_on" : "aprs.igate_off");
        } else if (h == 3) {
#ifdef APRS_NET_ONLY
            page_close();
#else
            aprs_page = 4;                  /* back to the APRS TX page it was opened from */
#endif
        }
        return;
    }
#endif
    if (aprs_page == 5u) {                  /* "APRS TX ON ...?" */
        int h = ic_ui_dialog_hit(x, y);
        if (h == 1 && !aprs_tx_locked) {
            aprs_tx_on = 1;
            ic_log("aprs.tx_on");
        }
        if (h)
            aprs_page = 4;
        return;
    }
#ifdef IC_CFG_BEACON
    if (aprs_page == 7u) {                  /* the settings page: a row to its next value, or back */
        const int r = ui_set_hit(x, y);
        if (r == 7) {
            aprs_page = 4;
        } else if (r >= 0 && r <= 4) {
            static const char *const nm[] = {"CAR", "HOUSE", "PERSON", "BICYCLE", "MOTORCYCLE", "TRUCK", "CAMP", "JEEP"};
            static const char *const mn[] = {"3", "5", "10", "20", "30", "60"};
            static const uint8_t slow[] = {5, 10, 15, 20, 30};
            char b[4];
            if (r == 0) {
                ic_setting_set("beacon_mode", ic_setting_int("beacon_mode") == 1 ? "FIXED" : "SMART");
            } else if (r == 1) {
                ic_setting_set("beacon", mn[(uint32_t)(ic_setting_int("beacon") + 1) % 6u]);
            } else if (r == 2) {
                const int32_t c = ic_setting_int("sb_slow");
                uint32_t k = 0;
                while (k < 5u && slow[k] <= c)
                    k++;
                const uint32_t v = slow[k % 5u];
                b[0] = (char)('0' + v / 10u);
                b[1] = (char)('0' + v % 10u);
                b[2] = 0;
                ic_setting_set("sb_slow", v < 10u ? b + 1 : b);
            } else if (r == 3) {
                ic_setting_set("tx_symbol", nm[(uint32_t)(ic_setting_int("tx_symbol") + 1) % 8u]);
            } else {
                b[0] = (char)('0' + (uint32_t)(ic_setting_int("tx_ambiguity") + 1) % 5u);
                b[1] = 0;
                ic_setting_set("tx_ambiguity", b);
            }
            send_settings();
            aprs_set_state = 1;
            aprs_set_save = 1;
            ic_log_u32("aprs.setting_changed", (uint32_t)r);
        }
        return;
    }
    if (aprs_page == 6u) {                  /* "AUTO EVERY 10 MIN?" */
        int h = ic_ui_dialog_hit(x, y);
        if (h == 1 && aprs_tx_on && !aprs_tx_locked) {
            aprs_auto_on = 1;
            ic_log("aprs.auto_on");
        }
        if (h)
            aprs_page = 4;
        return;
    }
#endif
    if (aprs_page == 4u) {
        const int h = ui_tx_hit(x, y);
#ifdef IC_CFG_BEACON
#ifdef IC_CFG_IGATE
        if (h == 6) {                       /* [NET]: the APRS NET page */
            aprs_page = UI_NET_PAGE;
            return;
        }
#endif
        if (h == 5) {                       /* [SETTINGS] */
            aprs_page = 7;
            aprs_set_state = 0;
            return;
        }
        if (h == 4) {                       /* [AUTO]: off at once; on only after YES, and only while sending is on */
            if (aprs_auto_on) {
                aprs_auto_on = 0;
                ic_log("aprs.auto_off");
            } else if (aprs_tx_on && !aprs_tx_locked) {
                aprs_page = 6;
            }
            return;
        }
#endif
        if (h == 1) {
            if (aprs_tx_on) {
                aprs_tx_on = 0;             /* send_tick stops a beacon on its way; the worker puts T7 back */
                ic_log("aprs.tx_off");
            } else if (!aprs_tx_locked) {
                aprs_page = 5;
            }
        } else if (h == 2) {
            aprs_tx_req = 1;
        } else if (h == 3) {
            page_close();
        }
        return;
    }
    if (aprs_page == 2u) {
        int h = ic_ui_dialog_hit(x, y);
        if (h == 1) {
            int r = ic_radio_tune(aprs_tune_hz);
            aprs_tune_r = r;
            ic_log_u32("aprs.tune", (uint32_t)r);
            if (r == 0)
                ic_log_u32("aprs.tune_fm", (uint32_t)ic_radio_mode(5, 1));   /* FM, FIL1 */
        }
        if (h)
            page_close();
        return;
    }
    if (aprs_page) {
        if (aprs_page == 1u && ui_detail_map(x, y) && aprs_mem_ok && aprs_sel >= 0 && tab->e[aprs_sel].has_pos) {
            aprs_map_lat = tab->e[aprs_sel].lat_e5 * 100;      /* the map on this station */
            aprs_map_lon = tab->e[aprs_sel].lon_e5 * 100;
            if (aprs_map_z < 4u)
                aprs_map_z = 4u;
            map_open();
            return;
        }
        const int side = ui_detail_side(x, y), step = ui_detail_step(x, y);
        if (step && aprs_mem_ok && aprs_sel >= 0) {
            uint32_t at = 0;
            const uint32_t n = tab->n;
            while (at < n && tab->order[at] != (uint32_t)aprs_sel)
                at++;
            if (at < n && (step < 0 ? at > 0 : at + 1u < n)) {
                at = step < 0 ? at - 1u : at + 1u;
                select_slot(tab->order[at]);
                aprs_detail_top = 0;
                if (tab->e[aprs_sel].unread)
                    read_req = (uint32_t)aprs_sel + 1u;
                if (at < aprs_top)
                    aprs_top = at;
                else if (at >= aprs_top + UI_ROWS)
                    aprs_top = at + 1u - UI_ROWS;
                ic_log_u32("aprs.step", at);
            }
        } else if (side == 3)
            page_close();
        else if (side == 1 && aprs_detail_top > 0)
            aprs_detail_top--;
        else if (side == 2 && aprs_detail_top + UI_DETAIL_SHOWN < aprs_detail_lines)
            aprs_detail_top++;
        return;
    }
    if (aprs_hidden || ic_ui_mode_list_open())
        return;
    const uint32_t n = aprs_mem_ok ? tab->n : 0u;
    switch (ui_hit(x, y, &row)) {
    case UI_HIT_ROW:
        if (aprs_top + row < n)
            select_slot(tab->order[aprs_top + row]);
        break;
    case UI_HIT_DETAIL:
        if (aprs_sel >= 0)
            detail_open();
        break;
    case UI_HIT_MSG:
#if defined(IC_CFG_MSG) && !defined(APRS_NO_MAP)
        msg_open();
        break;
#endif
        /* the newest message to me not opened yet */
        if (aprs_mem_ok && tab->unread)
            for (uint32_t i = 0; i < n; i++)
                if (tab->e[tab->order[i]].unread) {
                    select_slot(tab->order[i]);
                    if (i < aprs_top || i >= aprs_top + UI_ROWS)
                        aprs_top = i;
                    detail_open();
                    break;
                }
        break;
    case UI_HIT_FREQ:
        tune_ask();
        break;
    case UI_HIT_MAP:
        map_open();
        break;
    case UI_HIT_TX:
        page_close();
        ic_input_grab(1);                   /* the page's touches and EXIT are ours */
        aprs_page = 4;
        break;
    case UI_HIT_UP:
        if (aprs_top > 0)
            aprs_top--;
        break;
    case UI_HIT_DOWN:
        if (aprs_top + UI_ROWS < n)
            aprs_top++;
        break;
    default:
        break;
    }
}

/* key.filter: on DETAIL and the question, EXIT goes back; the radio sees no key */
uint32_t on_key(uint32_t k)
{
    static uint32_t prev;
    uint32_t edge = k && k != prev;
    prev = k;
    if (!aprs_page)
        return k;
#ifdef IC_CFG_MSG
    if (edge && k == IC_KEY_EXIT && aprs_page == UI_KB_PAGE) {
        aprs_page = UI_MSG_PAGE;
        return 0;
    }
#endif
    if (edge && k == IC_KEY_EXIT)
        page_close();
    return 0;
}

/* display.flip: does the radio draw where the list is? (as ACARS RX List) */
void on_flip(const uint32_t *next)
{
    if (!aprs_on || aprs_page || !next || !*next || ic_ui_mode_list_open())
        return;
    const uint16_t *fb = (const uint16_t *)*next;
    const uint16_t bg = ic_screen_background(fb);   /* black, or a blue display type */
    uint32_t busy = (uint32_t)ic_ui_two_bands();    /* IC-9700 with dualwatch on: the SUB band is there */
    for (uint32_t y = UI_TOP + 4u; y < IC_SCREEN_H && !busy; y += 24u)
        busy = (uint32_t)ic_screen_row_drawn(fb, y, bg);
    aprs_hidden = busy;
}

void on_launch(void)
{
    if (aprs_on) {
        page_close();
        send_stop();
        aprs_tx_on = 0;
#ifdef IC_CFG_IGATE
        aprs_net_on = 0;
        aprs_net_igate = 0;
#endif
#ifdef IC_CFG_BEACON
        aprs_auto_on = 0;
#endif
        aprs_want = 2u;
    } else {
        aprs_want = 1u;
        ic_ui_band_notice("APRS");             /* two bands shown: 3 s of why the list is not */
    }
}

void on_stop(void)
{
    send_stop();
    aprs_tx_on = 0;
#ifdef IC_CFG_IGATE
    aprs_net_on = 0;
    aprs_net_igate = 0;
#endif
#ifdef IC_CFG_BEACON
    aprs_auto_on = 0;
#endif
    page_close();
    aprs_want = 2u;
    aprs_on = 0;
    ic_log("aprs.stop_for_swap");
}
