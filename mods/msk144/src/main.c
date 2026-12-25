/* SPDX-License-Identifier: MIT */
/* MSK144 RX: the module's hooks, its worker and its band.
 * audio.rx (an interrupt): 36 samples at 48 kHz -> 9 at 12 kHz (the mean of
 * 4) into a ring. The worker: the ping detector over the ring; a ping that
 * ended is copied out and decoded (msk.c), its text read by ft8_lib, listed,
 * and written to the card. ui.tick draws the list (integers and text only).
 * Receive only. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ic705_radio.h"
#include "ic705_ui.h"
#include "msk.h"
#include "ft8/message.h"

#define RING 15360u                         /* 1.28 s at 12 kHz: 30 KiB (under 32 KiB: the uncached heap) */
#define ROWS 5u
#define KEEP 32u                            /* decodes kept for the list */
#define TOP 152u
#define HEAD_Y 154u
#define ROW_Y 163u
#define ROW_H 16u
#define BOT_Y 247u
#define TEXT_COLS 30u

static int16_t *ring;
static volatile uint32_t wr;
static uint32_t rd;                         /* the worker's place: samples since the start */
static int32_t dec_sum;
static uint32_t dec_n;
static float *work;

struct entry { uint8_t hh, mm, ss; int16_t df; uint16_t frames; char text[38]; };
static struct entry list[KEEP];
static volatile uint32_t n_list, list_gen, top_row;

volatile uint32_t msk_on, msk_ready, msk_pings, msk_decodes, msk_hidden, msk_ping_mark, msk_mem_ok;
volatile uint32_t msk_lines;                /* lines written to the card */
static uint32_t cfg_log = 1, cfg_cw = 1, cfg_thr = 4, started, touching, ui_ok, shown, dirty = 0xFFu, epoch;
static uint32_t seen_gen = 0xFFFFFFFFu, seen_top, seen_mark, seen_freq;
static const char all_path[] = "C:\\IC-705\\MSK144\\ALL.TXT";
static const char cw_path[] = "C:\\IC-705\\MSK144\\CW.CSV";

void on_audio(const int16_t *x)
{
    int16_t *const r = ring;
    if (!r || !msk_on)
        return;
    uint32_t w = wr, k = dec_n;
    int32_t sum = dec_sum;
    for (uint32_t i = 0; i < IC_AUDIO_RX_BLOCK; i++) {
        sum += x[i];
        if (++k == 4u) {
            r[w++ % RING] = (int16_t)(sum / 4);
            sum = 0;
            k = 0;
        }
    }
    dec_sum = sum;
    dec_n = k;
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

static void file_line(const char *path, const char *line, uint32_t n)
{
    int h = ic_file_open(path, 2);
    if (h < 0)
        h = ic_file_open(path, 1);
    if (h < 0) {
        ic_log_u32("msk144.file_err", (uint32_t)h);
        return;
    }
    ic_file_write(h, line, n);
    ic_file_close(h);
    msk_lines++;
}

static bool hash_lookup(ftx_callsign_hash_type_t t, uint32_t h, char *c)
{
    (void)t;
    (void)h;
    c[0] = 0;
    return false;
}

static void hash_save(const char *c, uint32_t n)
{
    (void)c;
    (void)n;
}

static ftx_callsign_hash_interface_t hash_if = { hash_lookup, hash_save };

/* one decoded message: the list, the card */
static void found(const struct msk_result *r, const struct ic_clock *c)
{
    ftx_message_t m;
    ftx_message_offsets_t o;
    char text[64];
    memset(&m, 0, sizeof m);
    for (uint32_t i = 0; i < 77u; i++)
        if (r->cw[i])
            m.payload[i / 8u] |= (uint8_t)(0x80u >> (i % 8u));
    if (ftx_message_decode(&m, &hash_if, text, &o) != 0)
        text[0] = 0;
    msk_decodes++;
    ic_log_u32("msk144.decode", msk_decodes);
    const int16_t df = (int16_t)(r->fc - 1500.0f + (r->fc >= 1500.0f ? 0.5f : -0.5f));
    /* the same text in the same 15 s: one row, frames added */
    const uint32_t slot = (c->hour * 3600u + c->min * 60u + c->sec) / 15u;
    for (uint32_t i = 0; i < n_list; i++) {
        struct entry *e = &list[i];
        if ((e->hh * 3600u + e->mm * 60u + e->ss) / 15u == slot && !strcmp(e->text, text)) {
            e->frames = (uint16_t)(e->frames + (r->frames ? r->frames : 1u));
            list_gen++;
            goto card;
        }
    }
    memmove(&list[1], &list[0], (KEEP - 1u) * sizeof list[0]);
    list[0].hh = c->hour;
    list[0].mm = c->min;
    list[0].ss = c->sec;
    list[0].df = df;
    list[0].frames = (uint16_t)(r->frames ? r->frames : 1u);
    strncpy(list[0].text, text, sizeof list[0].text - 1u);
    list[0].text[sizeof list[0].text - 1u] = 0;
    if (n_list < KEEP)
        n_list++;
    list_gen++;
card:;
    char line[220], *p = line;
    /* the radio's clock (local); the file names the time zone it was in */
    p = putn(p, c->year);
    p = put2(p, c->month);
    p = put2(p, c->day);
    *p++ = '_';
    p = put2(p, c->hour);
    p = put2(p, c->min);
    p = put2(p, c->sec);
    *p++ = ' ';
    p = putn(p, (int32_t)(ic_frequency_hz() / 1000u));
    *p++ = ' ';
    p = putn(p, df);
    *p++ = ' ';
    p = putn(p, (int32_t)r->frames);
    *p++ = ' ';
    p = put(p, text);
    const uint32_t head = (uint32_t)(p - line);
    *p++ = '\r';
    *p++ = '\n';
    if (cfg_log)
        file_line(all_path, line, (uint32_t)(p - line));
    if (cfg_cw) {
        /* as tools/meteor/msk144rx.py --cw writes: file, time, carrier, bits, text */
        p = line;
        for (const char *s = ic_model_name(); *s; s++)      /* "IC705" */
            if (*s != '-')
                *p++ = *s;
        *p++ = ',';
        p = put2(p, c->hour);
        p = put2(p, c->min);
        p = put2(p, c->sec);
        *p++ = ',';
        p = putn(p, (int32_t)r->fc);
        *p++ = ',';
        for (uint32_t i = 0; i < 128u; i++)
            *p++ = (char)('0' + r->cw[i]);
        *p++ = ',';
        p = put(p, text);
        *p++ = '\r';
        *p++ = '\n';
        file_line(cw_path, line, (uint32_t)(p - line));
    }
    (void)head;
}

static void worker(void *arg)
{
    (void)arg;
    ring = (int16_t *)ic_alloc(RING * 2u);
    work = (float *)ic_alloc(MSK_WORK * sizeof(float));
    msk_mem_ok = ring && work;
    if (!msk_mem_ok)
        ic_log("msk144.no_memory");
    ic_log_u32("msk144.heap_left", ic_alloc_left());
    ic_settings_load();
    cfg_thr = (uint32_t)ic_setting_int("threshold");
    cfg_log = (uint32_t)ic_setting_int("log");
    cfg_cw = (uint32_t)ic_setting_int("cw_log");
    struct msk_det det;
    msk_det_init(&det, (float)cfg_thr);
    struct msk_result res[8];
    uint32_t was_on = 0, mark_loops = 0;
    msk_ready = 1;
    ic_log("msk144.ready");
    for (;;) {
        if (ic_module_stopping()) {
            ic_log("msk144.worker_done");
            return;
        }
        if (msk_on && !was_on) {
            rd = wr;
            msk_det_init(&det, (float)cfg_thr);
            det.blocks = rd / 120u;          /* blocks count from the ring's start */
        }
        was_on = msk_on;
        if (msk_on && msk_mem_ok) {
            uint32_t end = wr;
            if (end - rd > RING - 2400u)
                rd = end - (RING - 2400u);   /* fell behind: skip (the ping is lost) */
            while (rd != end) {
                uint32_t sb, nbk;
                float pk;
                const int got = msk_det_sample(&det, ring[rd % RING] / 32768.0f, &sb, &nbk, &pk);
                rd++;
                if (!got)
                    continue;
                msk_pings++;
                msk_ping_mark = 1;
                mark_loops = 50;
                /* the ping and a little around it, from the ring; pieces of MSK_MAX_SEG */
                uint32_t a = sb * 120u >= 360u ? sb * 120u - 360u : 0u, b = (sb + nbk) * 120u + 720u;
                if (b > rd)
                    b = rd;
                if (rd - a > RING)
                    a = rd - RING;
                struct ic_clock c;
                ic_clock(&c);
                for (uint32_t p = a; p + 800u < b; p += MSK_MAX_SEG - 600u) {
                    const uint32_t q = p + MSK_MAX_SEG < b ? p + MSK_MAX_SEG : b;
                    for (uint32_t i = p; i < q; i++)
                        work[i - p] = ring[i % RING] / 32768.0f;
                    const uint32_t k = msk_decode(work, q - p, res, 8);
                    for (uint32_t j = 0; j < k; j++)
                        found(&res[j], &c);
                    if (q == b)
                        break;
                }
            }
        }
        if (mark_loops && !--mark_loops)
            msk_ping_mark = 0;
        ic_sleep_ms(20);
    }
}

/* ---- the band ---- */
enum { D_FRAME = 1u, D_ROWS = 2u, D_BOTTOM = 4u, D_MARK = 8u, D_ALL = 15u };

static void frame(void)
{
    ic_gfx_fill(0, TOP, IC_SCREEN_W, 120, IC_COL_BG);
    ic_gfx_fill(0, TOP, IC_SCREEN_W, 1, IC_COL_FRAME);
    /* over the columns of the rows (12 pixels a character): HHMM, DF, the message */
    ic_gfx_text(4, HEAD_Y, "TIME", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(4 + 5 * 12, HEAD_Y, "DF", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(4 + 9 * 12, HEAD_Y, "MSK144 MESSAGE", 1, IC_COL_TEXT_SUB);
}

static void rows(void)
{
    for (uint32_t i = 0; i < ROWS; i++) {
        const uint32_t y = ROW_Y + ROW_H * i, at = top_row + i;
        ic_gfx_fill(0, y, 470, ROW_H, IC_COL_BG);
        if (at >= n_list)
            continue;
        const struct entry *e = &list[at];
        char b[48], *p = b;
        p = put2(p, e->hh);
        p = put2(p, e->mm);
        *p++ = ' ';
        if (e->df >= 0)
            *p++ = '+';
        p = putn(p, e->df);
        while (p < b + 9)
            *p++ = ' ';
        for (uint32_t k = 0; e->text[k] && k < TEXT_COLS; k++)
            *p++ = e->text[k];
        *p = 0;
        ic_gfx_text(4, y + 1u, b, 2, i == 0u && at == 0u ? IC_COL_TEXT : IC_COL_TEXT_SUB);
    }
    /* the scroll mark */
    ic_gfx_fill(470, ROW_Y, 6, ROW_H * ROWS, IC_COL_BG);
    if (n_list > ROWS) {
        const uint32_t all = ROW_H * ROWS;
        const uint32_t a = ROW_Y + all * top_row / n_list, b = ROW_Y + all * (top_row + ROWS) / n_list;
        ic_gfx_fill(470, a, 6, b > a ? b - a : 1u, IC_COL_SCROLL);
    }
}

static void arrow(uint32_t x, int up, int on)
{
    const uint32_t ink = on ? IC_COL_TEXT : IC_COL_TEXT_OFF;
    const int cx = (int)x + 14, cy = (int)BOT_Y + 11;
    ic_ui_button(x, BOT_Y, 28, 23, IC_BTN_DARK, on ? IC_STATE_NORMAL : IC_STATE_OFF, 0, 0);
    if (up)
        ic_gfx_tri(cx - 6, cy + 4, cx + 6, cy + 4, cx, cy - 5, ink);
    else
        ic_gfx_tri(cx - 6, cy - 4, cx + 6, cy - 4, cx, cy + 5, ink);
}

static void bottom(void)
{
    char b[40], *p = b;
    ic_gfx_fill(0, BOT_Y - 2u, IC_SCREEN_W, IC_SCREEN_H - (BOT_Y - 2u), IC_COL_BG);
    const uint32_t khz = ic_frequency_hz() / 1000u;
    p = putn(p, (int32_t)(khz / 1000u));
    *p++ = '.';
    *p++ = (char)('0' + khz / 100u % 10u);
    p = put2(p, khz % 100u);
    p = put(p, " DEC ");
    p = putn(p, (int32_t)msk_decodes);
    p = put(p, " PINGS ");
    p = putn(p, (int32_t)msk_pings);
    *p = 0;
    ic_gfx_text(4, BOT_Y + 5u, msk_mem_ok ? b : "NO MEMORY", 2, msk_mem_ok ? IC_COL_TEXT : IC_COL_WARN);
    arrow(416, 1, top_row > 0u);
    arrow(448, 0, top_row + ROWS < n_list);
}

static void mark(void)
{
    ic_gfx_fill(420, TOP + 1u, 50, 10, IC_COL_BG);
    if (msk_ping_mark) {
        ic_gfx_circle(424, (int)HEAD_Y + 3, 3, IC_COL_TEAL, 1);
        ic_gfx_text(430, HEAD_Y, "PING", 1, IC_COL_TEAL);
    }
}

/* the band is hidden: the radio draws there, or shows its two bands (IC-9700: dualwatch; the owner, 2026-12-25) */
static int covered(void)
{
    return msk_hidden || ic_ui_two_bands();
}

void on_tick(void)
{
    if (!started) {
        started = 1;
        ui_ok = (uint32_t)ic_overlay_open(0, IC_SCREEN_H);
        ic_log_u32("msk144.thread", ic_thread_start(worker, 0, 16384));
    }
    if (!msk_ready || !ui_ok || ic_launcher_open())
        return;
    if (ic_launcher_epoch() != epoch) {
        epoch = ic_launcher_epoch();
        dirty = D_ALL;
    }
    if (!msk_on || covered()) {
        if (shown) {
            ic_overlay_show(0);
            shown = 0;
        }
        dirty = D_ALL;
        return;
    }
    if (list_gen != seen_gen || top_row != seen_top) {
        seen_gen = list_gen;
        seen_top = top_row;
        dirty |= D_ROWS | D_BOTTOM;
    }
    if (msk_ping_mark != seen_mark) {
        seen_mark = msk_ping_mark;
        dirty |= D_MARK | D_BOTTOM;
    }
    if (ic_frequency_hz() != seen_freq) {
        seen_freq = ic_frequency_hz();
        dirty |= D_BOTTOM;
    }
    if (dirty & D_FRAME) {
        frame();
        dirty = D_ALL & ~D_FRAME;
    } else if (dirty & D_ROWS) {
        rows();
        dirty &= ~D_ROWS;
    } else if (dirty & D_BOTTOM) {
        bottom();
        dirty &= ~D_BOTTOM;
    } else if (dirty & D_MARK) {
        mark();
        dirty &= ~D_MARK;
    } else if (!shown) {
        ic_overlay_window(TOP, 120);
        ic_overlay_show(1);
        shown = 1;
    }
}

void on_touch(void)
{
    uint32_t x, y;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
    if (!press || !msk_on || covered() || ic_launcher_open() || ic_ui_mode_list_open() || y < BOT_Y - 2u)
        return;
    if (x >= 414u && x < 446u && top_row > 0u)
        top_row--;
    else if (x >= 446u && top_row + ROWS < n_list)
        top_row++;
}

void on_flip(const uint32_t *next)
{
    if (!msk_on || !next || !*next || ic_ui_mode_list_open())
        return;
    const uint16_t *fb = (const uint16_t *)*next;
    const uint16_t bg = ic_screen_background(fb);   /* black, or the IC-7300's blue (display type B) */
    uint32_t busy = 0;
    for (uint32_t y = TOP + 4u; y < IC_SCREEN_H && !busy; y += 24u)
        busy = (uint32_t)ic_screen_row_drawn(fb, y, bg);
    msk_hidden = busy;
}

void on_launch(void)
{
    msk_on = !msk_on;
    if (msk_on)
        ic_ui_band_notice("MSK144");
    ic_log(msk_on ? "msk144.on" : "msk144.off");
}

void on_stop(void)
{
    msk_on = 0;
    ic_log("msk144.stop_for_swap");
}
