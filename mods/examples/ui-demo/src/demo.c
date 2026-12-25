/* Example: the parts of drawn with sdk/include/ic705_ui.h, MIT.
 * Chosen in the launcher: screen 1; MULTI: the next screen; EXIT: closed.
 * The tests read the colours of the screens it draws. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"

volatile uint32_t screen;                 /* 0 closed, 1.. shown */
volatile int32_t dial_total[4];           /* steps of each dial while shown (input held) */
static uint32_t drawn, epoch, dialog_pending;

static void list_screen(void)
{
    static const char *const names[4] = {"TONE CONTROL", "FUNCTION", "MY STATION", "DV SET"};
    ic_ui_panel();
    ic_ui_title("SET", "1/4");
    for (uint32_t i = 0; i < 4; i++)
        ic_ui_list_row(i, names[i], i == 1 ? "SSB" : 0, i == 0 ? 1 : i == 2 ? 2 : 0);   /* row 2: pressed */
    ic_ui_scrollbar(0, 4, 16);
    ic_ui_side_buttons(1, 2, 1);                                                  /* down: pressed */
}

static void grid_screen(void)
{
    static const char *const names[10] = {"P.AMP", "AGC", "NOTCH", "NB", "NR", "SPLIT", "VOX", "COMP", "TBW", "MONI"};
    static const char *const values[10] = {"P.AMP1", "MID", "OFF", "OFF", "OFF", "OFF", "OFF", "OFF", "WIDE", "OFF"};
    static const int states[10] = {IC_STATE_ON_TEAL, IC_STATE_ON_TEAL, 0, 0, IC_STATE_ON_ORANGE,
                                   0, IC_STATE_OFF, 0, IC_STATE_ON_TEAL, 0};
    ic_ui_panel();
    ic_ui_title("FUNCTION", 0);
    for (uint32_t i = 0; i < 10; i++) {
        uint32_t cx = (uint32_t[]){50, 143, 240, 333, 427}[i % 5], cy = i < 5 ? 78u : 174u;
        ic_ui_button(cx - 42u, cy - 42u, 84, 84, IC_BTN_DARK, states[i], names[i], values[i]);
    }
    ic_ui_button(402, 226, 70, 40, IC_BTN_DARK, IC_STATE_NORMAL, "<", 0);
}

static void slider_screen(void)
{
    ic_ui_panel();
    ic_ui_title("LCD BACKLIGHT", 0);
    ic_ui_button(50, 92, 77, 43, IC_BTN_GREY, IC_STATE_NORMAL, "-", 0);
    ic_ui_button(353, 92, 77, 43, IC_BTN_GREY, IC_STATE_NORMAL, "+", 0);
    ic_gfx_frame(156, 109, 167, 9, 0, 0xFFD5D2D5u);
    ic_gfx_vgrad(157, 110, 118, 7, 0xFF4AA5CDu, 0xFF4A89A4u);
    ic_gfx_text(225, 126, "71%", 2, IC_COL_TEXT);
    ic_ui_button(161, 174, 158, 43, IC_BTN_LIGHT, IC_STATE_NORMAL, "AUTO", 0);
    ic_ui_button(2, 24, 84, 29, IC_BTN_BLUE, IC_STATE_NORMAL, "USB", 0);
    ic_ui_button(422, 226, 55, 43, IC_BTN_DARK, IC_STATE_PRESSED, "<", 0);
}

/* the radio's own font (ic_text): sizes, a cursor row, kana, kanji as Shift_JIS */
static void text_screen(void)
{
    static const char nihon[] = {(char)0x93, (char)0xFA, (char)0x96, (char)0x7B};   /* 日本 in Shift_JIS */
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    ic_text(240, 3, "TEXT", 14, IC_COL_TEXT, IC_TEXT_CENTRE);
    ic_text(469, 3, "5/5", 14, IC_COL_TEXT, IC_TEXT_RIGHT);
    ic_ui_list_row(0, 0, 0, 1);
    ic_text(12, 40, "FT8 CQ JA1ZZZ PM95", 18, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
    ic_text(12, 100, "Size 10 abc", 10, IC_COL_TEXT, IC_TEXT_LEFT);
    ic_text(200, 100, "Size 17 Abc", 17, IC_COL_TEXT_SUB, IC_TEXT_LEFT);
    ic_text(12, 140, "カナ ひらがな ー・", 18, IC_COL_TEXT, IC_TEXT_LEFT);
    ic_text_sjis(300, 140, nihon, 4, 24, IC_COL_ORANGE, IC_TEXT_LEFT);
    ic_text(12, 190, "14.074.00", 24, IC_COL_TEXT, IC_TEXT_LEFT | IC_TEXT_DIGITS);
}

static void draw(uint32_t s)
{
    if (s == 1)
        list_screen();
    else if (s == 2)
        grid_screen();
    else if (s == 3) {
        list_screen();
        dialog_pending = 1;                    /* over the list once its text is drawn (on_tick) */
    } else if (s == 4)
        slider_screen();
    else if (s == 5)
        text_screen();
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    ic_log_u32("uidemo.drawn", s);
}

void on_launch(void)
{
    if (screen)
        return;
    if (!ic_overlay_open(0, IC_SCREEN_H))
        return;
    ic_log_u32("uidemo.colors", (uint32_t)ic_gfx_colors());
    ic_input_grab(1);
    screen = 1;
}

void on_key(uint32_t k)
{
    if (!screen)
        return;
    if (k == IC_KEY_MULTI)
        screen = screen % 5u + 1u;
    else if (k == IC_KEY_EXIT) {
        screen = 0;
        ic_overlay_show(0);
        ic_input_grab(0);
        drawn = 0;
    }
}

void on_tick(void)
{
    if (ic_launcher_open())
        return;
    uint32_t s = screen, e = ic_launcher_epoch();
    for (int d = 0; d < 4; d++) {
        int n = ic_dial_delta(d);              /* read every tick: steps while closed are dropped */
        if (s)
            dial_total[d] += n;
    }
    /* text is drawn at the display's next frames (ic_text queues it): what goes over
     * it is drawn when nothing waits any more */
    if (dialog_pending && s == 3 && !ic_text_pending()) {
        dialog_pending = 0;
        ic_ui_dialog("RESET ALL?", "YES", "NO", 1);
    }
    if (s && (s != drawn || e != epoch)) {
        drawn = s;
        epoch = e;
        draw(s);
    }
}
