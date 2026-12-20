/* FT8 module settings that can be changed on the radio, MIT. They live in the SDK's run-time settings (ic_setting_*):
 * module.toml's [[settings]] with the
 * build's values (the web UI) are the defaults, C:\IC-705\FT8.SET on the SD
 * card overrides them, read by the worker at its start. ft8_cfg is the copy
 * the rest of the module reads. The settings page edits a draft; [SAVE] asks
 * the worker to take it over and write the file (file calls only from the
 * worker thread). Settings that turn transmitting on (qso, tx_test), the
 * voice memory channel and time_osr are build_only: they stay build choices.
 * The earlier file C:\IC-705\FT8.CFG is read once, when there is no FT8.SET
 * yet, and its values are carried over (it is left on the card). */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ft8_shared.h"

struct ft8_cfg ft8_cfg;
static struct ft8_cfg draft;
static volatile uint32_t save_req, default_req;

static const char SET_PATH[] = "C:\\IC-705\\FT8.SET";   /* module.toml [module] short = "FT8" */
static const char CFG_PATH[] = "C:\\IC-705\\FT8.CFG";   /* the earlier file: carried over once */

enum { K_TEXT, K_INT, K_BOOL, K_MODE };

static const struct item {
    const char *key, *tkey, *label;  /* key: FT8.CFG (earlier); tkey: module.toml / FT8.SET */
    uint8_t kind, len;               /* len: text items, the buffer size */
    int16_t min, max, step;
} items[FT8_CFG_ITEMS] = {
    { "MYCALL", "mycall",     "MY CALL",     K_TEXT, 12, 0, 0, 0 },
    { "MYGRID", "mygrid",     "MY GRID",     K_TEXT, 5, 0, 0, 0 },
    { "UTC",    "utc_offset", "UTC OFFSET",  K_INT, 0, -12, 14, 1 },
    { "TXHZ",   "tx_hz",      "TX AUDIO HZ", K_INT, 0, 300, 2500, 50 },
    { "RETRY",  "retries",    "RETRIES",     K_INT, 0, 1, 5, 1 },
    { "MAXTX",  "max_tx",     "MAX TX",      K_INT, 0, 1, 99, 1 },
    { "LOG",    "log",        "SD LOG",      K_BOOL, 0, 0, 1, 1 },
    { "PRESET", "preset",     "PRESET",      K_INT, 0, 0, 5, 1 },
    { "MODE",   "mode",       "START MODE",  K_MODE, 0, 0, 1, 1 },
};

static char *text_of(struct ft8_cfg *c, int i)
{
    return i == 0 ? c->mycall : c->mygrid;
}

static int32_t *int_of(struct ft8_cfg *c, int i)
{
    switch (i) {
    case 2: return &c->utc_offset;
    case 3: return &c->tx_hz;
    case 4: return &c->retries;
    case 5: return &c->max_tx;
    case 6: return &c->log;
    case 7: return &c->preset;
    default: return &c->mode_ft4;
    }
}

/* a callsign: A-Z 0-9 /, at most 11; a grid: empty or AA00 */
static int text_ok(int i, const char *s)
{
    size_t n = strlen(s);
    if (i == 0) {
        if (n > 11)
            return 0;
        for (size_t k = 0; k < n; k++)
            if (!((s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= '0' && s[k] <= '9') || s[k] == '/'))
                return 0;
        return 1;
    }
    return n == 0 || (n == 4 && s[0] >= 'A' && s[0] <= 'R' && s[1] >= 'A' && s[1] <= 'R'
                      && s[2] >= '0' && s[2] <= '9' && s[3] >= '0' && s[3] <= '9');
}

static void defaults(struct ft8_cfg *c)
{
    memset(c, 0, sizeof *c);
    strncpy(c->mycall, IC_CFG_MYCALL, sizeof c->mycall - 1);
    strncpy(c->mygrid, IC_CFG_MYGRID, sizeof c->mygrid - 1);
    c->utc_offset = IC_CFG_UTC_OFFSET;
    c->tx_hz = IC_CFG_TX_HZ;
    c->retries = IC_CFG_RETRIES;
    c->max_tx = IC_CFG_MAX_TX;
    c->log = IC_CFG_LOG ? 1 : 0;
    c->preset = IC_CFG_PRESET;
    c->mode_ft4 = IC_CFG_MODE == 1 ? 1 : 0;
}

static int32_t parse_int(const char *s, int *ok)
{
    int sign = 1;
    int32_t v = 0;
    *ok = 0;
    if (*s == '-' || *s == '+')
        sign = *s++ == '-' ? -1 : 1;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s++ - '0');
        *ok = 1;
        if (v > 100000) {                    /* too large for any item: stop before v can overflow */
            *ok = 0;
            return 0;
        }
    }
    if (*s)
        *ok = 0;
    return sign * v;
}

/* one "KEY=VALUE" line into c; unknown keys and bad values are ignored */
static void take_line(struct ft8_cfg *c, char *line)
{
    char *eq = strchr(line, '=');
    if (!eq)
        return;
    *eq = 0;
    const char *v = eq + 1;
    for (int i = 0; i < FT8_CFG_ITEMS; i++) {
        if (strcmp(line, items[i].key))
            continue;
        if (items[i].kind == K_TEXT) {
            if (strlen(v) < items[i].len && text_ok(i, v))
                strcpy(text_of(c, i), v);
        } else if (items[i].kind == K_MODE) {
            if (!strcmp(v, "FT8") || !strcmp(v, "FT4"))
                *int_of(c, i) = v[2] == '4';
        } else {
            int ok;
            int32_t n = parse_int(v, &ok);
            if (ok && n >= items[i].min && n <= items[i].max)
                *int_of(c, i) = n;
        }
        return;
    }
}

static int32_t put_int_value(char *out, int32_t v);

static int file_exists(const char *path)
{
    int f = ic_file_open(path, 0);
    if (f < 0)
        return 0;
    ic_file_close(f);
    return 1;
}

/* the run-time settings table into c (a text value that is not a callsign or
 * a grid keeps c's value) */
static void from_table(struct ft8_cfg *c)
{
    for (int i = 0; i < FT8_CFG_ITEMS; i++) {
        if (items[i].kind == K_TEXT) {
            const char *v = ic_setting_str(items[i].tkey);
            if (strlen(v) < items[i].len && text_ok(i, v))
                strcpy(text_of(c, i), v);
        } else if (items[i].kind == K_MODE) {
            *int_of(c, i) = ic_setting_int(items[i].tkey) == 1;     /* enum: FT8 0, FT4 1 */
        } else {
            *int_of(c, i) = ic_setting_int(items[i].tkey);
        }
    }
}

/* c into the run-time settings table */
static void to_table(const struct ft8_cfg *c)
{
    for (int i = 0; i < FT8_CFG_ITEMS; i++) {
        char t[16];
        struct ft8_cfg *cc = (struct ft8_cfg *)c;
        if (items[i].kind == K_TEXT)
            ic_setting_set(items[i].tkey, text_of(cc, i));
        else if (items[i].kind == K_MODE)
            ic_setting_set(items[i].tkey, *int_of(cc, i) ? "FT4" : "FT8");
        else if (items[i].kind == K_BOOL)
            ic_setting_set(items[i].tkey, *int_of(cc, i) ? "true" : "false");
        else {
            put_int_value(t, *int_of(cc, i));
            ic_setting_set(items[i].tkey, t);
        }
    }
}

/* the earlier FT8.CFG ("KEY=VALUE") into c; the number of lines taken */
static uint32_t legacy_load(struct ft8_cfg *c)
{
    int f = ic_file_open(CFG_PATH, 0);
    if (f < 0)
        return 0;
    char buf[64], line[40];
    uint32_t n = 0, lines = 0;
    int r, skip = 0;
    while ((r = ic_file_read(f, buf, sizeof buf)) > 0) {
        for (int k = 0; k < r; k++) {
            char ch = buf[k];
            if (ch == '\r')
                continue;
            if (ch == '\n') {
                line[n] = 0;
                if (!skip && n) {
                    take_line(c, line);
                    lines++;
                }
                n = 0;
                skip = 0;
            } else if (n < sizeof line - 1u) {
                line[n++] = ch;
            } else {
                skip = 1;                    /* too long: not ours */
            }
        }
    }
    if (n && !skip) {                        /* last line without a newline */
        line[n] = 0;
        take_line(c, line);
        lines++;
    }
    ic_file_close(f);
    return lines;
}

/* worker start: the build's values, then FT8.SET's; the first time (no
 * FT8.SET yet) the earlier FT8.CFG's values, saved as FT8.SET */
void ft8_cfg_load(void)
{
    defaults(&ft8_cfg);
    int have = file_exists(SET_PATH);
    ic_log_u32("ft8.cfg_lines", (uint32_t)ic_settings_load());
    if (have) {
        from_table(&ft8_cfg);
        return;
    }
    if (legacy_load(&ft8_cfg)) {
        to_table(&ft8_cfg);
        ic_log_u32("ft8.cfg_carried_over", (uint32_t)ic_settings_save());
    }
}

static char *put_int(char *p, int32_t v);

static int32_t put_int_value(char *out, int32_t v)
{
    return (int32_t)(put_int(out, v) - out);
}

static char *put_int(char *p, int32_t v)
{
    char t[12];
    int n = 0;
    uint32_t a = (uint32_t)(v < 0 ? -v : v);
    if (v < 0)
        *p++ = '-';
    do { t[n++] = (char)('0' + a % 10u); a /= 10u; } while (a);
    while (n)
        *p++ = t[--n];
    *p = 0;
    return p;
}

/* worker loop: a [SAVE] or [DEFAULT] from the settings page */
void ft8_cfg_poll(void)
{
    if (!save_req && !default_req)
        return;
    struct ft8_cfg next = draft;
    if (default_req)
        defaults(&next);
    if (strcmp(next.mycall, ft8_cfg.mycall) || strcmp(next.mygrid, ft8_cfg.mygrid)) {
        ft8_qso_stop();                      /* the running exchange used the old call */
        ft8_tx_unqueue();
    }
    ft8_cfg = next;
    to_table(&next);
    if (default_req)
        ic_log_u32("ft8.cfg_default", (uint32_t)ic_settings_save());   /* FT8.SET with the build's values */
    else
        ic_log_u32("ft8.cfg_saved", (uint32_t)ic_settings_save());
    save_req = default_req = 0;
    ft8_ui_dirty();
}

/* ---- the settings page (ui.c) works on the draft ---- */
void ft8_cfg_edit(void) { draft = ft8_cfg; }
void ft8_cfg_save(void) { save_req = 1; }
void ft8_cfg_default(void) { default_req = 1; }
int ft8_cfg_busy(void) { return (int)(save_req | default_req); }
const char *ft8_cfg_label(int i) { return items[i].label; }
int ft8_cfg_is_text(int i) { return items[i].kind == K_TEXT; }
int ft8_cfg_text_max(int i) { return items[i].len - 1; }
const char *ft8_cfg_text(int i) { return text_of(&draft, i); }

int ft8_cfg_set_text(int i, const char *s)
{
    if (items[i].kind != K_TEXT || strlen(s) >= items[i].len || !text_ok(i, s))
        return 0;
    strcpy(text_of(&draft, i), s);
    return 1;
}

/* the draft's value as shown */
void ft8_cfg_value(int i, char *out)
{
    if (items[i].kind == K_TEXT) {
        const char *t = text_of(&draft, i);
        strcpy(out, *t ? t : "-");
    } else if (items[i].kind == K_MODE) {
        strcpy(out, *int_of(&draft, i) ? "FT4" : "FT8");
    } else if (items[i].kind == K_BOOL) {
        strcpy(out, *int_of(&draft, i) ? "ON" : "OFF");
    } else {
        char *p = out;
        int32_t v = *int_of(&draft, i);
        if (i == 2 && v >= 0)
            *p++ = '+';
        put_int(p, v);
    }
}

/* [-] (dir -1) / [+] (dir +1) on a number, ON/OFF or FT8/FT4 */
void ft8_cfg_step(int i, int dir)
{
    if (items[i].kind == K_TEXT)
        return;
    int32_t *v = int_of(&draft, i);
    int32_t n = *v + dir * items[i].step;
    if (items[i].kind != K_INT)              /* two values: either button flips */
        n = !*v;
    if (n < items[i].min)
        n = items[i].min;
    if (n > items[i].max)
        n = items[i].max;
    *v = n;
}
