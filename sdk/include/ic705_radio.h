/* What this radio is, for modules (MIT, see sdk/LICENSE; SDK 0.2.1).
 *
 * The facts of the radio come from one SDK function, ic_radio_info() (any context, no permission),
 * filled at the build from core/models.toml and the profile; the small functions below only read
 * them. None of them says which radio it is: whether a function is there is ic_has(), and what
 * differs is a value here. The name is for a display or a log, never for a decision. */
#ifndef IC705_RADIO_H
#define IC705_RADIO_H

#include "ic705.h"

#define IC_RADIO_RX_RANGES 4

struct ic_radio_info {
    uint32_t size;                       /* sizeof this struct in the resident part: later items are added at the end */
    char name[12];                       /* "IC-705" */
    uint32_t keys[4];                    /* a bit a key code (IC_KEY_*) the radio has, 0..127 */
    struct { uint32_t lo, hi; } rx[IC_RADIO_RX_RANGES];   /* received frequencies in Hz, both inside; hi 0 = no more */
    uint32_t net;                        /* IC_NET_KIND_* */
    /* the module's own button in the radio's mode list (ic_mode_button_*); from_w 0 = no place */
    struct {
        uint16_t from_x, from_y, from_w, from_h;    /* the radio's button it is copied from */
        uint16_t to_x, to_y;                        /* where */
        uint16_t face_x;                            /* a column of that button's face without its label */
        uint16_t cover_x, cover_w;                  /* the columns at the new place that covers the copied label */
        uint16_t text_x, text_y;                    /* the new label: its middle, its top line */
        uint16_t hit_x0, hit_y0, hit_x1, hit_y1;    /* where a touch counts (x1, y1 not inside) */
        uint16_t close_x, close_y;                  /* the list's return button */
    } mode_button;
    uint32_t voice_wav_rate;             /* SDK 0.2.3: the sample rate of the voice memories' files, 0 = none */
};

#define IC_NET_KIND_NONE 0u
#define IC_NET_KIND_WLAN 1u
#define IC_NET_KIND_LAN  2u              /* wired: ic_net_state answers OFF, STATION_JOINING or STATION_UP */

const struct ic_radio_info *ic_radio_info(void);

static inline const char *ic_model_name(void)
{
    return ic_radio_info()->name;
}

/* "WLAN", "LAN", or "" on a radio without a network: for the words on a screen */
static inline const char *ic_net_kind_name(void)
{
    const uint32_t k = ic_radio_info()->net;
    return k == IC_NET_KIND_WLAN ? "WLAN" : k == IC_NET_KIND_LAN ? "LAN" : "";
}

/* SDK 0.2.3. The one sample rate the radio takes in the files of its voice memories (voicetx1.wav ...: PCM,
 * 16 bits): 8000, on the IC-9700 16000; 0 = it has none. A file of another rate counts as empty. For a module
 * that writes such a file; "audio.tx" is 8 kHz on every radio. */
static inline uint32_t ic_voice_tx_wav_rate(void)
{
    return ic_radio_info()->voice_wav_rate;
}

/* 1 = the radio can receive on hz, 0 = it cannot (its manual's receiving range), -1 = not known.
 * It says nothing about transmitting and must not be used for that: the radio's own judgement alone
 * decides (ic_tx_request asks it). */
static inline int ic_rx_covers(uint32_t hz)
{
    const struct ic_radio_info *r = ic_radio_info();
    if (!r->rx[0].hi)
        return -1;
    for (int i = 0; i < IC_RADIO_RX_RANGES && r->rx[i].hi; i++)
        if (hz >= r->rx[i].lo && hz <= r->rx[i].hi)
            return 1;
    return 0;
}

/* 1 = the radio has the key (IC_KEY_*: pushed, it reaches "key.event") */
static inline int ic_key_present(uint32_t code)
{
    return code < 128u ? (int)(ic_radio_info()->keys[code >> 5] >> (code & 31u) & 1u) : 0;
}

/* ---- one button of the module's own in the radio's mode list, at a place the radio leaves empty
 * (permissions "ui.draw" and "ui.input"). On a radio whose profile gives no place, and while the list
 * is closed, all three do nothing and return 0. ---- */

/* buffer: *next of "display.flip" (0 = the one given to ic_screen_use before). It has the look of the
 * list's own buttons; label: 1..4 characters; lit: the look of one that is on. 1 = drawn */
static inline int ic_mode_button_draw(uint32_t buffer, const char *label, int lit)
{
    const struct ic_radio_info *r = ic_radio_info();
    uint32_t n = 0;
    if (!r->mode_button.from_w || !ic_ui_mode_list_open())
        return 0;
    while (label[n])
        n++;
    if (!n || n > 4u)
        return 0;
    if (buffer)
        ic_screen_use(buffer);
    ic_screen_copy(r->mode_button.from_x, r->mode_button.from_y, r->mode_button.from_w, r->mode_button.from_h,
                   r->mode_button.to_x, r->mode_button.to_y);
    for (uint32_t i = 0; i < r->mode_button.cover_w; i++)
        ic_screen_copy(r->mode_button.face_x, r->mode_button.from_y, 1, r->mode_button.from_h,
                       r->mode_button.cover_x + i, r->mode_button.to_y);
    ic_screen_print(r->mode_button.text_x - (n * 6u - 1u), r->mode_button.text_y, label, 2, lit ? 0x87F0u : 0xFFFFu);
    return 1;
}

/* 1 = (x, y) is on the button */
static inline int ic_mode_button_hit(uint32_t x, uint32_t y)
{
    const struct ic_radio_info *r = ic_radio_info();
    return r->mode_button.from_w && ic_ui_mode_list_open()
        && x >= r->mode_button.hit_x0 && x < r->mode_button.hit_x1
        && y >= r->mode_button.hit_y0 && y < r->mode_button.hit_y1;
}

/* from "touch.event" or "ui.tick": closes the list as a touch on its return button does. 1 = asked */
static inline int ic_mode_list_close(void)
{
    const struct ic_radio_info *r = ic_radio_info();
    if (!r->mode_button.from_w || !ic_ui_mode_list_open())
        return 0;
    return ic_touch_inject(r->mode_button.close_x, r->mode_button.close_y, 3) != 0;
}

#endif
