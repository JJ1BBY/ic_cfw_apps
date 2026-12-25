/* D-3: the geoloc position screen, the latitude/longitude entry screen, and
 * the key handling.
 *
 * One full-screen overlay buffer (ic_overlay_open(0, 272)), like mods/ft8
 * (MIT). CLUT1 = one bit per pixel = exactly two colours: CLUT[0] is the
 * background, CLUT[1] the foreground. The background is opaque black
 * (hides the radio's screen) and the foreground is white; the design
 * sample's red is not representable in two colours, so it becomes white.
 * Only the worker thread draws (geo_ui_draw); the key handler (on_key, the
 * key.filter hook, called from the key-scan task) changes state and asks
 * for a redraw.
 *
 * Layout (D-0 design, answer to D-0 section 4): 15 rows of scale 2
 * (12 x 16 px, 40 characters) + 2 rows of scale 1 (6 x 8 px, 80
 * characters) = 15*16 + 2*8 = 256 px <= 272 px.
 *
 * Three screen modes:
 *   SCR_NONE  the overlay is hidden (the radio's screen shows)
 *   SCR_POS   the position (the query's answer)
 *   SCR_ENTRY the point entry, reached from SCR_POS with FUNCTION; the
 *             edited field (ent_field) is LAT, LON, or the 6-character
 *             grid (the project locator, e.g. "PM95ex"), cycled by L/L
 * A failed query (the tables cannot be read, or a table is corrupt) shows
 * the error screen instead of the position.
 *
 * D-5b: two styles. With the colour layer (ic_gfx_colors() == 256) and the
 * setting style = 1 (the default), the screens are drawn in the radio's own
 * style (: the title bar, the list rows, the side buttons,
 * the keyboard keys, the GPS position screen's compass of 3.9) with the
 * radio's font (ic_text). Otherwise (the plain two-colour layer, or
 * style = 0) the D-3 screens above, unchanged. The position screen in
 * colour has pages: 1 = the point and the compass (the bearing to the
 * first near point), 2.. = the zones and the near points, 4 rows a page;
 * the MULTI dial and the side buttons turn the pages.
 *
 * What is drawn again, in the radio's style (the radio, 2026-12-03: every
 * tap cleared the screen and the text came back string by string):
 *   the whole screen (dirty): the screen opens, another screen (position /
 *       entry / error), another page, another field of the entry (the keys
 *       change), the launcher's list has closed
 *   the side buttons (side_dirty): a press or release that turns no page
 *   the entry's parts (ent_dirty): the key under the finger, the value or
 *       the grid's characters that an edit changed, the mark -- only those
 *       that differ from what is shown (c_entry)
 *   the position's parts (geo_ui_update, the worker: a new answer): the
 *       lines, the compass and the list rows that differ (c_pos); nothing
 *       at all while the entry screen or the same error is shown
 * The plain two-colour style draws the whole screen every time.
 */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "ic705.h"
#include "ic705_radio.h"
#include "ic705_ui.h"
#include "geotab.h"
#include "geoloc_ui.h"
#include "geofmt.h"

#define SCR_NONE  0u
#define SCR_POS   1u
#define SCR_ENTRY 2u

#define BLACK 0xFF000000u
#define WHITE 0xFFFFFFFFu

#define ROW_H 16u                 /* scale-2 row height (px) */
#define ROW0_Y 0u
#define FOOT0_Y 240u              /* the two scale-1 footer rows */
#define FOOT1_Y 248u

static volatile uint32_t scr;             /* SCR_* */
static volatile uint32_t dirty = 1, ok;  /* overlay open / must redraw */

/* entry state (ui.c). The point being edited, separate from the current
 * point in main.c, so a cancelled entry does not change it.
 *
 * Three ways in, one point:
 *  - the value (ent_lat / ent_lon, e7) and its cursor digit (ent_cur,
 *    0..9 = 10^0 .. 10^9): the panel keys edit it (AF/MULTI move the
 *    cursor, RIT/PBT switch the field, MIC_UP/DOWN adjust the cursor
 *    digit) and the open key confirms it (D-3).
 *  - the text (ent_lat_s / ent_lon_s, "35.98256"): the touch buttons
 *    (D-3b) type it from the most significant digit; OK parses it to
 *    e7, range-checks it (lat +/-90, lon +/-180), and if it is in range
 *    hands it to the value and confirms it exactly like the open key.
 *  - ent_field (0 = LAT, 1 = LON, 2 = GRID) is shared by all three ways;
 *    L/L (the key RIT/PBT or the touch button) cycles LAT -> LON -> GRID.
 *  - GRID (D-3c): the field is the 6-character project locator of the
 *    point the entry was opened with (grid, grid_cur = the cursor, 0..5).
 *    The touch buttons are < > + - (the cursor / the character under it,
 *    within the field's character set, wrap at the ends), OK converts the
 *    grid to the cell centre (grid_to_latlon) and confirms like the text
 *    OK, ESC cancels.  The panel keys act on the LAT/LON values as before. */
static long long ent_lat, ent_lon;
static char ent_lat_s[16], ent_lon_s[16];
static char grid[7];                     /* GRID: the locator + NUL */
static uint32_t grid_cur;                /* GRID cursor, 0..5 */
static uint32_t ent_field;               /* 0 = LAT, 1 = LON, 2 = GRID */
static uint32_t ent_cur;                 /* cursor digit, 0..9 (10^0 .. 10^9, e7) */
static uint32_t ent_range;               /* 1: OUT OF RANGE is on the screen */
static uint32_t grid_bad;                /* 1: BAD GRID is on the screen */

/* the point the entry screen was opened with (D-3c): the GRID field's
 * initial value is this point's locator, so it is kept separate from the
 * edited value (which the panel keys change before the entry is saved). */
static long long open_lat, open_lon;

/* a real latitude/longitude (lat +/-90, lon +/-180, e7); the entry's
 * confirm (the text OK and the grid OK) range-checks with this */
static int in_range(long long lat, long long lon)
{
    return lat >= -900000000LL && lat <= 900000000LL &&
           lon >= -1800000000LL && lon <= 1800000000LL;
}

/* the touch buttons (entry screen, the lower half). 8 columns x 2 rows,
 * each 60 x 32 px (>= 40 x 32, the panel is 480 x 272):
 *   row 1: 0 1 2 3 4 5 6 7        row 0, y 140..171
 *   row 2: 8 9 . - DEL L/L OK ESC row 1, y 180..211
 * button i is column i%8, row i/8, at x 60*(i%8) .. +60.
 * BTN_NONE = no button at that point. */
enum {
    BTN_0 = 0,          /* BTN_0 .. BTN_0+9: the digits 0..9 */
    BTN_DOT = 10, BTN_DASH = 11, BTN_DEL = 12, BTN_FIELD = 13,
    BTN_OK = 14, BTN_ESC = 15, BTN_NONE = 16,
    /* the GRID field's touch buttons (D-3c): the same two-row, 8-column
     * layout as the text buttons, but only seven are active; every other
     * cell (row 0, and column 7 of row 1) is empty and does nothing:
     *   row 0 y 140: <   >   +   -   (empty) (empty) (empty) (empty)
     *   row 1 y 180: L/L OK  ESC  (empty) (empty) (empty) (empty) (empty) */
    BTN_LT = 17, BTN_GT = 18, BTN_PLUS = 19, BTN_MINUS = 20,
};

/* main.c, from geoloc_ui.h */
extern volatile uint32_t geo_requery;    /* set here, worked by the worker */
extern long long geo_req_lat, geo_req_lon; /* the confirmed point, for the worker */
extern long long geo_lat_e7, geo_lon_e7; /* the current point (the worker writes it) */

/* ---- text helpers (no snprintf) ------------------------------------- */

static char *put_u(char *p, uint32_t v, int width)
{
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
    while (n < width) t[n++] = ' ';
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

/* append one character to a NUL-terminated string */
static void app1(char *s, char c)
{
    int n = strlen(s);
    s[n] = c;
    s[n + 1] = 0;
}

/* a signed E7 integer as "+DDDDDDDDD" / "-DDDDDDDDD" (sign always shown) */
static char *put_e7(char *p, long long v)
{
    char t[12];
    int n = 0;
    uint32_t a = (uint32_t)(v < 0 ? -v : v);
    do { t[n++] = (char)('0' + a % 10u); a /= 10u; } while (a && n < 10);
    t[n++] = v < 0 ? '-' : '+';
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

/* the touch buttons (entry screen, the lower half). 8 columns x 2 rows,
 * each 60 x 32 px (>= 40 x 32, the panel is 480 x 272). Row 0 is y 140..171,
 * row 1 is y 180..211, column c is x 60c..60c+59. Returns the button number
 * or BTN_NONE when (x, y) is not on a button. In the GRID field the same
 * two rows hold the seven grid buttons (row-major, the rest empty):
 *   row 0: < > + -
 *   row 1: L/L OK ESC */
static uint32_t col;                      /* 1: this frame in the radio's style (D-5b) */

static int touch_to_button(uint32_t x, uint32_t y)
{
    /* the radio's style: the keys are 43 high,
     * row 0 y 128..170, row 1 y 176..218; the same columns */
    uint32_t y0 = col ? 128u : 140u, h = col ? 43u : 32u, pitch = col ? 48u : 40u;
    if (y < y0 || y >= y0 + 2u * pitch)
        return BTN_NONE;
    uint32_t off = y - y0;
    uint32_t r = off / pitch;
    if (off % pitch >= h)
        return BTN_NONE;
    uint32_t c = x / 60u;
    if (c >= 8u)
        return BTN_NONE;
    if (ent_field == 2) {              /* GRID: the seven buttons */
        static const uint32_t gb[2][8] = {
            { BTN_LT, BTN_GT, BTN_PLUS, BTN_MINUS,
              BTN_NONE, BTN_NONE, BTN_NONE, BTN_NONE },
            { BTN_FIELD, BTN_OK, BTN_ESC,
              BTN_NONE, BTN_NONE, BTN_NONE, BTN_NONE, BTN_NONE },
        };
        return (int)gb[r][c];
    }
    return (int)(r * 8u + c);
}

/* one button: a 1px ink outline and the label centred (scale 1, 6 x 8 px)
 * in the 60 x 32 cell at (x, y). */
static void draw_button(uint32_t x, uint32_t y, const char *label)
{
    ic_overlay_paint(x, y, 60u, 1u, 1);
    ic_overlay_paint(x, y + 31u, 60u, 1u, 1);
    ic_overlay_paint(x, y, 1u, 32u, 1);
    ic_overlay_paint(x + 59u, y, 1u, 32u, 1);
    uint32_t n = strlen(label);
    ic_overlay_print(x + (60u - 6u * n) / 2u, y + 12u, label, 1, 1);
}

/* the locator as a text, for the position screen's row 0 */
static void put_loc(char *p, long long lat_e7, long long lon_e7)
{
    latlon_to_grid(lat_e7, lon_e7, p);
}

/* enter the GRID field: the locator of the point the entry was opened
 * with, the cursor at the first character; the grid is logged ("geo.grid
 * PM95ex") so the test can read it. */
static void enter_grid_field(void)
{
    latlon_to_grid(open_lat, open_lon, grid);
    grid_cur = 0;
    log_kv("geo.grid", grid);
}

/* the grid field's character sets (D-3c): positions 0..1 'A'..'R',
 * 2..3 '0'..'9', 4..5 'a'..'x'; + moves one forward, - one back, wrap at
 * the ends ('R' + 1 = 'A', 'a' - 1 = 'x'). */
static void grid_step(uint32_t pos, int dir)
{
    const char *set = (pos < 2) ? "ABCDEFGHIJKLMNOPQR"
                                : (pos < 4) ? "0123456789"
                                             : "abcdefghijklmnopqrstuvwx";
    int n = (int)strlen(set);
    int i = (int)(grid[pos] - set[0]);
    if (i < 0) i = 0;                /* a character outside the set: to the first */
    if (i >= n) i = n - 1;
    i = (i + dir + n) % n;
    grid[pos] = set[i];
}

/* is the point's reference one of the containing zones' references? */
static int in_zone(const char zone[GEOTAB_ZONE_MAX][17], int n, const char *ref)
{
    for (int i = 0; i < n && i < GEOTAB_ZONE_MAX; i++)
        if (!strcmp(zone[i], ref))
            return 1;
    return 0;
}

/* the index of the i-th point to show: in-zone points first (in distance
 * order), then the rest in distance order; -1 when there are fewer */
static int near_idx(const struct geotab_near *near, int n,
                    const char zone[GEOTAB_ZONE_MAX][17], int nz, int i)
{
    int shown = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int j = 0; j < n; j++) {
            int hit = in_zone(zone, nz, near[j].ref);
            if ((pass == 0) != hit)
                continue;
            if (shown == i)
                return j;
            shown++;
        }
    return -1;
}

/* one near-point line: " *REF" into a (left), "X.Xkm DDDdeg" into r (right) */
static void near_line(const struct geotab_near *p, int hit, char *a, char *r)
{
    a[0] = hit ? '*' : ' ';
    stpcpy(a + 1, p->ref);
    r[0] = 0;
    fmt_km(r, p->dist_m);
    app1(r, ' ');
    fmt_bearing(r + strlen(r), p->bearing);
    r[strlen(r)] = 0;
}

/* ---- the position screen -------------------------------------------- */

static const char *err_words(uint32_t err)
{
    switch (err) {
    case 1: return "TABLES MISSING / BAD";
    case 2: return "TABLE HEADER MISMATCH";
    case 3: return "NOT ENOUGH MEMORY";
    case 4: return "TABLE DATA CORRUPT";
    default: return "ERROR";
    }
}

/* the frame the four draw functions share: black background, white ink,
 * the buffer cleared, and the window reset (the last of the frame) */
static void draw_begin(void)
{
    ic_overlay_background(BLACK);
    ic_overlay_color(WHITE);
    ic_overlay_clear();
}

static void draw_end(void)
{
    ic_overlay_window(0, IC_SCREEN_H);
}

static void draw_error(void)
{
    draw_begin();
    ic_overlay_print(4, 40, "GEOLOC", 2, 1);
    ic_overlay_print(4, 96, err_words(geo_err), 2, 1);
    ic_overlay_print(4, 112, "CHECK THE SD CARD", 2, 1);
    ic_overlay_print(4, FOOT0_Y, "EXIT CLOSES THIS SCREEN", 1, 1);
    draw_end();
}

/* the point's source tag (D-4), shown on row 0 after the locator:
 * "GPS" (a fix), "MY" (typed into the radio: IC-9700, MY Position; used
 * while there is no fix), "GPS--" (the setting is on but there is no fix
 * now, so the last point stays), "SET" (the entry screen's point, for this
 * power-on), "CFG" (the SD settings file), "DEF" (the build settings).
 * ASCII only. */
static const char *geo_src_tag(void)
{
    if (geo_point_src == 2 && geo_gps_nofix == 0)
        return "GPS";
    if (geo_point_src == 4)
        return "MY";
    if (geo_set_gps == 1 && geo_gps_nofix == 1 && geo_manual == 0)
        return "GPS--";
    if (geo_point_src == 3)
        return "SET";
    if (geo_point_src == 1)
        return "CFG";
    return "DEF";
}

/* The municipality as one line: "pref city" and, where there is one, " ward".
 * Over MUNI_COLS characters the prefecture is left out (the user's decision,
 * 2026-12-04): the two-colour screen has 24 characters of
 * 12 px from x 4 up to the JCC at x 300. 38 names of the tables are longer,
 * all of them with a ward; without the prefecture the longest is 24.
 * a: 12 + 1 + 20 + 1 + 20 + 1 characters at most (geotab.h). */
#define MUNI_COLS 24u
static void muni_line(char *a, const struct geotab_result *q)
{
    const char *city = q->city_en[0] ? q->city_en : q->jcg_en;
    size_t n = strlen(q->pref_en) + 1u + strlen(city);
    if (q->ward_en[0])
        n += 1u + strlen(q->ward_en);
    a[0] = 0;
    if (n <= MUNI_COLS) {
        strcpy(a, q->pref_en);
        app1(a, ' ');
    }
    strcat(a, city);
    if (q->ward_en[0]) {
        app1(a, ' ');
        strcat(a, q->ward_en);
    }
}

static void draw_pos(void)
{
    /* a: pref 12 + city 20 + ward 20 + 2; c: town 63 + "~ " + "CODE " + 5 +
     * "  JCG " + 8 (the tables' fields at their longest, geotab.h) */
    char l[64], a[64], b[48], c[96], r[24];
    const struct geotab_result *q = &geo_res;

    draw_begin();

    /* row 0: the point + the locator, "35.97240N 138.35880E  PM95ex" */
    l[0] = 0;
    fmt_deg5(l, geo_lat_e7);
    app1(l, geo_lat_e7 < 0 ? 'S' : 'N');
    app1(l, ' ');
    fmt_deg5(l + strlen(l), geo_lon_e7);
    app1(l, geo_lon_e7 < 0 ? 'W' : 'E');
    app1(l, ' ');
    app1(l, ' ');
    put_loc(l + strlen(l), geo_lat_e7, geo_lon_e7);
    l[strlen(l)] = 0;
    ic_overlay_print(4, ROW0_Y, l, 2, 1);
    /* the source tag after the locator (D-4); one character of space */
    ic_overlay_print(4 + (strlen(l) + 1u) * 12u, ROW0_Y, geo_src_tag(), 2, 1);

    /* rows 1-2: the municipality, or "no municipality" */
    if (q->has_muni) {
        muni_line(a, q);
        ic_overlay_print(4, ROW0_Y + ROW_H, a, 2, 1);

        b[0] = 0;
        stpcpy(b, "JCC ");
        stpcpy(b + strlen(b), q->jcc_ward[0] ? q->jcc_ward : q->jcc);
        b[strlen(b)] = 0;
        ic_overlay_print(300, ROW0_Y + ROW_H, b, 2, 1);

        c[0] = 0;
        if (q->has_town && q->town_en[0] && !q->town_other_muni) {
            stpcpy(c, q->town_en);
            if (q->town_en_approx)
                app1(c, '~');
            app1(c, ' ');
        }
        stpcpy(c + strlen(c), "CODE ");
        char d[12];
        put_u(d, q->muni_code, 5);
        stpcpy(c + strlen(c), d);
        if (q->jcg[0]) {
            stpcpy(c + strlen(c), "  JCG ");
            stpcpy(c + strlen(c), q->jcg);
        }
        c[strlen(c)] = 0;
        ic_overlay_print(4, ROW0_Y + 2 * ROW_H, c, 2, 1);
    } else {
        ic_overlay_print(4, ROW0_Y + ROW_H, "NO MUNICIPALITY (SEA OR OUTSIDE JAPAN)", 2, 1);
    }

    /* row 4: SOTA */
    a[0] = 0;
    stpcpy(a, "SOTA  ");
    stpcpy(a + strlen(a), q->n_sota_zone ? "ZONE: EST. IN" : "ZONE: EST. NONE");
    a[strlen(a)] = 0;
    ic_overlay_print(4, ROW0_Y + 4 * ROW_H, a, 2, 1);

    /* rows 5-7: the nearest SOTA points, in-zone first (marked *). At most
     * min(near_n, 3) lines; near_n is a setting (geo_set_near_n). */
    int sn = geo_set_near_n;
    if (sn > 3) sn = 3;
    for (int i = 0; i < sn; i++) {
        int idx = near_idx(q->sota_near, q->n_sota_near, q->sota_zone, q->n_sota_zone, i);
        if (idx < 0)
            continue;
        near_line(&q->sota_near[idx],
                  in_zone(q->sota_zone, q->n_sota_zone, q->sota_near[idx].ref), a, r);
        a[strlen(a)] = 0;
        ic_overlay_print(4, ROW0_Y + (5 + i) * ROW_H, a, 2, 1);
        ic_overlay_print(300, ROW0_Y + (5 + i) * ROW_H, r, 2, 1);
    }

    /* row 9: POTA */
    a[0] = 0;
    stpcpy(a, "POTA  ");
    stpcpy(a + strlen(a), q->n_pota_zone ? "ZONE: CAND. HIT" : "ZONE: CAND. NONE");
    a[strlen(a)] = 0;
    ic_overlay_print(4, ROW0_Y + 9 * ROW_H, a, 2, 1);

    /* rows 10-11: the nearest POTA points, in-zone first. At most
     * min(near_n, 2) lines. */
    int pn = geo_set_near_n;
    if (pn > 2) pn = 2;
    for (int i = 0; i < pn; i++) {
        int idx = near_idx(q->pota_near, q->n_pota_near, q->pota_zone, q->n_pota_zone, i);
        if (idx < 0)
            continue;
        near_line(&q->pota_near[idx],
                  in_zone(q->pota_zone, q->n_pota_zone, q->pota_near[idx].ref), a, r);
        a[strlen(a)] = 0;
        ic_overlay_print(4, ROW0_Y + (10 + i) * ROW_H, a, 2, 1);
        ic_overlay_print(300, ROW0_Y + (10 + i) * ROW_H, r, 2, 1);
    }

    /* the footer (scale 1, 80 characters) */
    ic_overlay_print(4, FOOT0_Y, "ZONES ARE ESTIMATES/CANDIDATES, NOT OFFICIAL", 1, 1);
    ic_overlay_print(4, FOOT1_Y, "DIST/BRG TO REF POINT * IN ZONE ~ APPROX TOWN", 1, 1);
    draw_end();
}

/* ---- the entry screen ------------------------------------------------ */

/* the GRID field on the entry screen (D-3c): row 1 marks the active field
 * (LAT / LON / GRID), row 2 is the six grid characters with a line under
 * the cursor character, row 3 (scale 1) is the grid again as a text, and
 * the lower half is the seven grid buttons (touch_to_button's layout):
 *   row 0 y 140: <   >   +   -   (the rest empty)
 *   row 1 y 180: L/L OK  ESC  (the rest empty) */
static void draw_grid_entry(void)
{
    char fl[24], fm[24], fr[24], m[12], tl[24];

    draw_begin();

    ic_overlay_print(4, ROW0_Y, "ENTER POSITION", 2, 1);

    /* the field marks (the LAT/LON positions as in draw_entry) */
    fl[0] = 0;
    stpcpy(fl, "  LAT");
    fr[0] = 0;
    stpcpy(fr, "  LON");
    fm[0] = 0;
    stpcpy(fm, "*GRID");
    ic_overlay_print(4, ROW0_Y + ROW_H, fl, 2, 1);
    ic_overlay_print(240, ROW0_Y + ROW_H, fr, 2, 1);
    ic_overlay_print(324, ROW0_Y + ROW_H, fm, 2, 1);

    /* the six characters, a line under the cursor character (a scale-2
     * character is 12 px wide, the line is the row's last pixel line) */
    m[0] = 0;
    for (int i = 0; i < 6; i++)
        app1(m, grid[i]);
    m[6] = 0;
    ic_overlay_print(4, ROW0_Y + 2 * ROW_H, m, 2, 1);
    ic_overlay_paint(4u + 12u * grid_cur, ROW0_Y + 2 * ROW_H + 15u, 12u, 1u, 1);

    /* the grid as a text (scale 1), e.g. "GRID PM95ex" */
    tl[0] = 0;
    stpcpy(tl, "GRID ");
    stpcpy(tl + strlen(tl), grid);
    tl[strlen(tl)] = 0;
    ic_overlay_print(4, ROW0_Y + 3 * ROW_H, tl, 1, 1);

    if (grid_bad)
        ic_overlay_print(4, ROW0_Y + 3 * ROW_H + 8, "BAD GRID", 1, 1);

    ic_overlay_print(4, ROW0_Y + 4 * ROW_H, "< > CURSOR   + - CHARACTER   "
                                           "L/L FIELD  OK SAVE  ESC CANCEL", 1, 1);

    /* the seven grid buttons (row-major, the rest of the two rows empty) */
    draw_button(0u, 140u, "<");
    draw_button(60u, 140u, ">");
    draw_button(120u, 140u, "+");
    draw_button(180u, 140u, "-");
    draw_button(0u, 180u, "L/L");
    draw_button(60u, 180u, "OK");
    draw_button(120u, 180u, "ESC");
    draw_end();
}

static void draw_entry(void)
{
    char fl[24], fr[24], v[16], m[32], tl[24];

    draw_begin();

    ic_overlay_print(4, ROW0_Y, "ENTER POSITION", 2, 1);

    fl[0] = 0;
    stpcpy(fl, ent_field ? "  LAT" : "*LAT ");
    fr[0] = 0;
    stpcpy(fr, ent_field ? "*LON" : "  LON");
    ic_overlay_print(4, ROW0_Y + ROW_H, fl, 2, 1);
    ic_overlay_print(240, ROW0_Y + ROW_H, fr, 2, 1);

    /* the value, with a "|" caret before the cursor digit (v is
     * "+DDDDDDDDD", the cursor digit is v[10 - ent_cur]) */
    long long ev = ent_field ? ent_lon : ent_lat;
    v[0] = 0;
    put_e7(v, ev);
    int slen = strlen(v);
    int cidx = 10 - (int)ent_cur;   /* 1..10, the caret goes before it */
    if (cidx < 1) cidx = 1;
    if (cidx > slen) cidx = slen;
    m[0] = 0;
    for (int i = 0; i <= slen; i++) {
        if (i == cidx)
            app1(m, '|');
        if (i < slen)
            app1(m, v[i]);
    }
    m[strlen(m)] = 0;
    ic_overlay_print(4, ROW0_Y + 2 * ROW_H, m, 2, 1);

    /* the touch-entered text (scale 1), e.g. "LAT 35.98256" */
    tl[0] = 0;
    stpcpy(tl, ent_field ? "LON " : "LAT ");
    stpcpy(tl + strlen(tl), ent_field ? ent_lon_s : ent_lat_s);
    tl[strlen(tl)] = 0;
    ic_overlay_print(4, ROW0_Y + 3 * ROW_H, tl, 1, 1);

    if (ent_range)
        ic_overlay_print(4, ROW0_Y + 3 * ROW_H + 8, "OUT OF RANGE", 1, 1);

    ic_overlay_print(4, ROW0_Y + 4 * ROW_H, ic_key_present(IC_KEY_AF) ? "RIT/PBT FIELD  AF LEFT  MULTI RIGHT"
                                                                             : "RIT/PBT FIELD  MULTI RIGHT", 1, 1);
    ic_overlay_print(4, ROW0_Y + 4 * ROW_H + 8, "MIC_UP/DOWN +/-  "
                                           "OPEN-KEY SAVE  EXIT CANCEL", 1, 1);

    /* the touch buttons (D-3b), the lower half: row 0 y 140, row 1 y 180,
     * 8 columns of 60 px, each button 60 x 32 px (>= 40 x 32). */
    {
        static const char *r1[8] = { "8", "9", ".", "-", "DEL", "L/L", "OK", "ESC" };
        char d1[2];
        for (int c = 0; c < 8; c++) {
            d1[0] = (char)('0' + c);
            d1[1] = 0;
            draw_button(60u * (uint32_t)c, 140u, d1);
            draw_button(60u * (uint32_t)c, 180u, r1[c]);
        }
    }
    draw_end();
}

/* ---- the radio's style (D-5b) ---------------------
 *
 * The record of the strings drawn (for the tests: they read it at the
 * address logged as geo.scr when the screen opens, and compare the strings
 * with the PC's answer; the pixels are compared with the colour tokens):
 * magic "GSCR", seq (one more per frame, counted when the frame starts),
 * drawn (= seq once the frame and its text are on the layer), colours (ic_gfx_colors()), page, pages,
 * n, then n entries {x, y, size, align, s[36]}. */
#define REC_N 40
struct rec_t {
    int16_t x, y;
    uint8_t size, align, pad[2];
    char s[36];
};
static struct {
    char magic[4];
    uint32_t seq, drawn, colours, page, pages, n;
    struct rec_t t[REC_N];
} rec;

static uint32_t page, pages;             /* position screen page, 0 = the point */
static int press = BTN_NONE;             /* the key under the finger (entry) */
static uint32_t side_press;              /* 1 up, 2 down, 3 back: under the finger */
/* only the side buttons' look changed (a press or a release that turns no page): they alone
 * are drawn again. On the radio (2026-12-03) every tap cleared and redrew the whole screen
 * twice, and the text came back string by string: a visible flicker. */
static volatile uint32_t side_dirty;
/* the entry screen changed in a part (the key under the finger, an edit):
 * c_entry draws what differs from what is shown */
static volatile uint32_t ent_dirty;
/* the worker has a new answer (geo_ui_update); pos_dirty: the position
 * screen draws what differs (c_pos) */
static volatile uint32_t upd, pos_dirty;

/* What the screen shows now (the worker's own), as fingerprints of the
 * texts (0 = nothing drawn there): a part is drawn again only when its
 * fingerprint differs. */
static struct {
    uint32_t what;               /* the screen: 0x100 | error, or SCR_* */
    uint32_t page, pages;        /* the position screen's */
    uint32_t line[8];            /* position: the 7 values, [7] the compass; pages 2..: the 4 rows.
                                  * entry: [0] the values, [1] the mark, [2..7] the grid's characters */
    uint8_t key[16];             /* entry: each key's IC_STATE_* + 1 */
} shown;

/* FNV-1a over a text, continued from h; never 0 */
#define FP0 2166136261u
static uint32_t fp(const char *s, uint32_t h)
{
    for (; *s; s++)
        h = (h ^ (uint8_t)*s) * 16777619u;
    h = (h ^ 0xFFu) * 16777619u;          /* the end: "ab" + "c" is not "a" + "bc" */
    return h ? h : 1u;
}

#define C_TEXT IC_COL_TEXT
#define C_SUB IC_COL_TEXT_SUB

static void rec_add(int x, int y, const char *s, int size, int align)
{
    if (!s || rec.n >= REC_N)
        return;
    struct rec_t *r = &rec.t[rec.n++];
    r->x = (int16_t)x;
    r->y = (int16_t)y;
    r->size = (uint8_t)size;
    r->align = (uint8_t)align;
    strncpy(r->s, s, sizeof r->s - 1u);
    r->s[sizeof r->s - 1u] = 0;
}

/* a string in the radio's font, recorded */
static void tx(int x, int y, const char *s, int size, uint32_t argb, int align)
{
    rec_add(x, y, s, size, align);
    ic_text(x, y, s, size, argb, align);
}

/* a string of the frame: always recorded (the record lists the whole
 * screen), drawn only when its part is drawn again */
static void txd(int draw, int x, int y, const char *s, int size, uint32_t argb, int align)
{
    if (draw)
        tx(x, y, s, size, argb, align);
    else
        rec_add(x, y, s, size, align);
}

/* whole: the screen is cleared and the title bar drawn */
static void c_title(int whole, const char *t, const char *pg)
{
    if (whole)
        ic_ui_panel();
    rec_add(240, 2, t, 14, IC_TEXT_CENTRE);
    rec_add(469, 2, pg, 14, IC_TEXT_RIGHT);
    if (whole)
        ic_ui_title(t, pg);
}

static void c_row(int draw, uint32_t row, const char *name, const char *value)
{
    rec_add(12, (int)(24u + 62u * row), name, 18, IC_TEXT_LEFT);
    rec_add(401, (int)(24u + 62u * row + 36u), value, 17, IC_TEXT_RIGHT);
    if (draw)
        ic_ui_list_row(row, name, value, 0);     /* fills its own row */
}

/* the bearing as "135" + the degree mark (UTF-8) */
static void deg_text(char *out, double brg)
{
    fmt_bearing(out, brg);
    strcpy(out + strlen(out) - 3u, "\xC2\xB0");
}

/* sin of whole degrees, Q12 (4096 = 1). D-5c: the compass uses whole
 * numbers only. With double sin/cos here, the worker hung now and then in
 * the middle of this drawing while the display task drew the screen's
 * text (tests e and g); a needle point far off screen makes ic_gfx_tri walk
 * a huge range of lines. Why the doubles went wrong is not
 * known; without them the hang did not come back. */
static const int16_t SIN_Q12[91] = {
    0, 71, 143, 214, 286, 357, 428, 499, 570, 641, 711, 782, 852, 921, 991, 1060, 1129, 1198, 1266,
    1334, 1401, 1468, 1534, 1600, 1666, 1731, 1796, 1860, 1923, 1986, 2048, 2110, 2171, 2231, 2290,
    2349, 2408, 2465, 2522, 2578, 2633, 2687, 2741, 2793, 2845, 2896, 2946, 2996, 3044, 3091, 3138,
    3183, 3228, 3271, 3314, 3355, 3396, 3435, 3474, 3511, 3547, 3582, 3617, 3650, 3681, 3712, 3742,
    3770, 3798, 3824, 3849, 3873, 3896, 3917, 3937, 3956, 3974, 3991, 4006, 4021, 4034, 4046, 4056,
    4065, 4074, 4080, 4086, 4090, 4094, 4095, 4096,
};

static int isin(int d)                    /* sin(d degrees), Q12 */
{
    d %= 360;
    if (d < 0)
        d += 360;
    return d <= 90 ? SIN_Q12[d] : d <= 180 ? SIN_Q12[180 - d]
         : d <= 270 ? -SIN_Q12[d - 180] : -SIN_Q12[360 - d];
}

/* r * v / 4096 rounded to the nearest whole pixel (v in Q12) */
static int q12(int r, int v)
{
    int p = r * v;
    return p < 0 ? -((-p + 2048) >> 12) : (p + 2048) >> 12;
}

/* the compass of the radio's GPS position screen:
 * centre (54, 79), the circle r 37..39 white, N E S W on the circle (the
 * circle cut there), ticks at 45/135/225/315 from r 38 to 45, the needle
 * (tip 30 px, base 21 px behind, 38 wide; left half white, right grey).
 * Without a target only the circle. deg: the whole degrees shown. */
#define CX 54
#define CY 79
static void compass(int draw, int has, uint32_t deg)
{
    static const char nesw[4][2] = { "N", "E", "S", "W" };
    static const signed char dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };
    if (!draw) {                             /* as it is: its letters into the record only */
        for (int i = 0; has && i < 4; i++)
            rec_add(CX + 38 * dx[i], CY + 38 * dy[i] - 5, nesw[i], 10, IC_TEXT_CENTRE);
        return;
    }
    for (int r = 37; r <= 39; r++)
        ic_gfx_circle(CX, CY, r, C_TEXT, 0);
    if (!has)
        return;
    for (int i = 0; i < 4; i++) {
        int x = CX + 38 * dx[i], y = CY + 38 * dy[i];
        ic_gfx_fill((uint32_t)(x - 7), (uint32_t)(y - 7), 14, 14, IC_COL_BG);
        tx(x, y - 5, nesw[i], 10, C_TEXT, IC_TEXT_CENTRE);
        int s = isin(45 + 90 * i), c = isin(135 + 90 * i);       /* cos a = sin(a + 90) */
        for (int k = 0; k < 2; k++)          /* 2 px wide */
            ic_gfx_line(CX + q12(38, s) + k, CY - q12(38, c), CX + q12(45, s) + k, CY - q12(45, c), C_TEXT);
    }
    int d = (int)(deg % 360u);
    int ux = isin(d), uy = -isin(d + 90);   /* the needle's direction, Q12 (screen y down) */
    int lx = uy, ly = -ux;                  /* its left, seen from the tail */
    int tx0 = CX + q12(30, ux), ty0 = CY + q12(30, uy);
    int bx = CX * 4096 - 21 * ux, by = CY * 4096 - 21 * uy;   /* the base's middle, Q12 */
    int blx = q12(1, bx + 19 * lx), bly = q12(1, by + 19 * ly);
    int brx = q12(1, bx - 19 * lx), bry = q12(1, by - 19 * ly);
    ic_gfx_tri(tx0, ty0, q12(1, bx), q12(1, by), blx, bly, C_TEXT);
    ic_gfx_tri(tx0, ty0, q12(1, bx), q12(1, by), brx, bry, 0xFFB4B2B4u);
}

/* the source mark (GPS / GPS-- / SET / CFG / DEF): a small face in the
 * colours of the tokens (teal = the GPS, orange = no fix, blue = set by
 * hand, grey = the card's file, dark = the build) */
static void badge(int draw, int x, int y)
{
    const char *t = geo_src_tag();
    static const uint32_t f[5][4] = {     /* top, bottom, edge, text */
        { 0xFF208D94u, 0xFF005552u, IC_COL_TEAL_EDGE, C_TEXT },
        { IC_COL_ORANGE_RING, IC_COL_ORANGE_RING, IC_COL_ORANGE_EDGE, IC_COL_ORANGE },
        { 0xFF31557Bu, 0xFF102C4Au, 0xFF5A718Bu, C_TEXT },
        { 0xFF656865u, 0xFF393739u, 0xFF737173u, C_TEXT },
        { 0xFF2C2F2Cu, 0xFF101010u, 0xFF3C3C3Eu, C_TEXT },
    };
    int k = t[3] == '-' ? 1 : t[0] == 'G' ? 0 : t[0] == 'S' ? 2 : t[0] == 'C' ? 3 : 4;
    if (draw)
        ic_gfx_rrect((uint32_t)x, (uint32_t)y, 64, 20, 2, f[k][0], f[k][1], f[k][2]);
    txd(draw, x + 32, y + 3, t, 14, f[k][3], IC_TEXT_CENTRE);
}

/* the list items of pages 2..: the zones, the near points, the note.
 * i: the item; name/value out. Returns 0 past the last item. */
static int item(int i, char *name, char *value)
{
    const struct geotab_result *q = &geo_res;
    int sn = geo_set_near_n > 3 ? 3 : geo_set_near_n;
    int pn = geo_set_near_n > 2 ? 2 : geo_set_near_n;
    for (int k = 0; k < 2; k++) {
        if (i == 0) {
            strcpy(name, k ? "POTA ZONE" : "SOTA ZONE");
            strcpy(value, k ? (q->n_pota_zone ? "CAND. HIT" : "CAND. NONE")
                            : (q->n_sota_zone ? "EST. IN" : "EST. NONE"));
            return 1;
        }
        i--;
        const struct geotab_near *nr = k ? q->pota_near : q->sota_near;
        int nn = k ? q->n_pota_near : q->n_sota_near;
        int nz = k ? q->n_pota_zone : q->n_sota_zone;
        const char (*z)[17] = k ? q->pota_zone : q->sota_zone;
        int lim = k ? pn : sn, shown = 0;
        for (int j = 0; j < lim; j++)
            if (near_idx(nr, nn, z, nz, j) >= 0)
                shown++;
        if (i < shown) {
            int idx = near_idx(nr, nn, z, nz, i);
            name[0] = 0;
            if (in_zone(z, nz, nr[idx].ref))
                strcpy(name, "*");
            strcat(name, nr[idx].ref);
            fmt_km(value, nr[idx].dist_m);
            strcat(value, "  ");
            deg_text(value + strlen(value), nr[idx].bearing);
            return 1;
        }
        i -= shown;
    }
    if (i == 0) {
        strcpy(name, "ZONES: ESTIMATES");
        strcpy(value, "* IN ZONE  ~ APPROX");
        return 1;
    }
    return 0;
}

/* The position screen. whole: all of it (the screen cleared first). Not
 * whole (a new answer on the same page): only the lines, the compass and
 * the list rows whose text differs from what is shown are cleared and drawn
 * again; returns 0 and draws nothing when that is not enough (the number of
 * pages or of rows changed), and the caller draws the whole screen. */
static int c_pos(int whole)
{
    const struct geotab_result *q = &geo_res;
    /* a: pref 12 + city 20 + ward 20 + 2, or a town of 63 + "~" (the
     * tables' fields at their longest, geotab.h) */
    char a[72], b[48], pg[8];
    uint32_t h[4];
    int n = 0;
    while (item(n, a, b))
        n++;
    pages = 1u + ((uint32_t)n + 3u) / 4u;
    if (page >= pages)
        page = pages - 1u;
    if (page)
        for (uint32_t r = 0; r < 4u; r++)
            h[r] = item((int)(4u * (page - 1u) + r), a, b) ? fp(b, fp(a, FP0)) : 0u;
    if (!whole) {
        if (page != shown.page || pages != shown.pages)
            return 0;
        for (uint32_t r = 0; page && r < 4u; r++)
            if (!h[r] != !shown.line[r])
                return 0;                    /* a row came or went */
    }
    shown.page = page;
    shown.pages = pages;
    pg[0] = 0;
    put_u(pg, page + 1u, 0);
    app1(pg, '/');
    put_u(pg + strlen(pg), pages, 0);
    c_title(whole, page ? "NEARBY SOTA / POTA" : "POSITION", pg);

    if (page) {
        for (uint32_t r = 0; r < 4u; r++)
            if (item((int)(4u * (page - 1u) + r), a, b)) {
                c_row(whole || h[r] != shown.line[r], r, a, b);
                shown.line[r] = h[r];
            }
    } else {
        static const char *lab[7] = { "LAT", "LON", "GL", "MUNI", "JCC", "TOWN", "CODE" };
        for (int r = 0; r < 7; r++) {
            int y = 34 + 27 * r;
            txd(whole, 108, y, lab[r], 15, C_SUB, IC_TEXT_LEFT);
            a[0] = 0;
            if (r < 2) {
                long long v = r ? geo_lon_e7 : geo_lat_e7;
                fmt_deg5(a, v);
                app1(a, r ? (v < 0 ? 'W' : 'E') : (v < 0 ? 'S' : 'N'));
            } else if (r == 2) {
                put_loc(a, geo_lat_e7, geo_lon_e7);
            } else if (!q->has_muni) {
                strcpy(a, r == 3 ? "NONE (SEA OR OUTSIDE JAPAN)" : "-");
            } else if (r == 3) {
                muni_line(a, q);
            } else if (r == 4) {
                strcpy(a, q->jcc_ward[0] ? q->jcc_ward : q->jcc);
                if (q->jcg[0]) {
                    strcat(a, "   JCG ");
                    strcat(a, q->jcg);
                }
            } else if (r == 5) {
                if (q->has_town && q->town_en[0] && !q->town_other_muni) {
                    strcpy(a, q->town_en);
                    if (q->town_en_approx)
                        app1(a, '~');
                } else {
                    strcpy(a, "-");
                }
            } else {
                put_u(a, q->muni_code, 5);
            }
            /* the line's value (and, on the GL line, the source mark): x 166..412,
             * 27 rows from y - 3 (the mark is at y - 2, 20 high) */
            uint32_t f = fp(a, r == 2 ? fp(geo_src_tag(), FP0) : FP0);
            int draw = whole || f != shown.line[r];
            shown.line[r] = f;
            if (draw && !whole)
                ic_gfx_fill(166, (uint32_t)(y - 3), 247, 27, IC_COL_BG);
            if (r == 2)
                badge(draw, 260, y - 2);
            txd(draw, 166, y, a, 15, C_TEXT, IC_TEXT_LEFT);
        }
        /* the compass: the bearing to the first near point (SOTA, else POTA) */
        int k = near_idx(q->sota_near, q->n_sota_near, q->sota_zone, q->n_sota_zone, 0) >= 0 ? 0 : 1;
        const struct geotab_near *nr = k ? q->pota_near : q->sota_near;
        int idx = k ? near_idx(q->pota_near, q->n_pota_near, q->pota_zone, q->n_pota_zone, 0)
                    : near_idx(q->sota_near, q->n_sota_near, q->sota_zone, q->n_sota_zone, 0);
        if (geo_set_near_n == 0)
            idx = -1;
        /* the compass, the bearing and the distance under it (x 0..106, y 24..235)
         * and the point's name (y 236..270, left of the scroll mark): one part.
         * The bearing's text has the needle's whole degrees. */
        uint32_t f = 1u;
        if (idx >= 0) {
            deg_text(a, nr[idx].bearing);
            fmt_km(b, nr[idx].dist_m);
            f = fp(nr[idx].ref, fp(b, fp(a, FP0)));
        }
        int draw = whole || f != shown.line[7];
        shown.line[7] = f;
        if (draw && !whole) {
            ic_gfx_fill(0, 24, 107, 212, IC_COL_BG);
            ic_gfx_fill(0, 236, 413, 35, IC_COL_BG);
        }
        compass(draw, idx >= 0, idx >= 0 ? (uint32_t)(nr[idx].bearing + 0.5) % 360u : 0u);
        if (idx >= 0) {
            txd(draw, 76, 139, a, 15, C_TEXT, IC_TEXT_RIGHT);
            txd(draw, 76, 166, b, 15, C_TEXT, IC_TEXT_RIGHT);
            txd(draw, 12, 243, nr[idx].ref, 15, C_TEXT, IC_TEXT_LEFT);
        }
    }
    if (whole) {
        ic_ui_scrollbar(page, 1, pages);
        ic_ui_side_buttons(side_press == 1 ? 2 : 1, side_press == 2 ? 2 : 1, side_press == 3 ? 2 : 1);
    }
    return 1;
}

static void c_error(void)
{
    c_title(1, "GEOLOC", 0);
    tx(12, 48, err_words(geo_err), 18, C_TEXT, IC_TEXT_LEFT);
    tx(12, 80, "CHECK THE SD CARD", 18, C_TEXT, IC_TEXT_LEFT);
    tx(12, 240, "EXIT CLOSES THIS SCREEN", 15, C_SUB, IC_TEXT_LEFT);
}

/* a key of the entry keyboard: column c (60 px), row r (y 128 / 176),
 * 56 x 43; grey for characters, dark for the others.
 * Drawn only when its look differs from the one shown (shown.key). */
static void c_key(uint32_t c, uint32_t r, const char *label, int b, int grey, int off)
{
    int st = off ? IC_STATE_OFF : press == b ? IC_STATE_PRESSED : IC_STATE_NORMAL;
    uint8_t *k = &shown.key[8u * r + c];
    rec_add((int)(60u * c + 30u), (int)(128u + 48u * r), label, 18, IC_TEXT_CENTRE);
    if (*k == (uint8_t)(st + 1))
        return;
    *k = (uint8_t)(st + 1);
    ic_ui_button(60u * c + 2u, 128u + 48u * r, 56, 43, grey ? IC_BTN_GREY : IC_BTN_DARK, st, label, 0);
}

/* The entry screen. whole: all of it (the screen cleared first; the caller
 * has cleared `shown`). Not whole (a key pressed or released, an edit in the
 * same field): the keys whose look changed, and the value lines, the grid's
 * characters and the mark when their text changed -- each cleared and drawn
 * again alone. */
static void c_entry(int whole)
{
    static const char *tabs[3] = { "LAT", "LON", "GRID" };
    char m[40];
    uint32_t f;
    c_title(whole, "ENTER POSITION", 0);
    for (uint32_t i = 0; i < 3u; i++) {
        rec_add((int)(8u + 108u * i + 50u), 30, tabs[i], 18, IC_TEXT_CENTRE);
        if (whole)
            ic_ui_button(8u + 108u * i, 30, 100, 36, IC_BTN_DARK,
                         ent_field == i ? IC_STATE_ON_TEAL : IC_STATE_NORMAL, tabs[i], 0);
    }
    if (ent_field == 2) {
        for (uint32_t i = 0; i < 6u; i++) {
            m[0] = grid[i];
            m[1] = 0;
            int cur = i == grid_cur;
            f = fp(m, FP0 + (uint32_t)cur);
            int draw = f != shown.line[2u + i];
            shown.line[2u + i] = f;
            if (draw)
                ic_gfx_fill(12u + 34u * i, 76, 30, 40, cur ? IC_COL_SELECT : IC_COL_TITLE_BG);
            txd(draw, (int)(27u + 34u * i), 85, m, 20, cur ? IC_COL_TEXT_ON_LIGHT : C_TEXT, IC_TEXT_CENTRE);
        }
        /* the mark: x 240.., beside the characters */
        f = grid_bad ? 2u : 1u;
        if (f != shown.line[1] && !whole)
            ic_gfx_fill(240, 76, 240, 40, IC_COL_BG);
        if (grid_bad)
            txd(f != shown.line[1], 240, 85, "BAD GRID", 18, IC_COL_ORANGE, IC_TEXT_LEFT);
        shown.line[1] = f;
        static const char *g0[4] = { "<", ">", "+", "-" };
        for (uint32_t c = 0; c < 4u; c++)
            c_key(c, 0, g0[c], BTN_LT + (int)c, 1,
                  (c == 0 && grid_cur == 0) || (c == 1 && grid_cur == 5));
        c_key(0, 1, "L/L", BTN_FIELD, 0, 0);
        c_key(1, 1, "OK", BTN_OK, 0, 0);
        c_key(2, 1, "ESC", BTN_ESC, 0, 0);
        txd(whole, 12, 232, "< > CURSOR", 14, C_SUB, IC_TEXT_LEFT);
        txd(whole, 150, 232, "+ - CHARACTER", 14, C_SUB, IC_TEXT_LEFT);
        txd(whole, 300, 232, "L/L FIELD", 14, C_SUB, IC_TEXT_LEFT);
        return;
    }
    /* the value of the panel keys, a "|" before the cursor digit */
    long long ev = ent_field ? ent_lon : ent_lat;
    char v[16];
    put_e7(v, ev);
    int slen = (int)strlen(v), cidx = 10 - (int)ent_cur;
    if (cidx < 1) cidx = 1;
    if (cidx > slen) cidx = slen;
    m[0] = 0;
    for (int i = 0; i <= slen; i++) {
        if (i == cidx)
            app1(m, '|');
        if (i < slen)
            app1(m, v[i]);
    }
    char *buf = ent_field ? ent_lon_s : ent_lat_s;
    /* the two values and the mark: one part, x 80.., y 70..123 (between the
     * tabs and the keys; the names KEYS and TOUCH are left of it) */
    f = fp(buf, fp(m, FP0 + ent_range));
    int draw = f != shown.line[0];
    shown.line[0] = f;
    if (draw && !whole)
        ic_gfx_fill(80, 70, 400, 54, IC_COL_BG);
    txd(whole, 12, 74, "KEYS", 14, C_SUB, IC_TEXT_LEFT);
    txd(draw, 80, 72, m, 17, C_TEXT, IC_TEXT_LEFT);
    txd(whole, 12, 100, "TOUCH", 14, C_SUB, IC_TEXT_LEFT);
    txd(draw, 80, 98, buf[0] ? buf : "-", 17, C_TEXT, IC_TEXT_LEFT);
    if (ent_range)
        txd(draw, 240, 98, "OUT OF RANGE", 17, IC_COL_ORANGE, IC_TEXT_LEFT);
    uint32_t len = (uint32_t)strlen(buf);
    static const char *r1[8] = { "8", "9", ".", "-", "DEL", "L/L", "OK", "ESC" };
    for (uint32_t c = 0; c < 8u; c++) {
        m[0] = (char)('0' + c);
        m[1] = 0;
        c_key(c, 0, m, (int)c, 1, 0);
        c_key(c, 1, r1[c], (int)(8u + c), c < 4u,
              (c == 2 && strchr(buf, '.')) || (c == 3 && len) || (c == 4 && !len));
    }
    txd(whole, 12, 228, "RIT/PBT FIELD", 14, C_SUB, IC_TEXT_LEFT);
    txd(whole, 150, 228, ic_key_present(IC_KEY_AF) ? "AF/MULTI CURSOR" : "MULTI CURSOR", 14, C_SUB, IC_TEXT_LEFT);
    txd(whole, 330, 228, "MIC UP/DN +/-", 14, C_SUB, IC_TEXT_LEFT);
    txd(whole, 12, 248, "OPEN KEY SAVE   EXIT CANCEL", 14, C_SUB, IC_TEXT_LEFT);
}

/* ---- the draw (worker thread) --------------------------------------- */

static uint32_t was_open, epoch;

/* open the position screen (the open key, or the launcher's entry) */
static void open_screen(void)
{
    scr = SCR_POS;
    ent_lat = geo_lat_e7;
    ent_lon = geo_lon_e7;
    ent_field = 0;
    ent_cur = 0;
    page = 0;
    side_press = 0;
    ic_input_grab(1);
    dirty = 1;
}

void geo_ui_draw(void)
{
    if (!ok)
        return;
    /* D-5c: the launcher's list is over the layer: draw nothing now, and
     * draw the whole screen again once it has closed (its epoch moves) */
    if (ic_launcher_open())
        return;
    uint32_t ep = ic_launcher_epoch();
    if (ep != epoch) {
        epoch = ep;
        dirty = 1;
    }
    /* chosen in the launcher (main.c on_launch): open now that the
     * overlay is ready; already open: stays as it is */
    if (geo_launch_req) {
        geo_launch_req = 0;
        if (scr == SCR_NONE)
            open_screen();
    }
    /* the MULTI dial: read every pass (steps while closed are dropped),
     * a step turns the position screen's page; a step at the first or the
     * last page turns nothing and draws nothing */
    int d = ic_dial_delta(IC_DIAL_MULTI);
    if (scr == SCR_POS && col && d && !geo_err && pages) {
        int p = (int)page + d;
        uint32_t to = p < 0 ? 0u : (uint32_t)p >= pages ? pages - 1u : (uint32_t)p;
        if (to != page) {
            page = to;
            dirty = 1;
        }
    }
    if (scr == SCR_NONE) {
        was_open = 0;
        upd = 0;                             /* the next open draws the whole screen */
        ic_overlay_show(0);
        return;
    }
    if (rec.drawn != rec.seq && !ic_text_pending())
        rec.drawn = rec.seq;                 /* the frame's text is on the layer */
    uint32_t what = geo_err ? 0x100u | geo_err : scr;
    if (upd) {
        /* the worker has a new answer (or the same error again, once a second
         * while the card is out). Another screen than the one shown (the error
         * comes or goes), the plain style, or the style setting changed: the
         * whole screen. The position screen: what differs. The entry screen
         * and the same error show nothing of the answer: nothing is drawn. */
        upd = 0;
        if (!col || col != (uint32_t)(geo_set_style && ic_gfx_colors() > 2) || what != shown.what)
            dirty = 1;
        else if (scr == SCR_POS)
            pos_dirty = 1;
    }
    if (ic_text_pending())
        return;                              /* text of the last frame still queued: nothing over it yet */
    if (!dirty && col && what == shown.what && !geo_err) {
        /* parts of the screen that is shown */
        if (side_dirty && scr == SCR_POS) {
            side_dirty = 0;
            ic_ui_side_buttons(side_press == 1 ? 2 : 1, side_press == 2 ? 2 : 1, side_press == 3 ? 2 : 1);
        }
        if ((pos_dirty && scr == SCR_POS) || (ent_dirty && scr == SCR_ENTRY)) {
            rec.seq++;                       /* a frame of the record, as the whole screen's */
            rec.n = 0;
            if (scr == SCR_ENTRY) {
                ent_dirty = 0;
                c_entry(0);
            } else {
                pos_dirty = 0;
                if (!c_pos(0))
                    dirty = 1;               /* not the same rows any more: the whole screen, below */
            }
            rec.page = page;
            rec.pages = pages;
        }
    }
    if (!dirty)
        return;
    dirty = 0;
    side_dirty = 0;                          /* the whole screen draws every part */
    ent_dirty = 0;
    pos_dirty = 0;
    col = geo_set_style && ic_gfx_colors() > 2;
    if (!was_open) {
        was_open = 1;
        ic_log_u32("geo.colors", (uint32_t)ic_gfx_colors());
        ic_log_u32("geo.scr", (uint32_t)&rec);
    }
    rec.seq++;                               /* drawn != seq until this frame and its text are done */
    rec.n = 0;
    what = geo_err ? 0x100u | geo_err : scr; /* the hook may have moved on: what this frame draws */
    memset(&shown, 0, sizeof shown);
    shown.what = what;
    if (col) {
        if (what & 0x100u)
            c_error();
        else if (what == SCR_ENTRY)
            c_entry(1);
        else
            c_pos(1);
    } else if (what & 0x100u) {
        draw_error();
    } else if (what == SCR_ENTRY) {
        ent_field == 2 ? draw_grid_entry() : draw_entry();
    } else {
        draw_pos();
    }
    memcpy(rec.magic, "GSCR", 4);
    rec.colours = (uint32_t)ic_gfx_colors();
    rec.page = page;
    rec.pages = pages;
    ic_overlay_show(1);
}

int geo_ui_init(void)
{
    ok = (uint32_t)ic_overlay_open(0, IC_SCREEN_H);
    if (ok) {
        ic_overlay_color(WHITE);
        ic_overlay_background(BLACK);
    }
    return (int)ok;
}

/* the worker: the answer, the point, its source or the error changed.
 * geo_ui_draw decides what of the screen that is (often nothing). */
void geo_ui_update(void)
{
    upd = 1;
}

/* ---- the key handler (key.filter hook) ----------------------------- */

static uint32_t prev_key;

/* confirm the entry: hand the point to the worker, which saves it to the
 * settings file and re-queries (the open key, and the touch OK) */
static void confirm_point(long long lat, long long lon)
{
    ent_lat = lat;
    ent_lon = lon;
    ent_range = 0;
    /* the worker takes the point (main.c): it alone writes geo_lat_e7 /
     * geo_lon_e7, which it also reads while it queries and draws. (Written
     * here, the position screen showed the new point with the old answer
     * until the query was done, and a GPS query under way mixed the two.) */
    geo_req_lat = lat;
    geo_req_lon = lon;
    geo_requery = 1;
    scr = SCR_POS;
}

/* the entry screen changed in a part (a key's look, a value, a mark): the
 * radio's style draws what differs, the plain style the whole screen */
static void entry_changed(void)
{
    if (col)
        ent_dirty = 1;
    else
        dirty = 1;
}

/* close the overlay and give the keys back to the radio */
static void close_screen(void)
{
    scr = SCR_NONE;
    ic_input_grab(0);
    dirty = 1;
}

/* LAT -> LON -> GRID -> LAT; entering GRID starts the grid from the
 * point the entry was opened with (D-3c) */
static void cycle_field(void)
{
    ent_field = (ent_field + 1) % 3u;
    ent_cur = 0;
    if (ent_field == 2)
        enter_grid_field();
}

uint32_t on_key(uint32_t k)
{
    uint32_t edge = k && k != prev_key;
    prev_key = k;
    if (!ok)
        return k;
    if (scr == SCR_NONE) {
        if (edge && k == (uint32_t)geo_set_open_key) {
            open_screen();
            return 0;     /* the key that opened the screen is ours */
        }
        return k;          /* closed: the radio's own key, untouched */
    }
    /* open: consume every key */
    if (edge) {
        if (k == IC_KEY_EXIT) {
            if (scr == SCR_ENTRY) {
                scr = SCR_POS;      /* cancel the entry */
                dirty = 1;
            } else {
                close_screen();
            }
        } else if (k == (uint32_t)geo_set_open_key) {
            if (scr == SCR_ENTRY)
                confirm_point(ent_lat, ent_lon);
            else
                close_screen();
            dirty = 1;
        } else if (scr == SCR_ENTRY) {
            if (k == IC_KEY_RIT || k == IC_KEY_PBT) {
                cycle_field();
                dirty = 1;
            } else if (k == IC_KEY_AF && ent_field != 2) {
                if (ent_cur < 9) ent_cur++;
                entry_changed();
            } else if (k == IC_KEY_MULTI && ent_field != 2) {
                /* round from the last digit to the first: every digit is reached without AF
                 * (AF pressed is the IC-705's alone) */
                ent_cur = ent_cur > 0 ? ent_cur - 1u : 9u;
                entry_changed();
            } else if ((k == IC_KEY_MIC_UP || k == IC_KEY_MIC_DOWN) &&
                       ent_field != 2) {
                /* the panel keys edit the LAT/LON value (the GRID field is
                 * touch-only: its point is the grid, not the value) */
                long long *v = ent_field ? &ent_lon : &ent_lat;
                long long d = 1;
                for (uint32_t i = 0; i < ent_cur; i++)
                    d *= 10;
                long long lim = ent_field ? 1800000000LL : 900000000LL;
                long long nv = (k == IC_KEY_MIC_UP) ? *v + d : *v - d;
                if (nv > lim) nv = lim;
                if (nv < -lim) nv = -lim;
                *v = nv;
                entry_changed();
            }
        } else if (scr == SCR_POS && k == IC_KEY_FUNCTION) {
            ent_lat = geo_lat_e7;
            ent_lon = geo_lon_e7;
            open_lat = geo_lat_e7;        /* the point the entry opens with */
            open_lon = geo_lon_e7;
            ent_field = 0;
            ent_cur = 0;
            ent_lat_s[0] = 0;
            ent_lon_s[0] = 0;
            ent_range = 0;
            grid_bad = 0;
            press = BTN_NONE;             /* no key of the last entry still looks pressed */
            scr = SCR_ENTRY;
            dirty = 1;
        }
    }
    /* released by EXIT twice (the harness) */
    if (scr != SCR_NONE && !ic_input_grabbed())
        scr = SCR_NONE, dirty = 1;
    return 0;
}

/* ---- the touch handler (touch.event hook, D-3b) ---------------------
 * The entry screen's lower half holds 16 touch buttons (8 x 2, each
 * 60 x 32 px, >= 40 x 32), so the point can be entered without the hand
 * mic: the digits 0..9, '.' and '-' type the field's text from the most
 * significant digit, DEL deletes one character, LAT/LON switches the
 * field (as RIT/PBT), OK confirms and ESC cancels (as EXIT). Only the
 * entry screen acts on the touch; in every other state the touch is the
 * radio's own. A press is accepted on the edge from up to down only, so
 * the next press is taken after the finger is up again. */
static uint32_t touching;   /* the last measured touch state (0 / 1) */

void on_touch(void)
{
    uint32_t x, y;
    int t = ic_touch(&x, &y);
    int down = t && !touching, up = !t && touching;
    touching = (uint32_t)t;
    if (!ok || scr == SCR_NONE || (!down && !up))
        return;
    /* the radio's style (D-5b): a pressed key / side button is drawn pressed
     * while the finger is on it; the side buttons of the position screen:
     * up / down turn the page when the finger is lifted, back closes on the
     * press */
    if (col && scr == SCR_POS) {
        uint32_t s = x < 422u || x > 476u ? 0u : y >= 26u && y < 112u ? 1u
                   : y >= 119u && y < 205u ? 2u : y >= 226u && y < 269u ? 3u : 0u;
        if (down && s == 3u) {
            close_screen();
            return;
        }
        uint32_t page0 = page, press0 = side_press;
        if (up && side_press == 1u && page > 0u)
            page--;
        if (up && side_press == 2u && page + 1u < pages)
            page++;
        side_press = down ? s : 0u;
        if (page != page0)
            dirty = 1;                       /* another page: the whole screen */
        else if (side_press != press0)
            side_dirty = 1;                  /* the same page: the buttons only */
        return;
    }
    if (scr != SCR_ENTRY)
        return;
    int b = touch_to_button(x, y);
    uint32_t field0 = ent_field;
    if (col) {
        if (down && y >= 30u && y < 66u && x >= 8u && x < 332u) {
            /* the field tabs (LAT / LON / GRID): another field is another
             * set of keys, the whole screen; the field shown: nothing */
            uint32_t f = (x - 8u) / 108u;
            if (f != ent_field) {
                ent_field = f;
                ent_cur = 0;
                if (f == 2u)
                    enter_grid_field();
                dirty = 1;
            }
            return;
        }
        /* the key under the finger: drawn again only when it is another one */
        int p = down ? b : BTN_NONE;
        if (p != press) {
            press = p;
            ent_dirty = 1;
        }
    }
    if (!down)
        return;
    char *buf = ent_field ? ent_lon_s : ent_lat_s;
    uint32_t len = (uint32_t)strlen(buf);
    if (b == BTN_OK) {
        long long lat, lon;
        if (ent_field == 2) {                     /* GRID: the grid's cell centre */
            if (grid_to_latlon(grid, &lat, &lon) == 0 && in_range(lat, lon)) {
                confirm_point(lat, lon);      /* the same confirm as the open key (D-3c) */
                grid_bad = 0;
            } else {
                grid_bad = 1;                     /* out of set: not saved */
            }
        } else if (ent_lat_s[0] && ent_lon_s[0] &&
            parse_deg(ent_lat_s, &lat) == 0 &&
            parse_deg(ent_lon_s, &lon) == 0 &&
            in_range(lat, lon)) {
            confirm_point(lat, lon);      /* in range: the same confirm as the open key */
        } else {
            ent_range = 1;                          /* out of range / not a point */
        }
    } else if (b == BTN_ESC) {
        scr = SCR_POS;                             /* cancel, as EXIT */
    } else if (b == BTN_LT || b == BTN_GT ||
               b == BTN_PLUS || b == BTN_MINUS) {  /* the grid cursor / char */
        if (b == BTN_LT) {
            if (grid_cur > 0) grid_cur--;
        } else if (b == BTN_GT) {
            if (grid_cur < 5) grid_cur++;
        } else {
            grid_step(grid_cur, b == BTN_PLUS ? 1 : -1);
        }
        grid_bad = 0;                              /* editing clears BAD GRID */
    } else {                                      /* the edits, the text */
        ent_range = 0;                            /* typing clears OUT OF RANGE */
        if (b >= BTN_0 && b <= BTN_0 + 9) {      /* the digits 0..9 */
            if (len < 15)
                buf[len] = (char)('0' + (b - BTN_0)), buf[len + 1] = 0;
        } else if (b == BTN_DOT) {
            if (len < 15 && !strchr(buf, '.'))   /* one dot */
                buf[len++] = '.';
            buf[len] = 0;
        } else if (b == BTN_DASH) {
            if (len == 0)                        /* sign at the start */
                buf[0] = '-', buf[1] = 0;
        } else if (b == BTN_DEL) {
            if (len > 0)
                buf[len - 1] = 0;
        } else if (b == BTN_FIELD) {
            cycle_field();                        /* LAT/LON/GRID, as RIT/PBT */
        }
    }
    /* confirmed, cancelled or another field: the whole screen; an edit in
     * the same field: its parts */
    if (scr != SCR_ENTRY || ent_field != field0)
        dirty = 1;
    else
        entry_changed();
}
