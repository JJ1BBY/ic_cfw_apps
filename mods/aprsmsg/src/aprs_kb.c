/* SPDX-License-Identifier: MIT */
/* APRS MSG's keyboard (aprs_kb.h). */
#include "../../aprs/src/aprs_kb.h"
#include "../../aprs/src/aprs_msg.h"

static const char *const rows[2][KB_ROWS] = {
    {"1234567890", "QWERTYUIOP", "ASDFGHJKL\001", "ZXCVBNM,.?"},
    {"1234567890", "!\"#$%&'()*", "+-/:;<=>@\001", "[]^_\\`}?.,"},
};

void kb_open(struct aprs_kb *k, const char *to)
{
    uint32_t i = 0;
    for (; to && to[i] && i < 9u; i++)
        k->to[i] = to[i];
    k->to[i] = 0;
    k->text[0] = 0;
    k->sym = 0;
    k->field = aprs_msg_call_ok(k->to) ? KB_TEXT : KB_TO;
}

int kb_key(const struct aprs_kb *k, uint32_t r, uint32_t c)
{
    return r < KB_ROWS && c < KB_COLS ? rows[k->sym ? 1 : 0][r][c] : 0;
}

void kb_bottom(int code, uint32_t *x, uint32_t *w)
{
    static const uint16_t at[5][2] = {{4, 92}, {100, 62}, {166, 150}, {320, 62}, {386, 90}};
    const uint32_t i = code >= KB_CANCEL && code <= KB_ENT ? (uint32_t)(code - KB_CANCEL) : 0u;
    *x = at[i][0];
    *w = at[i][1];
}

int kb_hit(const struct aprs_kb *k, uint32_t x, uint32_t y)
{
    if (y >= KB_BOT_Y - 2u) {
        for (int code = KB_CANCEL; code <= KB_ENT; code++) {
            uint32_t bx, bw;
            kb_bottom(code, &bx, &bw);
            if (x >= bx && x < bx + bw)
                return code;
        }
        return KB_NONE;
    }
    if (y < KB_Y || x < KB_X)
        return KB_NONE;
    const uint32_t r = (y - KB_Y) / KB_ROW, c = (x - KB_X) / KB_PITCH;
    if (r >= KB_ROWS || c >= KB_COLS || (y - KB_Y) % KB_ROW >= KB_H + 2u || (x - KB_X) % KB_PITCH >= KB_W + 1u)
        return KB_NONE;
    return kb_key(k, r, c);
}

int kb_press(struct aprs_kb *k, int code)
{
    char *const t = k->field == KB_TO ? k->to : k->text;
    const uint32_t max = k->field == KB_TO ? 9u : MSG_TEXT;
    uint32_t n = 0;
    while (t[n])
        n++;
    switch (code) {
    case KB_NONE:
        return 0;
    case KB_CANCEL:
        return 3;
    case KB_SYM:
        k->sym = !k->sym;
        return 1;
    case KB_DEL:
        if (n) {
            t[n - 1u] = 0;
        } else if (k->field == KB_TEXT) {
            k->field = KB_TO;                 /* DEL in an empty text: back to the addressee */
        }
        return 1;
    case KB_CLR:
        t[0] = 0;
        return 1;
    case KB_ENT:
        if (k->field == KB_TO) {
            if (!aprs_msg_call_ok(k->to))
                return 0;
            k->field = KB_TEXT;
            k->sym = 0;
            return 1;
        }
        return aprs_msg_text_ok(k->text) ? 2 : 0;
    case KB_SPACE:
        if (k->field == KB_TO) {             /* no space in a call sign: SPACE goes on to the text */
            if (!aprs_msg_call_ok(k->to))
                return 0;
            k->field = KB_TEXT;
            k->sym = 0;
            return 1;
        }
        code = ' ';
        break;
    default:
        break;
    }
    if (code < 0x20 || code > 0x7E || n >= max)
        return 0;
    if (k->field == KB_TO) {
        /* a call sign: letters, digits and '-' */
        if (!((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == '-'))
            return 0;
    } else if (code == '|' || code == '~' || code == '{') {
        return 0;
    }
    t[n] = (char)code;
    t[n + 1u] = 0;
    return 1;
}
