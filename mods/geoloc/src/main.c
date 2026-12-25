/* D-3: the geoloc module on the radio — the position screen, the
 * latitude/longitude entry screen, and the SD-card settings file.
 *
 * Reads the position tables (tools/geodata/README.md) from the SD card,
 * C:\IC-705\GEO, with geotab.c (D-1, unmodified), and shows the answer on
 * a full-screen overlay (ui.c). The latitude/longitude comes from a file
 * on the card, C:\IC-705\GEO\GEOLOC.CFG, when present; otherwise from the
 * build-time settings (IC_CFG_LAT / IC_CFG_LON). The entry screen writes
 * the file and re-queries. Nothing is written to the radio's EEPROM; only
 * the one settings file on the card is written.
 *
 * The query is also logged once, in this form (numbers are 8 hex digits;
 * the label prefix is "geo."), so the D-2 test still applies:
 *
 *   geo.ok=00000001            the query succeeded
 *   geo.muni=00004ef6         muni_code (has_muni; 0 = none)
 *   geo.jcc 0914              JCC (text); bare "geo.jcc" when has_muni is 0
 *   geo.th=00000001           has_town
 *   geo.thi=00000004          town_key >> 32
 *   geo.tlo=b4d94cb8         town_key & 0xffffffff (together: the 11-digit key)
 *   geo.zs=00000001           number of SOTA zones containing the point
 *   geo.zp=00000001           number of POTA zones containing the point
 *   geo.sz0 JA/NN-195         SOTA zone ref, per index (up to 8)
 *   geo.pz0 JP-0123           POTA zone ref, per index (up to 8)
 *   geo.ms=00000000           ui.tick periods between query start and end
 *
 * While the tables cannot be read (no card, no GEO folder, or the SD file
 * task is not up yet), the worker logs one line per second:
 *
 *   geo.err=00000001          -error, 1 = GEOTAB_ERR_IO
 *   geo.try=00000001         attempt number
 *
 * and retries; the screen shows the error in words (ui.c).
 */

#include <ic705.h>
#include <string.h>
#include "geotab.h"
#include "geoloc_ui.h"
#include "geofmt.h"

static uint8_t geo_mem[16384];   /* >= GEOTAB_MIN_MEM (12308) */
static struct geotab geo;
struct geotab_result geo_res;   /* the last query's answer (ui.c reads it) */

/* the current point (degrees * 1e7) and the last error (0 = ok). ui.c
 * reads these; only the worker writes them. */
long long geo_lat_e7, geo_lon_e7;
volatile uint32_t geo_err;      /* 0 = ok, else -error of geotab_open/query */
volatile uint32_t geo_point_src; /* 0 = settings, 1 = the SD file (CFG),
                                  * 2 = the GPS fix (D-4), 3 = the entry
                                  * screen (manual; for this power-on), 4 =
                                  * typed into the radio (MY Position) */
volatile uint32_t geo_requery;  /* entry screen: a new point was confirmed */
long long geo_req_lat, geo_req_lon; /* ... this one (ui.c confirm_point writes
                                  * it, then sets geo_requery; the worker
                                  * copies it to the current point) */
volatile uint32_t geo_manual;   /* entry confirmed this power-on: the GPS
                                  * does not re-query over the manual point */
volatile uint32_t geo_gps_nofix; /* setting on, but the GPS has no fix now
                                  * (the screen shows "GPS--") */

static volatile uint32_t tick_n;      /* ui.tick count */
static volatile uint32_t tick_start;  /* ui.tick count at query start */
static uint32_t query_ticks;          /* ui.tick periods the query took */
static uint32_t attempt;
static int started;                  /* worker thread requested */
/* the GPS (D-4): one read per second (20 x 50 ms), the last fix used
 * for a query, and the last geo_point_src that was logged (geo.src). */
static uint32_t my_n;               /* the same for the radio's MY Position */
static uint32_t gps_n;              /* worker loop count (mod 20) */
static int gps_have;                /* a fix has been used for a query */
static long long gps_lat_e7, gps_lon_e7;
static uint32_t src_last;           /* the last geo_point_src logged */
static int src_have;
static uint32_t retry_n;            /* worker loop count while a query's read error stands */

/* ---- the file adapter ------------------------------------------------
 * geotab.c wants eight simultaneous handles, but the SDK keeps at most
 * two files open (IC_FILES in sdk/src/runtime.c). Each geotab handle is
 * mapped to its SD path here; the SDK file is opened on the first seek
 * and closed when another file must be opened and both SDK slots are
 * full (least recently used). geotab.c's access order never needs more
 * than two open files: the query reads one table at a time, and the
 * zone search reads exactly two (a point file and its zone file).
 *
 * The one settings file (GEOLOC.CFG) is NOT one of the eight; it is
 * opened/closed by geo_read_cfg / geo_save_cfg, and adapter_flush()
 * closes the table files first, because the card keeps two files open
 * at once and the settings file is the third.
 */

#define PATH_MAX 48

struct fslot {
    int used;                 /* geotab_open has been called */
    char path[PATH_MAX];     /* C:\IC-705\GEO\XXXX.BIN */
    int fh;                  /* ic_file_open handle, or -1 */
    uint32_t lru;
};

static struct fslot FS[8];
static uint32_t lru_seq;

static void up(char *p)
{
    for (; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p -= 32;
}

/* geotab's "GEO/muniqt.bin" -> "C:\IC-705\GEO\MUNIQT.BIN". The input
 * must have exactly one '/': dir and name, both without further '/'. */
static int conv_path(const char *in, char *out, int out_len)
{
    const char *sl = 0;
    int ns = 0;
    for (const char *p = in; *p; p++)
        if (*p == '/') {
            sl = p;
            ns++;
        }
    if (ns != 1)
        return -1;
    const char *dir = in;
    const char *dir_end = sl;
    const char *name = sl + 1;
    int n = 0;
    const char *pre = "C:\\IC-705\\";
    while (*pre)
        out[n++] = *pre++;
    for (; dir < dir_end; dir++)
        out[n++] = *dir;
    out[n++] = '\\';
    for (; *name; name++)
        out[n++] = *name;
    out[n] = 0;
    up(out);
    return (int)n + 1 > out_len ? -1 : 0;
}

static int gopen(const char *path, void *ctx)
{
    (void)ctx;
    for (int i = 0; i < 8; i++) {
        if (FS[i].used)
            continue;
        if (conv_path(path, FS[i].path, PATH_MAX) < 0)
            return -1;
        FS[i].used = 1;
        FS[i].fh = -1;
        return i;
    }
    return -1;
}

static int gseek(int h, unsigned long off, void *ctx)
{
    (void)ctx;
    if (h < 0 || h >= 8)
        return -1;
    struct fslot *s = &FS[h];
    if (!s->used)
        return -1;
    if (s->fh < 0) {
        int open_n = 0;
        for (int i = 0; i < 8; i++)
            if (FS[i].fh >= 0)
                open_n++;
        if (open_n >= 2) {                /* both SDK slots are used */
            int victim = -1;
            for (int i = 0; i < 8; i++) {
                if (i == h || FS[i].fh < 0)
                    continue;
                if (victim < 0 || FS[i].lru < FS[victim].lru)
                    victim = i;
            }
            if (victim >= 0) {
                ic_file_close(FS[victim].fh);
                FS[victim].fh = -1;
            }
        }
        s->fh = ic_file_open(s->path, 0);
        if (s->fh < 0)
            return -1;
    }
    if (ic_file_seek(s->fh, (uint32_t)off) < 0)
        return -1;
    s->lru = ++lru_seq;
    return 0;
}

static int gread(int h, void *buf, unsigned len, void *ctx)
{
    (void)ctx;
    if (h < 0 || h >= 8 || !FS[h].used || FS[h].fh < 0)
        return -1;
    int n = ic_file_read(FS[h].fh, buf, len);
    if (n < 0)
        return -1;
    FS[h].lru = ++lru_seq;
    return n;
}

static void gclose(int h, void *ctx)
{
    (void)ctx;
    if (h < 0 || h >= 8 || !FS[h].used)
        return;
    if (FS[h].fh >= 0) {
        ic_file_close(FS[h].fh);
        FS[h].fh = -1;
    }
    FS[h].used = 0;
}

/* Close the table files' SDK handles (the geotab slots keep their path and
 * the used flag; the SDK file is reopened on the next seek). This frees
 * both SDK slots so the settings file (the third) can be opened. */
static void adapter_flush(void)
{
    for (int i = 0; i < 8; i++)
        if (FS[i].fh >= 0) {
            ic_file_close(FS[i].fh);
            FS[i].fh = -1;
        }
}

static const struct geotab_file geofile = {
    .open = gopen, .read = gread, .seek = gseek, .close = gclose,
};

/* ---- the settings file ------------------------------------------------
 * C:\IC-705\GEO\GEOLOC.CFG, an append-only journal: one line per save,
 * "<lat_e7> <lon_e7>" (signed base-10 integers, degrees * 10^7), a line
 * feed. The reader takes the LAST valid line; older lines are ignored.
 * The SDK file API has no overwrite/delete/truncate (modes: 0 read,
 * 1 create-new, 2 append), so the file only grows; that is fine, the
 * reader keeps the tail.
 */

#define CFG_PATH "C:\\IC-705\\GEO\\GEOLOC.CFG"   /* the earlier file: read once (D-5c) */
#define SET_PATH "C:\\IC-705\\GEOLOC.SET"       /* [module] short = "GEOLOC" */

/* Parse "<lat> <lon>" (signed base-10) from the tail. Each line is
 * "<lat> <lon>"; the LAST line that has exactly two integers wins
 * (the older lines are ignored, the file is an append-only journal
 * that ends in a line break). Returns 0 ok, -1 none found. */
static int parse_cfg_tail(const char *s, long long *lat, long long *lon)
{
    long long last_lat = 0, last_lon = 0;
    int have = 0;
    const char *ls = s;
    for (;;) {
        const char *le = ls;
        while (*le != 0 && *le != '\n')
            le++;
        /* one line: [ls, le) */
        int a = 0, b = 0, neg_a = 0, neg_b = 0;
        long long va = 0, vb = 0;
        int field = 0;
        int ok = 1;
        for (const char *q = ls; q < le; q++) {
            char c = *q;
            if (c == ' ' || c == '\t') {
                if (field < 2)
                    field++;
            } else if (c == '-' && *q == '-') {
                if (field == 0) neg_a = 1;
                else if (field == 1) neg_b = 1;
            } else if (c >= '0' && c <= '9') {
                int d = c - '0';
                if (field == 0) { a = 1; va = va * 10 + d; }
                else if (field == 1) { b = 1; vb = vb * 10 + d; }
            } else {
                ok = 0;            /* an unexpected character: not a point */
                break;
            }
        }
        if (a && b && ok) {
            last_lat = neg_a ? -va : va;
            last_lon = neg_b ? -vb : vb;
            have = 1;
        }
        if (*le == 0)
            break;
        ls = le + 1;
    }
    if (!have)
        return -1;
    *lat = last_lat;
    *lon = last_lon;
    return 0;
}

/* Read the last line of the earlier settings file GEOLOC.CFG. Returns 0
 * ok, -1 no file or no valid line. D-5c: the file is only read (carried
 * over once into GEOLOC.SET, get_query_point) and never written; the D-3b
 * line cap is gone with the writer. */
static int geo_read_cfg(long long *lat, long long *lon)
{
    adapter_flush();
    int fh = ic_file_open(CFG_PATH, 0);
    if (fh < 0)
        return -1;
    /* keep the tail: a line is at most 24 bytes, so 512 holds the last
     * several saves. Read in 256-byte chunks, discarding the head. */
    char tail[512];
    int tlen = 0;
    char chunk[256];
    for (;;) {
        int n = ic_file_read(fh, chunk, sizeof chunk);
        if (n <= 0)
            break;
        if (tlen + n > (int)sizeof tail - 1) {
            int keep = (int)sizeof tail - 1 - n;
            if (keep < 0)
                keep = 0;
            memmove(tail, tail + tlen - keep, keep);
            tlen = keep;
        }
        memcpy(tail + tlen, chunk, n);
        tlen += n;
    }
    tail[tlen] = 0;
    ic_file_close(fh);
    return parse_cfg_tail(tail, lat, lon);
}

/* degrees*1e7 as the setting's text, "-138.2124444" (7 decimals) */
static void e7_text(char *p, long long v)
{
    if (v < 0) {
        *p++ = '-';
        v = -v;
    }
    char t[12];
    int n = 0;
    uint32_t ip = (uint32_t)(v / 10000000LL), fp = (uint32_t)(v % 10000000LL);
    do { t[n++] = (char)('0' + ip % 10u); ip /= 10u; } while (ip);
    while (n)
        *p++ = t[--n];
    *p++ = '.';
    for (uint32_t d = 1000000u; d; d /= 10u)
        *p++ = (char)('0' + fp / d % 10u);
    *p = 0;
}

/* D-5c: the confirmed point into the run-time settings (lat, lon), and
 * GEOLOC.SET written: ic_settings_save writes the whole file at once and
 * closes it. The table files are closed first (the
 * card keeps two files open). Returns 0 ok. */
static int geo_save_cfg(long long lat, long long lon)
{
    char t[20];
    adapter_flush();
    e7_text(t, lat);
    if (!ic_setting_set("lat", t))
        return -1;
    e7_text(t, lon);
    if (!ic_setting_set("lon", t))
        return -1;
    return ic_settings_save() ? 0 : -1;
}

/* log geo.src when the point's source changes (not on every assignment) */
static void src_log(void)
{
    if (!src_have || src_last != geo_point_src) {
        src_have = 1;
        src_last = geo_point_src;
        ic_log_u32("geo.src", geo_point_src);
    }
}

/* ---- the query point and the settings ---------------------------------
 * D-5c: the run-time settings. The
 * build's values (module.toml [[settings]]) are the defaults; the file
 * GEOLOC.SET overrides them, read here once the card is up. The first time
 * (no GEOLOC.SET yet) the earlier GEOLOC.CFG's point is carried over once
 * and saved as GEOLOC.SET (the CFG file is left on the card, as FT8 does
 * with FT8.CFG). The point counts as the settings file's (tag "CFG") when
 * it differs from the build's. Afterwards the GPS (D-4) may take over in
 * the worker loop, and the entry screen wins over both for this power-on.
 * The strings are parsed by parse_deg (geofmt.c), as the entry screen's. */
int32_t geo_set_gps = IC_CFG_GPS, geo_set_near_n = IC_CFG_NEAR_N,
        geo_set_open_key = IC_CFG_OPEN_KEY, geo_set_style = IC_CFG_STYLE;

static int file_exists(const char *path)
{
    int f = ic_file_open(path, 0);
    if (f < 0)
        return 0;
    ic_file_close(f);
    return 1;
}

static int get_query_point(long long *lat_e7, long long *lon_e7)
{
    adapter_flush();
    int have = file_exists(SET_PATH);
    ic_log_u32("geo.set_lines", (uint32_t)ic_settings_load());
    if (!have && geo_read_cfg(lat_e7, lon_e7) == 0) {
        char t[20];
        e7_text(t, *lat_e7);
        int ok = ic_setting_set("lat", t);
        e7_text(t, *lon_e7);
        ok &= ic_setting_set("lon", t);
        ic_log_u32("geo.cfg_carried_over", ok ? (uint32_t)ic_settings_save() : 0u);
    }
    /* a radio without the GPS functions (gps.read is optional): the point is the settings' or the
     * entry screen's, and no "GPS--" is shown */
    geo_set_gps = ic_has("gps.read") ? ic_setting_int("gps") : 0;
    geo_set_near_n = ic_setting_int("near_n");
    geo_set_open_key = ic_setting_int("open_key");
    geo_set_style = ic_setting_int("style");
    const char *la = ic_setting_str("lat"), *lo = ic_setting_str("lon");
    geo_point_src = (strcmp(la, IC_CFG_LAT) || strcmp(lo, IC_CFG_LON)) ? 1u : 0u;
    src_log();
    if (parse_deg(la, lat_e7) != 0 || parse_deg(lo, lon_e7) != 0)
        return -1;
    /* the settings file is free text: a latitude or longitude that is none
     * (the entry screen checks the same before it saves) is a bad setting */
    return *lat_e7 < -900000000LL || *lat_e7 > 900000000LL ||
           *lon_e7 < -1800000000LL || *lon_e7 > 1800000000LL ? -1 : 0;
}

/* ---- the result, to the log -------------------------------------------- */

/* "geo.<z>" + the index, as a label (no snprintf) */
static void zone_label(char *p, char z, int i)
{
    *p++ = 'g'; *p++ = 'e'; *p++ = 'o'; *p++ = '.';
    *p++ = z; *p++ = 'z'; *p++ = '0' + i; *p = 0;
}

static void log_zone(char *label, char z, int i, const char *val)
{
    zone_label(label, z, i);
    log_kv(label, val);
}

/* label, then " " + value when the value is not empty, as one log line
 * (snprintf is not available) */
void log_kv(const char *label, const char *val)
{
    char line[64];
    int i = 0;
    while (*label && i < 63)
        line[i++] = *label++;
    if (*val) {
        line[i++] = ' ';
        while (*val && i < 63)
            line[i++] = *val++;
    }
    line[i] = 0;
    ic_log(line);
}

static void log_result(void)
{
    char label[16];
    ic_log("geo.ok=00000001");
    ic_log_u32("geo.muni", geo_res.has_muni ? geo_res.muni_code : 0);
    log_kv("geo.jcc", geo_res.has_muni ? geo_res.jcc : "");
    ic_log_u32("geo.th", (uint32_t)geo_res.has_town);
    ic_log_u32("geo.thi", (uint32_t)(geo_res.has_town ? geo_res.town_key >> 32 : 0));
    ic_log_u32("geo.tlo", (uint32_t)(geo_res.has_town ? geo_res.town_key : 0));
    ic_log_u32("geo.zs", (uint32_t)geo_res.n_sota_zone);
    ic_log_u32("geo.zp", (uint32_t)geo_res.n_pota_zone);
    for (int i = 0; i < geo_res.n_sota_zone && i < 8; i++)
        log_zone(label, 's', i, geo_res.sota_zone[i]);
    for (int i = 0; i < geo_res.n_pota_zone && i < 8; i++)
        log_zone(label, 'p', i, geo_res.pota_zone[i]);
    ic_log_u32("geo.ms", query_ticks);
}

/* one query: set geo_err / query_ticks, log geo.err on failure or the
 * result on success, and return the query code (the caller logs geo.try on
 * a failed first-open retry) */
static int run_query(long long lat, long long lon)
{
    int rq = geotab_query(&geo, lat, lon, &geo_res);
    /* D-5c: the table files are closed after each query (reopened on the
     * next one): the SDK has two file slots, and the SD loader must be
     * able to open a module's file while this module still runs (it checks
     * the new file before it stops this one) */
    adapter_flush();
    query_ticks = tick_n - tick_start;
    if (rq != GEOTAB_OK) {
        geo_err = (uint32_t)(-rq);
        ic_log_u32("geo.err", (uint32_t)(-rq));
    } else {
        geo_err = 0;
        log_result();
    }
    return rq;
}

/* ---- the worker thread -------------------------------------------------- */

static void worker(void *arg)
{
    (void)arg;
    long long lat_e7, lon_e7;

    int opened = 0;     /* geotab_open has succeeded (the tables stay open) */

    if (!geo_ui_init())
        return;

    /* One loop for every state, so the screen (the position, the entry,
     * or the error, ui.c) is drawn while the tables are opened, queried,
     * and re-queried. The error is on the screen as well as in the log
     * (design e), so no path below returns: a failed open is retried at
     * the D-2 pace (one try per second, the draw in the branch keeps the
     * screen up to date) and a failed query keeps the error on the screen
     * until the next try succeeds (a confirmed entry re-queries). */
    for (;;) {
        /* D-5c: another module was chosen in the launcher (SD builds):
         * close the table files and return; the
         * resident part hides the overlay, drops the input grab and takes
         * the memory back. Nothing of the radio's own settings was changed
         * (the module only reads the GPS and draws), so nothing is put
         * back: there is no [launcher] stop function. */
        if (ic_module_stopping()) {
            if (opened)
                geotab_close(&geo);
            adapter_flush();
            ic_log("geo.stopped");
            return;
        }
        if (!opened) {
            attempt++;
            tick_start = tick_n;
            int ro = geotab_open(&geo, "GEO", &geofile, geo_mem, sizeof(geo_mem));
            if (ro != GEOTAB_OK) {
                geotab_close(&geo);    /* reset the adapter slots for the next try */
                /* geo_ui_update below: ui.c draws nothing while the same
                 * error stays on the screen (one try a second) */
                geo_err = (uint32_t)(-ro);
                ic_log_u32("geo.err", (uint32_t)(-ro));
                ic_log_u32("geo.try", attempt);
                geo_ui_update();
                geo_ui_draw();
                ic_sleep_ms(1000);
                continue;
            }
            opened = 1;
            /* the point: the settings file (now that the card is up),
             * else the build-time settings. The settings file is the
             * third file, so the table files are flushed first and
             * reopened on the next query. A bad point keeps the error
             * on the screen; a confirmed entry (geo_requery) re-queries. */
            if (get_query_point(&lat_e7, &lon_e7) != 0) {
                ic_log("geo.bad settings");
                geo_err = (uint32_t)4;
            } else {
                geo_lat_e7 = lat_e7;
                geo_lon_e7 = lon_e7;
                if (run_query(lat_e7, lon_e7) != GEOTAB_OK)
                    ic_log_u32("geo.try", attempt);
            }
            geo_ui_update();
        } else if (geo_requery) {
            geo_requery = 0;
            /* the entered point was set by the entry screen: it wins over
             * the GPS for this power-on (D-4), and is still saved to
             * GEOLOC.CFG as before */
            geo_manual = 1;
            geo_point_src = 3;
            src_log();
            lat_e7 = geo_req_lat;
            lon_e7 = geo_req_lon;
            geo_lat_e7 = lat_e7;
            geo_lon_e7 = lon_e7;
            if (geo_save_cfg(lat_e7, lon_e7) != 0)
                ic_log("geo.cfg fail");
            tick_start = tick_n;
            run_query(lat_e7, lon_e7);
            geo_ui_update();
        }
        /* the GPS (D-4): one read per second (20 x 50 ms), while the
         * tables are open, the setting is on, and no manual point is set
         * for this power-on. A fix (the first one, or one 100 m or more
         * from the last queried fix) re-queries; without a fix the last
         * point stays, and the screen shows "GPS--". The fix is NOT
         * saved to GEOLOC.CFG. */
        if (opened && geo_set_gps == 1 && !geo_manual && (gps_n++ % 20u) == 0u) {
            struct ic_gps_fix f;
            int nofix_before = geo_gps_nofix;
            if (ic_gps_fix(&f) == 1) {
                geo_gps_nofix = 0;
                if (!gps_have ||
                    geo_dist_m(f.lat_e7, f.lon_e7, gps_lat_e7, gps_lon_e7) >= 100.0) {
                    gps_have = 1;
                    gps_lat_e7 = f.lat_e7;
                    gps_lon_e7 = f.lon_e7;
                    geo_lat_e7 = f.lat_e7;
                    geo_lon_e7 = f.lon_e7;
                    geo_point_src = 2;
                    src_log();
                    ic_log("geo.gpsq");
                    tick_start = tick_n;
                    run_query(f.lat_e7, f.lon_e7);
                    geo_ui_update();
                }
            } else {
                geo_gps_nofix = 1;
            }
            if (geo_gps_nofix != nofix_before)
                geo_ui_update();
        }
        /* the position typed into the radio's own menu (IC-9700; -1 on a radio without one), where
         * nobody chose a point here: in place of the build's, once a second as the GPS. With the GPS
         * setting on, while there is no fix (a radio whose receiver is an extra may have none) */
        if (opened && (geo_set_gps != 1 || geo_gps_nofix) && !geo_manual && (geo_point_src == 0u || geo_point_src == 4u)
            && (my_n++ % 20u) == 0u) {
            int32_t la, lo;
            if (ic_my_position(&la, &lo) == 1 && (geo_point_src == 0u || la != geo_lat_e7 || lo != geo_lon_e7)) {
                geo_lat_e7 = la;
                geo_lon_e7 = lo;
                geo_point_src = 4;
                src_log();
                tick_start = tick_n;
                run_query(la, lo);
                geo_ui_update();
            }
        }
        /* A query that could not read the card (geo_err 1: the card is out)
         * is tried again once a second with the same point, as the open is.
         * Without this the error stayed until the GPS had moved another
         * 100 m, and for good when the GPS is not used (the entry screen is
         * not seen behind the error). A damaged table (the other errors)
         * is not read again and again; geo_err 1 while opened is always a
         * query's (a bad setting is 4). */
        if (opened && geo_err == 1u && (++retry_n % 20u) == 0u) {
            tick_start = tick_n;
            run_query(geo_lat_e7, geo_lon_e7);
            geo_ui_update();
        }
        /* the table stays open between queries (the first-mesh directories
         * are in RAM; the files are opened/closed on demand by the
         * adapter). A confirmed entry re-queries; the screen is drawn
         * every pass. */
        geo_ui_draw();
        ic_sleep_ms(50);
    }
}

/* ---- the hooks ----------------------------------------------------------- */

/* [launcher] entry (ui.tick), D-5c: chosen in the launcher. It may come
 * right after the module was loaded, before the worker has opened the
 * overlay, so it only sets a flag; the worker opens the position screen
 * when it is ready (ui.c geo_ui_draw). The open key still opens it too. */
volatile uint32_t geo_launch_req;

void on_launch(void)
{
    geo_launch_req = 1;
}

void on_tick(void)
{
    tick_n++;
    if (started)
        return;
    if (ic_thread_start(worker, 0, 16384))
        started = 1;
}
