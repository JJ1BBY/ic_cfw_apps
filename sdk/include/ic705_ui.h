/* SDK: drawing in colour on the layer over the radio's screen, in the radio's
 * own style (: the colours and sizes measured on the radio's
 * screens). MIT, see sdk/LICENSE. Permission "ui.draw"; open the layer first
 * (ic_overlay_open). Colours are 0xAARRGGBB (alpha 0 = the radio's screen
 * shows through, 0xFF = opaque). With the plain layer (ic_gfx_colors() == 2:
 * the colour buffer could not be had) a light colour draws ink 1 and a dark
 * one ink 0. Call from a thread or "ui.tick", not from "audio.rx". */
#ifndef IC705_UI_H
#define IC705_UI_H
#include <stdint.h>

/* ---- colour tokens ---- */
#define IC_COL_CLEAR        0x00000000u   /* the radio's screen shows through */
#define IC_COL_BG           0xFF000000u
#define IC_COL_FRAME        0xFF4A484Au   /* screen edge, separators, title bar line */
#define IC_COL_TITLE_BG     0xFF393839u
#define IC_COL_DIM          0x87000000u   /* over the radio's screen behind a dialog (~47 %) */
#define IC_COL_DIALOG_FRAME 0xFFA4A1A4u
#define IC_COL_TEXT         0xFFFFFFFFu
#define IC_COL_TEXT_SUB     0xFF838183u   /* a list row's value */
#define IC_COL_TEXT_VALUE   0xFF737173u   /* a grid button's value */
#define IC_COL_TEXT_OFF     0xFF393C39u   /* cannot be chosen */
#define IC_COL_TEXT_ON_LIGHT 0xFF000000u
#define IC_COL_SELECT       0xFF5AA1CDu   /* the cursor row */
#define IC_COL_ROW_PRESSED  0xFF294C62u   /* a list row with the finger on it (text black) */
#define IC_COL_TEXT_PRESSED 0xFF7B7D7Bu   /* white text on a pressed button */
#define IC_COL_TEXT_VALUE_PRESSED 0xFF313431u
#define IC_COL_SCROLL       0xFF6A6D6Au
#define IC_COL_TEAL         0xFF00757Bu
#define IC_COL_TEAL_EDGE    0xFF185552u
#define IC_COL_ORANGE       0xFFEE6508u
#define IC_COL_ORANGE_RING  0xFF623D10u
#define IC_COL_ORANGE_EDGE  0xFF5A4420u
#define IC_COL_TX_RED       0xFFEE1020u
#define IC_COL_METER_RED    0xFFDE1C29u
#define IC_COL_METER_SCALE  0xFF838583u
#define IC_COL_WARN         0xFFFFB210u   /* the warning triangle (white edge, black mark) */

/* ---- shapes ---- */
int ic_gfx_colors(void);                                     /* 256 (colour layer) or 2 (plain) */
void ic_gfx_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t argb);
/* top to bottom: one colour per line, in up to 16 steps */
void ic_gfx_vgrad(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t top, uint32_t bottom);
/* rounded corners: radius 0..8 pixels; border 0 = none */
void ic_gfx_rrect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t radius,
                  uint32_t top, uint32_t bottom, uint32_t border);
void ic_gfx_frame(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t radius, uint32_t argb);
void ic_gfx_line(int x0, int y0, int x1, int y1, uint32_t argb);
void ic_gfx_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t argb);
void ic_gfx_circle(int cx, int cy, int r, uint32_t argb, int filled);
/* the SDK's 5 x 7 letters at scale 1..4 (6 * scale wide each); returns the x after */
uint32_t ic_gfx_text(uint32_t x, uint32_t y, const char *s, int scale, uint32_t argb);
uint32_t ic_gfx_text_width(const char *s, int scale);
/* make what is in the area darker (behind a dialog): alpha 0..255 of black */
void ic_gfx_dim(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t alpha);

/* ---- text in the radio's own font ----
 * The firmware draws it with its own fonts; the SDK blends it into the
 * colour layer. Queued: drawn at the display's next frame (a few to a few
 * tens of ms later; the SDK asks the firmware for a frame). y is the top of
 * a size-high box; sizes 6..24 pixels (10, 14, 17 are the fastest);
 * at most 240 pixels wide (longer text is cut). UTF-8: ASCII, hiragana,
 * katakana and a few marks (others show "?"); kanji in Shift_JIS through
 * ic_text_sjis. Returns 1 queued, 0 not (full, too long, size). Without the
 * profile's [text] (another firmware), ic_text draws the 5 x 7 letters. */
enum { IC_TEXT_LEFT = 0, IC_TEXT_CENTRE = 1, IC_TEXT_RIGHT = 2, IC_TEXT_DIGITS = 4 };
int ic_text(int x, int y, const char *utf8, int size, uint32_t argb, int align);
int ic_text_sjis(int x, int y, const char *sjis, int len, int size, uint32_t argb, int align);
int ic_text_pending(void);                                   /* strings still queued */

/* ---- the radio's parts ---- */
enum { IC_BTN_DARK, IC_BTN_GREY, IC_BTN_BLUE, IC_BTN_LIGHT };
enum { IC_STATE_NORMAL, IC_STATE_ON_TEAL, IC_STATE_ON_ORANGE, IC_STATE_OFF, IC_STATE_PRESSED };
/* the whole layer opaque black (a full-screen panel) */
void ic_ui_panel(void);
/* the title bar (rows 0..23); page "1/4" at the right, or 0 */
void ic_ui_title(const char *title, const char *page);
/* a button: face style, state, its name (centred) and an optional second
 * line under it (a grid button's value), or 0 */
void ic_ui_button(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int style, int state,
                  const char *label, const char *value);
/* a row of the full-screen list (row 0..3: y 24 + 62 * row); value at the
 * bottom right, or 0; selected 1 = the cursor row, 2 = the finger on it */
void ic_ui_list_row(uint32_t row, const char *name, const char *value, int selected);
/* the scroll mark at x 413..419: the rows first..first+shown-1 of total */
void ic_ui_scrollbar(uint32_t first, uint32_t shown, uint32_t total);
/* the side buttons at x 422..476: up, down (y 26, 119; 86 high), back (y 226);
 * each 0 = not shown, 1 = shown, 2 = pressed */
void ic_ui_side_buttons(int up, int down, int back);
/* a question over what is shown: the rest dimmed, a window with a warning
 * mark, the text, and two buttons (focus 0 = yes, 1 = no, -1 none) */
void ic_ui_dialog(const char *text, const char *yes, const char *no, int focus);
/* where the dialog's buttons are, to compare with a touch: 0 none, 1 yes, 2 no */
int ic_ui_dialog_hit(uint32_t x, uint32_t y);

#endif
