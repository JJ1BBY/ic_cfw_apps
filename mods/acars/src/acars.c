/* SPDX-License-Identifier: MIT */
/* ACARS RX List: the module's hooks and its worker.
 * Receive only: no "tx" permission. The radio is changed only when the owner
 * says YES to "TUNE ... AM?" (radio.tune: the frequency and AM, as CI-V does).
 * audio.rx (an interrupt): 36 samples at 48 kHz -> 9 at 12 kHz into a ring.
 * The worker (a thread below the radio's): ring -> acars_rx.c -> the table
 * of aircraft (ac.c). ui.tick draws (ui.c). A frame is shown when every
 * character's parity and the block check (BCS, acars_bcs_vhf) are right. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "acars_rx.h"
#include "ac.h"
#include "ac_pos.h"
#include "ac_reg.h"
#include "ac_db.h"
#include "ui.h"

#define RING 8192u                          /* 0.68 s at 12 kHz */
#define BLOCK 40960u                        /* one block of the heap: 32 KiB and more come from the cached part */

static int16_t *ring;
static volatile uint32_t wr;
static uint32_t rd;
static struct acars_rx *rx;
static struct ac_table *tab;
/* the nationality marks and flags of C:\IC-705\ACARS\REG.BIN (ac_reg.h): the
 * entries and the palette are read once, a flag's picture when its aircraft
 * comes into the list (one picture a slot) */
#define REG_MAX 256u
static const char reg_path[] = "C:\\IC-705\\ACARS\\REG.BIN";
static uint8_t *reg_entries, *pics;
static uint32_t *reg_pal;
static uint32_t reg_n, reg_flags;
volatile uint32_t acars_pic_ok;             /* bit slot: its flag's picture is in pics */
/* the aircraft data of C:\IC-705\ACARS\ACDB.BIN (ac_db.h): one record a slot, looked up when
 * the slot gets another aircraft (the worker) */
static const char db_path[] = "C:\\IC-705\\ACARS\\ACDB.BIN";
static uint8_t *db_recs;                    /* AC_MAX records */
static volatile uint8_t db_state[AC_MAX];   /* AC_DB_UNKNOWN / FOUND / NOT_FOUND */
static struct ac_db_file db_f;
volatile uint32_t acars_db_file;            /* 1: the card has the file */
volatile uint32_t acars_db_ms;              /* the last lookup's time (tests, the log) */
/* the station: GPS when it has a fix, else the settings' lat / lon, else not known */
volatile uint32_t acars_own_ok;
static volatile int32_t own[2];
static int32_t cfg_own[2];
static uint32_t cfg_own_ok;

volatile uint32_t acars_on;                 /* running (chosen in the launcher) */
volatile uint32_t acars_frames;             /* frames ended */
volatile uint32_t acars_shown;              /* of them, into the list */
volatile uint32_t acars_bad;                /* of them, with a parity error or a wrong block check */
volatile uint32_t acars_bcs_bad;            /* of them, a wrong block check */
volatile uint32_t acars_overruns;           /* times the worker fell a ring behind */
volatile uint32_t acars_page;               /* 0 the list, 1 DETAIL, 2 the question "TUNE ... AM?" */
/* the ACARS frequencies (setting "freq": up to 4, in MHz); the one asked about */
#define TUNE_MAX 4u
static uint32_t tune_list[TUNE_MAX], tune_n;
volatile uint32_t acars_tune_hz;
volatile int32_t acars_tune_r = 1;           /* the last answer of ic_radio_tune (1 = none yet) */
volatile int32_t acars_sel = -1;            /* the selected slot */
volatile uint32_t acars_detail_top;         /* DETAIL: the first line of the text shown */
volatile uint32_t acars_detail_lines;       /* DETAIL: the text's lines (ui.c counts them) */
volatile uint32_t acars_top;
volatile uint32_t acars_range = 400;
volatile uint32_t acars_hidden;             /* the radio draws where the list is */
static volatile uint32_t ready, mem_ok, want, save_req;
static uint32_t started, touching, show_bad, log_on;
static char sel_addr[8];

void on_audio(const int16_t *s)
{
    int16_t o[IC_AUDIO_RX_BLOCK / ACARS_DECIM + 1];
    int16_t *const r = ring;
    if (!r || !acars_on)
        return;
    uint32_t n = acars_decim(rx, s, IC_AUDIO_RX_BLOCK, o), w = wr;
    for (uint32_t i = 0; i < n; i++)
        r[w++ % RING] = o[i];
    wr = w;
}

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

/* one line a message: date, time (the radio's clock), aircraft, label, block, text */
static void log_line(const struct ac_entry *e, const struct ic_clock *c)
{
    static const char path[] = "C:\\IC-705\\ACARSLOG.TXT";
    static char line[48 + AC_TEXT];
    char *p = line;
    p = put2(p, c->year / 100u);
    p = put2(p, c->year);
    *p++ = '-';
    p = put2(p, c->month);
    *p++ = '-';
    p = put2(p, c->day);
    *p++ = ' ';
    p = put2(p, c->hour);
    *p++ = ':';
    p = put2(p, c->min);
    *p++ = ':';
    p = put2(p, c->sec);
    *p++ = ' ';
    p = put(p, e->addr);
    *p++ = ' ';
    p = put(p, e->label);
    *p++ = ' ';
    *p++ = e->block;
    *p++ = ' ';
    for (uint32_t i = 0; i < e->text_len; i++)
        *p++ = e->text[i] < 32 || e->text[i] > 126 ? '.' : e->text[i];
    *p++ = '\r';
    *p++ = '\n';
    int h = ic_file_open(path, 2);
    if (h < 0)
        h = ic_file_open(path, 1);
    if (h < 0) {
        ic_log_u32("acars.log_err", (uint32_t)h);
        return;
    }
    ic_file_write(h, line, (uint32_t)(p - line));
    ic_file_close(h);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* worker, once: the marks and the palette; without the file there are no flags */
static void reg_load(void)
{
    uint8_t head[AC_REG_HEAD];
    uint32_t n, m;
    int h = ic_file_open(reg_path, 0);
    if (h < 0) {
        ic_log_u32("acars.reg_none", (uint32_t)h);
        return;
    }
    if (ic_file_read(h, head, sizeof head) == (int)sizeof head && ac_reg_head(head, &n, &m) && n <= REG_MAX
        && ic_file_read(h, reg_entries, n * AC_REG_ENTRY) == (int)(n * AC_REG_ENTRY)) {
        for (uint32_t i = 0; i < 16u; i++)
            reg_pal[i] = le32(head + 8u + 4u * i);
        reg_flags = m;
        reg_n = n;
    }
    ic_file_close(h);
    ic_log_u32("acars.reg_marks", reg_n);
}

/* worker: the flag of the aircraft in `slot` (its picture from the card) */
static void reg_flag(uint32_t slot)
{
    struct ac_entry *e = &tab->e[slot];
    acars_pic_ok &= ~(1u << slot);
    int fl = reg_n ? ac_reg_flag(reg_entries, reg_n, e->addr) : -1;
    if (fl < 0 || (uint32_t)fl >= reg_flags)
        return;
    int h = ic_file_open(reg_path, 0);
    if (h < 0)
        return;
    if (ic_file_seek(h, AC_REG_HEAD + reg_n * AC_REG_ENTRY + (uint32_t)fl * AC_FLAG_BYTES) >= 0
        && ic_file_read(h, pics + slot * AC_FLAG_BYTES, AC_FLAG_BYTES) == (int)AC_FLAG_BYTES) {
        e->flag = (uint8_t)fl;
        acars_pic_ok |= 1u << slot;
    }
    ic_file_close(h);
}

/* worker, once: is the file there, and its parts */
static void db_load(void)
{
    uint8_t head[AC_DB_HEAD];
    int h = ic_file_open(db_path, 0);
    if (h < 0) {
        ic_log_u32("acars.db_none", (uint32_t)h);
        return;
    }
    if (ic_file_read(h, head, sizeof head) == (int)sizeof head && ac_db_head(head, &db_f))
        acars_db_file = 1;
    ic_file_close(h);
    ic_log_u32("acars.db_records", acars_db_file ? db_f.records : 0u);
}

static int db_read(int h, uint32_t at, void *buf, uint32_t n)
{
    return ic_file_seek(h, at) >= 0 && ic_file_read(h, buf, n) == (int)n;
}

/* worker: the record of the aircraft in `slot`: a binary search on the card, then its type and
 * its strings into the slot's record */
static void db_find(uint32_t slot)
{
    uint8_t want[AC_DB_KEY], frec[AC_DB_FREC], ftype[AC_DB_FTYPE];
    char str[AC_DB_LONGEST + 1u];
    uint8_t *rec = db_recs + slot * AC_DB_REC;
    db_state[slot] = AC_DB_UNKNOWN;
    if (!acars_db_file || !ac_db_key(tab->e[slot].addr, want))
        return;
    const uint32_t t0 = ic_tick_count();
    int h = ic_file_open(db_path, 0), found = 0;
    if (h < 0)
        return;
    uint32_t lo = 0, hi = db_f.records;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (!db_read(h, db_f.at_records + mid * AC_DB_FREC, frec, AC_DB_FREC))
            break;
        const int c = ac_db_cmp(frec, want);
        if (c == 0) {
            found = ac_db_type_of(frec) < db_f.types
                    && db_read(h, db_f.at_types + ac_db_type_of(frec) * AC_DB_FTYPE, ftype, AC_DB_FTYPE);
            break;
        }
        if (c < 0)
            lo = mid + 1u;
        else
            hi = mid;
    }
    for (uint32_t f = 0; found && f < AC_DB_FIELDS; f++) {
        const uint32_t at = ac_db_where(&db_f, frec, ftype, f);
        uint32_t n = 0;
        if (at) {
            /* a string near the end of the file reads short: what came is taken */
            if (ic_file_seek(h, at) < 0)
                break;
            const int got = ic_file_read(h, str, ac_db_width(f));
            n = got > 0 ? (uint32_t)got : 0u;
        }
        ac_db_put(rec, f, str, n);
    }
    ic_file_close(h);
    acars_db_ms = ic_tick_count() - t0;
    db_state[slot] = found ? AC_DB_FOUND : AC_DB_NOT_FOUND;
    ic_log_u32(found ? "acars.db_found" : "acars.db_not_found", acars_db_ms);
}

static void frame_in(const struct acars_frame *f)
{
    struct acars_msg m;
    acars_frames++;
    int bcs_ok = acars_bcs_ok(f, &acars_bcs_vhf);
    if (!bcs_ok)
        acars_bcs_bad++;
    if (f->parity_errors || !bcs_ok) {
        acars_bad++;
        if (!show_bad)
            return;
    }
    if (acars_msg_split(f, &m))
        return;
    struct ic_clock c;
    ic_clock(&c);
    int32_t o[2] = { own[0], own[1] };
    int fresh = 0;
    uint32_t slot = ac_add(tab, f, &m, c.hour, c.min, c.sec, acars_own_ok ? o : 0, &fresh);
    if (!bcs_ok)
        tab->e[slot].bad = 1;               /* show_bad: shown in the warning colour */
    if (fresh) {
        reg_flag(slot);
        if (db_recs)
            db_find(slot);
    }
    acars_shown++;
    ic_log_u32("acars.rx", acars_shown);
    if (log_on)
        log_line(&tab->e[slot], &c);
}

/* everything of the block: the ring, the receiver, the table, the marks, the palette, the pictures */
typedef char block_fits[BLOCK >= RING * 2u + ((sizeof(struct acars_rx) + 7u) & ~7u) + ((sizeof(struct ac_table) + 7u) & ~7u)
                        + REG_MAX * AC_REG_ENTRY + 64u + AC_MAX * AC_FLAG_BYTES ? 1 : -1];

/* "131.450 131.550": MHz with up to 6 decimals, apart by spaces or commas */
static void tune_parse(const char *s)
{
    tune_n = 0;
    while (s && *s && tune_n < TUNE_MAX) {
        uint32_t mhz = 0, frac = 0, digits = 0, any = 0;
        while (*s == ' ' || *s == ',')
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
        if (any && mhz > 0u && mhz < 1000u)
            tune_list[tune_n++] = mhz * 1000000u + frac;
        while (*s && *s != ' ' && *s != ',')
            s++;
    }
}

static void worker(void *arg)
{
    (void)arg;
    uint8_t *blk = (uint8_t *)ic_alloc(BLOCK);
    if (blk) {
        rx = (struct acars_rx *)(blk + RING * 2u);
        tab = (struct ac_table *)(blk + RING * 2u + ((sizeof *rx + 7u) & ~7u));
        reg_entries = (uint8_t *)tab + ((sizeof *tab + 7u) & ~7u);
        reg_pal = (uint32_t *)(reg_entries + REG_MAX * AC_REG_ENTRY);
        pics = (uint8_t *)(reg_pal + 16);
        acars_rx_init(rx);
        ac_init(tab);
        ring = (int16_t *)blk;
        mem_ok = 1;
    } else {
        ic_log("acars.no_memory");
    }
    ic_log_u32("acars.heap_left", ic_alloc_left());
    ic_log_u32("acars.cfg_lines", (uint32_t)ic_settings_load());
    show_bad = (uint32_t)ic_setting_int("show_bad");
    log_on = (uint32_t)ic_setting_int("log");
    uint32_t r = (uint32_t)ic_setting_int("range");
    acars_range = r == 100u || r == 200u || r == 600u ? r : 400u;
    cfg_own_ok = (uint32_t)(ac_pos_parse_deg(ic_setting_str("lat"), 90, &cfg_own[0])
                            && ac_pos_parse_deg(ic_setting_str("lon"), 180, &cfg_own[1]));
    ic_log_u32("acars.cfg_position", cfg_own_ok);
    tune_parse(ic_setting_str("freq"));
    ic_log_u32("acars.cfg_freqs", tune_n);
    if (mem_ok)
        reg_load();
    db_recs = (uint8_t *)ic_alloc(AC_MAX * AC_DB_REC);
    if (db_recs)
        db_load();
    ready = 1;
    ic_log("acars.ready");
    for (;;) {
        uint32_t w = want;
        if (w) {
            want = 0;
            if (w == 1u && !acars_on) {
                rd = wr;
                acars_on = 1;
                ic_log(mem_ok ? "acars.started" : "acars.started_no_memory");
            } else if (w == 2u && acars_on) {
                acars_on = 0;
                ic_log("acars.stopped");
            }
        }
        if (ic_module_stopping() && !acars_on) {
            ic_log("acars.worker_done");
            return;
        }
        if (acars_on && mem_ok) {
            uint32_t end = wr;
            if (end - rd > RING) {
                rd = end;
                acars_overruns++;
            }
            while (rd != end) {
                if (acars_rx_sample(rx, ring[rd % RING]))
                    frame_in(&rx->f);
                rd++;
            }
        }
        if (save_req) {
            save_req = 0;
            ic_log_u32("acars.saved", (uint32_t)ic_settings_save());
        }
        ic_sleep_ms(20);
    }
}

static void page_close(void)
{
    if (acars_page) {
        acars_page = 0;
        ic_input_grab(0);
    }
}

/* the question "TUNE <f> AM?": the list's frequency after the one the radio is
 * on (the first when it is on none of them); 0 = none in the list */
static int tune_ask(void)
{
    const uint32_t f = ic_frequency_hz();
    uint32_t i = 0;
    if (!tune_n)
        return 0;
    while (i < tune_n && tune_list[i] != f)
        i++;
    acars_tune_hz = tune_list[i < tune_n ? (i + 1u) % tune_n : 0u];
    ic_log_u32("acars.ask", acars_tune_hz / 1000u);
    page_close();
    ic_input_grab(1);                       /* the dialog's touches and EXIT are ours */
    acars_page = 2;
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
        ic_log_u32("acars.thread", ic_thread_start(worker, 0, 4096));
    }
    if (!ready)
        return;
    /* just started: away from the ACARS frequencies, ask whether to tune */
    static uint32_t was_on;
    if (acars_on && !was_on && !acars_page && !on_list())
        tune_ask();
    was_on = acars_on;
    /* the station: about 6 times a second is more than enough */
    static uint32_t ticks;
    if ((ticks++ & 255u) == 0u) {
        struct ic_gps_fix g;
        int32_t la = cfg_own[0], lo = cfg_own[1];
        uint32_t ok = cfg_own_ok;
        if (ic_gps_fix(&g)) {
            la = g.lat_e7 / 100;
            lo = g.lon_e7 / 100;
            ok = 1;
        }
        /* a step of 100 m and more, so that the fix's last digits do not redraw the list */
        if (ok != acars_own_ok || la - own[0] >= 100 || own[0] - la >= 100 || lo - own[1] >= 100 || own[1] - lo >= 100) {
            own[0] = la;
            own[1] = lo;
            acars_own_ok = ok;
        }
    }
    const struct ac_table *t = mem_ok ? tab : 0;
    const uint32_t n = t ? t->n : 0u;
    /* the selected slot was given to another aircraft (the table was full) */
    if (acars_sel >= 0) {
        const char *a = t->e[acars_sel].addr;
        for (uint32_t i = 0; i < 7; i++)
            if (a[i] != sel_addr[i]) {
                acars_sel = -1;
                page_close();
                break;
            }
    }
    if (acars_page && !ic_input_grabbed())  /* released by EXIT twice (the harness) */
        acars_page = 0;
    if (acars_top + AC_ROWS > n)
        acars_top = n > AC_ROWS ? n - AC_ROWS : 0u;
    st.t = t;
    st.sel = acars_sel;
    st.top = acars_top;
    st.range_km = acars_range;
    st.freq_hz = ic_frequency_hz();
    st.page = acars_page;
    st.tune_hz = acars_tune_hz;
    st.hidden = acars_hidden;
    st.own_ok = acars_own_ok;
    st.own[0] = own[0];
    st.own[1] = own[1];
    st.pal = reg_n ? reg_pal : 0;
    st.pics = pics;
    st.pic_ok = acars_pic_ok;
    st.db_file = acars_db_file;
    st.db_rec = (db_recs && acars_sel >= 0 && db_state[acars_sel] == AC_DB_FOUND) ? db_recs + acars_sel * AC_DB_REC : 0;
    st.db_state = acars_sel >= 0 ? db_state[acars_sel] : AC_DB_UNKNOWN;
    st.detail_top = acars_detail_top;
    ui_draw(&st, (int)acars_on);
}

void on_touch(void)
{
    uint32_t x, y, row = 0;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
    if (!press || !ready || !acars_on || ic_launcher_open())
        return;
    if (acars_page == 2u) {
        int h = ic_ui_dialog_hit(x, y);
        if (h == 1) {
            int r = ic_radio_tune(acars_tune_hz);
            acars_tune_r = r;
            ic_log_u32("acars.tune", (uint32_t)r);
            if (r == 0)
                ic_log_u32("acars.tune_am", (uint32_t)ic_radio_mode(2, 1));   /* AM, FIL1 */
        }
        if (h)
            page_close();
        return;
    }
    if (acars_page) {
        const int side = ui_detail_side(x, y), step = ui_detail_step(x, y);
        if (step && mem_ok && acars_sel >= 0) {
            /* the previous / next aircraft of the list; the list keeps it in view */
            uint32_t at = 0;
            const uint32_t n = tab->n;
            while (at < n && tab->order[at] != (uint32_t)acars_sel)
                at++;
            if (at < n && (step < 0 ? at > 0 : at + 1u < n)) {
                at = step < 0 ? at - 1u : at + 1u;
                const uint32_t slot = tab->order[at];
                for (uint32_t i = 0; i < 8; i++)
                    sel_addr[i] = tab->e[slot].addr[i];
                acars_sel = (int32_t)slot;
                acars_detail_top = 0;
                if (at < acars_top)
                    acars_top = at;
                else if (at >= acars_top + AC_ROWS)
                    acars_top = at + 1u - AC_ROWS;
                ic_log_u32("acars.step", at);
            }
        } else if (side == 3)
            page_close();
        else if (side == 1 && acars_detail_top > 0)
            acars_detail_top--;
        else if (side == 2 && acars_detail_top + UI_DETAIL_TEXT < acars_detail_lines)
            acars_detail_top++;
        return;
    }
    if (acars_hidden || ic_ui_mode_list_open())
        return;
    const uint32_t n = mem_ok ? tab->n : 0u;
    switch (ui_hit(x, y, &row)) {
    case UI_HIT_SCOPE: {
        /* the next range; kept in ACARS.SET */
        uint32_t r = acars_range;
        r = r == 100u ? 200u : r == 200u ? 400u : r == 400u ? 600u : 100u;
        acars_range = r;
        ic_setting_set("range", r == 100u ? "100" : r == 200u ? "200" : r == 400u ? "400" : "600");
        save_req = 1;
        break;
    }
    case UI_HIT_ROW:
        if (acars_top + row < n) {
            uint32_t slot = tab->order[acars_top + row];
            for (uint32_t i = 0; i < 8; i++)
                sel_addr[i] = tab->e[slot].addr[i];
            acars_sel = (int32_t)slot;
        }
        break;
    case UI_HIT_DETAIL:
        if (acars_sel >= 0) {
            ic_input_grab(1);               /* the page's touches and EXIT are ours */
            acars_detail_top = 0;
            acars_page = 1;
        }
        break;
    case UI_HIT_FREQ:
        tune_ask();
        break;
    case UI_HIT_UP:
        if (acars_top > 0)
            acars_top--;
        break;
    case UI_HIT_DOWN:
        if (acars_top + AC_ROWS < n)
            acars_top++;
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
    if (!acars_page)
        return k;
    if (edge && k == IC_KEY_EXIT)
        page_close();
    return 0;
}

/* display.flip: does the radio draw where the list is? (as AICW TEST's band) */
void on_flip(const uint32_t *next)
{
    if (!acars_on || acars_page || !next || !*next || ic_ui_mode_list_open())
        return;
    const uint16_t *fb = (const uint16_t *)*next;
    const uint16_t bg = ic_screen_background(fb);   /* black, or a blue display type */
    uint32_t busy = 0;
    for (uint32_t y = UI_TOP + 4u; y < IC_SCREEN_H && !busy; y += 24u)
        busy = (uint32_t)ic_screen_row_drawn(fb, y, bg);
    acars_hidden = busy;
}

/* the launcher's entry (ui.tick): start, or stop when running */
void on_launch(void)
{
    if (acars_on) {
        page_close();
        want = 2u;
    } else {
        want = 1u;
    }
}

/* [launcher] stop (SD builds): another module was chosen */
void on_stop(void)
{
    page_close();
    want = 2u;
    acars_on = 0;
    ic_log("acars.stop_for_swap");
}
