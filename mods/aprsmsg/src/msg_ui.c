/* SPDX-License-Identifier: MIT */
/* APRS MSG's two pages (aprs_msgui.h): the messages and the keyboard, drawn with the SDK's
 * shapes and its 5 x 7 letters, in the radio's colours. Every text and
 * button is recorded with ui_rec for the tests' overlap check, as ui.c does. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "../../aprs/src/ui.h"
#include "../../aprs/src/aprs_msgio.h"
#include "../../aprs/src/aprs_msgui.h"

static void btn(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int state, const char *label)
{
    ic_ui_button(x, y, w, h, IC_BTN_DARK, state, 0, 0);
    ui_rec((int)x, (int)y, (int)w, (int)h);
    ui_txt(x + (w - ic_gfx_text_width(label, 2) + 2u) / 2u, y + (h - 14u) / 2u, label, 2,
        state == IC_STATE_OFF ? IC_COL_TEXT_OFF : IC_COL_TEXT);
}

static const char *state_text(const struct aprs_msg_item *e, char *b)
{
    switch (e->state) {
    case MSG_QUEUED:
        return "WAITING";
    case MSG_SENT: {
        char *p = ui_put(b, "SENT ");
        *p++ = (char)('0' + e->tries);
        ui_put(p, "/5");
        return b;
    }
    case MSG_ACKED:
        return "ACKED";
    case MSG_REJECTED:
        return "REJECTED";
    case MSG_GAVE_UP:
        return "GAVE UP";
    case MSG_CANCELLED:
        return "CANCELLED";
    default:
        return "";
    }
}

/* the message shown in row r (the newest first), or -1 */
static int32_t row_index(const struct aprs_msg *m, const struct msgui *u, uint32_t r)
{
    const uint32_t at = u->top + r;
    return m && at < m->n ? (int32_t)(m->n - 1u - at) : -1;
}

void msgui_draw_list(const struct msgui *u, int force)
{
    static uint32_t seen_gen = ~0u, seen_top = ~0u, seen_tx = 2u;
    static int32_t seen_sel = -2;
    const struct aprs_msg *m = msgio_state();
    const uint32_t gen = m ? m->gen : 0u;
    if (!force && gen == seen_gen && u->top == seen_top && u->sel == seen_sel && u->tx_on == seen_tx)
        return;
    seen_gen = gen;
    seen_top = u->top;
    seen_sel = u->sel;
    seen_tx = u->tx_on;
    ui_rec_reset();
    ic_ui_panel();
    ic_ui_title("APRS MSG", 0);
    if (!u->tx_on)                           /* nothing of ours goes out (no acks either) while sending is off */
        ui_txt(4, 8, "TX IS OFF", 1, IC_COL_WARN);
    const uint32_t n = m ? m->n : 0u;
    if (!n)
        ui_txt(72, MSGUI_Y + 6u, "NO MESSAGES YET", 2, IC_COL_TEXT_SUB);
    for (uint32_t r = 0; r < MSGUI_ROWS; r++) {
        const int32_t i = row_index(m, u, r);
        if (i < 0)
            break;
        const struct aprs_msg_item *e = &m->item[i];
        const uint32_t y = MSGUI_Y + MSGUI_ROW_H * r;
        const int sel = i == u->sel, in = e->state == MSG_IN;
        const uint32_t ink = sel ? IC_COL_TEXT_ON_LIGHT : in && e->unread ? IC_COL_ORANGE : IC_COL_TEXT;
        const uint32_t sub = sel ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT_SUB;
        char b[16];
        if (sel) {                           /* the chosen row: a blue band (its box holds the row's texts) */
            ic_gfx_fill(0, y - 1u, MSGUI_W, MSGUI_ROW_H - 1u, IC_COL_SELECT);
            ui_rec(0, (int)y - 1, (int)MSGUI_W, (int)MSGUI_ROW_H - 1);
        }
        ui_two(b, e->hh);
        b[2] = ':';
        ui_two(b + 3, e->mm);
        b[5] = 0;
        ui_txt(4, y, b, 2, sub);
        ui_txt(72, y, in ? "<" : ">", 2, sub);
        ui_txt(92, y, e->peer, 2, ink);
        if (!in) {
            const char *st = state_text(e, b);
            ui_txt(MSGUI_W - 4u - ic_gfx_text_width(st, 2), y, st, 2,
                sel ? IC_COL_TEXT_ON_LIGHT : e->state == MSG_ACKED ? IC_COL_TEXT : e->state == MSG_SENT
                || e->state == MSG_QUEUED ? IC_COL_ORANGE : IC_COL_WARN);
        }
        ui_txt(4, y + 16u, e->text, 1, ink);    /* the whole text: 67 characters are 402 pixels */
    }
    const int has = u->sel >= 0 && m && (uint32_t)u->sel < n;
    const int waits = has && (m->item[u->sel].state == MSG_QUEUED || m->item[u->sel].state == MSG_SENT);
    btn(4, MSGUI_BOT_Y, 100, MSGUI_BOT_H, IC_STATE_NORMAL, "NEW");
    btn(110, MSGUI_BOT_Y, 124, MSGUI_BOT_H, has ? IC_STATE_NORMAL : IC_STATE_OFF, "REPLY");
    btn(240, MSGUI_BOT_Y, 136, MSGUI_BOT_H, waits ? IC_STATE_NORMAL : IC_STATE_OFF, "CANCEL");
    ui_side(u->top > 0, u->top + MSGUI_ROWS < n, 1);
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    aprs_layout_seq++;
    aprs_draws++;
}

int msgui_hit(const struct msgui *u, uint32_t x, uint32_t y, int32_t *index)
{
    *index = -1;
    if (x >= 420u)
        return y >= 224u ? MSGUI_BACK : y >= 119u && y < 205u ? MSGUI_DOWN : y >= 26u && y < 112u ? MSGUI_UP : MSGUI_NONE;
    if (y >= MSGUI_BOT_Y - 2u)
        return x >= 4u && x < 104u ? MSGUI_NEW : x >= 110u && x < 234u ? MSGUI_REPLY
               : x >= 240u && x < 376u ? MSGUI_CANCEL : MSGUI_NONE;
    if (y >= MSGUI_Y && y < MSGUI_Y + MSGUI_ROW_H * MSGUI_ROWS) {
        *index = row_index(msgio_state(), u, (y - MSGUI_Y) / MSGUI_ROW_H);
        return MSGUI_ROW;
    }
    return MSGUI_NONE;
}

/* the input: "TO JA1ABC-9" and how full the text is, then the text on two lines of 34 */
static void kb_input(const struct msgui *u)
{
    const struct aprs_kb *k = &u->kb;
    char b[40], *p;
    uint32_t n = 0;
    while (k->text[n])
        n++;
    ic_gfx_fill(0, 0, IC_SCREEN_W, KB_Y - 2u, IC_COL_BG);
    p = ui_put(b, "TO ");
    p = ui_put(p, k->to);
    if (k->field == KB_TO)
        ui_put(p, "_");
    ui_txt(4, 4, b, 2, k->field == KB_TO ? IC_COL_TEXT : IC_COL_TEXT_SUB);
    if (u->notice) {
        ui_txt(232, 8, "TX IS OFF: NOT SENT", 1, IC_COL_WARN);
    } else if (k->field == KB_TEXT) {
        ui_two(b, n);
        ui_put(b + 2, "/67");
        ui_txt(444, 8, b, 1, IC_COL_TEXT_SUB);
    }
    if (k->field == KB_TEXT) {
        uint32_t i = 0;
        for (; i < 34u && i < n; i++)
            b[i] = k->text[i];
        if (n < 34u)
            b[i++] = '_';
        b[i] = 0;
        ui_txt(4, 26, b, 2, IC_COL_TEXT);
        if (n >= 34u) {
            for (i = 0; 34u + i < n; i++)
                b[i] = k->text[34u + i];
            if (n < MSG_TEXT)
                b[i++] = '_';
            b[i] = 0;
            ui_txt(4, 44, b, 2, IC_COL_TEXT);
        }
    }
}

void msgui_draw_kb(const struct msgui *u, int force)
{
    static uint32_t seen_gen = ~0u, seen_sym = 2u;
    const struct aprs_kb *k = &u->kb;
    if (!force && u->kb_gen == seen_gen)
        return;
    const int keys = force || k->sym != seen_sym;
    seen_gen = u->kb_gen;
    seen_sym = k->sym;
    if (keys) {
        static const char *const bot[] = {"CANCEL", "SYM", "SPACE", "CLR", "ENT"};
        ui_rec_reset();
        ic_ui_panel();
        for (uint32_t r = 0; r < KB_ROWS; r++)
            for (uint32_t c = 0; c < KB_COLS; c++) {
                const int ch = kb_key(k, r, c);
                char s[4] = {(char)ch, 0, 0, 0};
                const uint32_t x = KB_X + KB_PITCH * c, y = KB_Y + KB_ROW * r;
                ic_ui_button(x, y, KB_W, KB_H, IC_BTN_GREY, IC_STATE_NORMAL, 0, 0);
                ui_rec((int)x, (int)y, (int)KB_W, (int)KB_H);
                if (ch == KB_DEL)
                    ui_txt(x + 5u, y + 11u, "DEL", 2, IC_COL_TEXT);
                else
                    ui_txt(x + 16u, y + 11u, s, 2, IC_COL_TEXT);
            }
        for (int code = KB_CANCEL; code <= KB_ENT; code++) {
            uint32_t x, w;
            kb_bottom(code, &x, &w);
            btn(x, KB_BOT_Y, w, KB_BOT_H, IC_STATE_NORMAL, code == KB_SYM && k->sym ? "ABC" : bot[code - KB_CANCEL]);
        }
        ic_overlay_window(0, IC_SCREEN_H);
        ic_overlay_show(1);
    }
    kb_input(u);
    aprs_layout_seq++;
    aprs_draws++;
}
