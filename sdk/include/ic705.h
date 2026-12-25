/* IC-705 module SDK, version 0.1 (MIT, see sdk/LICENSE).
 *
 * A module is plain C compiled for ARM (no floating point, no C library).
 * Hook functions are named in module.toml; they run inside the firmware's
 * own tasks and must return quickly (no waiting loops). There is no memory
 * protection: a module can break the radio's firmware, so keep to this API.
 * Project rule: nothing may change the transmit frequency range. Transmit
 * audio for modulations such as FT8 is the permission "tx" (hook audio.tx).
 */
#ifndef IC705_H
#define IC705_H

#include <stdint.h>

#define IC_SDK_VERSION_MAJOR 0
#define IC_SDK_VERSION_MINOR 2
#define IC_SDK_VERSION_PATCH 3        /* 0.2.1: ic705_radio.h, ic705_band.h, ic_tx_frequency_hz;
                                       * 0.2.2: ic_ui_two_bands, ic_ui_band_notice, ic_my_position;
                                       * 0.2.3: ic_voice_tx_wav_rate (ic705_radio.h) */

/* The screen, in pixels: the same on every radio a module file is built for (core/models.toml
 * `screen`; the harness refuses a file for radios whose screens differ). */
#define IC_SCREEN_W 480u
#define IC_SCREEN_H 272u

/* A radio with two receivers (MAIN and SUB bands): the receive audio ("audio.rx"), the frequency
 * and mode this API reads and sets (ic_frequency_hz, ic_radio_tune, ic_radio_mode) and the
 * launcher's modes are the MAIN band's, the one the radio transmits on. The SDK never switches
 * the bands, swaps them or picks the one to transmit on: that stays with the radio's own keys. */

/* Key codes passed to the "key.event" hook (presses only). The IC-705 and the IC-7300 both have
 * MIC UP / DOWN, VOX, MENU, FUNCTION, MSCOPE, QUICK, EXIT, AUTOTUNE, LOCK, RIT, MULTI and PBT (and
 * the IC-9700's manual names them all): a module that keeps to these works the same on each.
 * A radio's other keys reach modules by its profile's [key_map] (CALL and AF are the IC-705's). */
enum {
    IC_KEY_MIC_UP = 0x01, IC_KEY_MIC_DOWN = 0x02,
    IC_KEY_CALL = 0x03,          /* CALL/DR (held about 1 s: DR) */
    IC_KEY_VOX = 0x04,           /* VOX/BK-IN; the user can set it to TRANSMIT */
    IC_KEY_AUTOTUNE = 0x0B,      /* AUTOTUNE/RX>CS (can be set to other functions) */
    IC_KEY_LOCK = 0x0C,          /* SPEECH/LOCK */
    IC_KEY_MENU = 0x05, IC_KEY_FUNCTION = 0x06, IC_KEY_MSCOPE = 0x07,
    IC_KEY_QUICK = 0x08, IC_KEY_EXIT = 0x09, IC_KEY_RIT = 0x0D,
    IC_KEY_MULTI = 0x10, IC_KEY_PBT = 0x11, IC_KEY_AF = 0x12,
};

/* Hook "audio.rx" (permission "audio.read"): receive audio as the radio's
 * DSP delivers it on SSIF0, 48 kHz, signed 16-bit, IC_AUDIO_RX_BLOCK samples
 * per call. Runs in a timer interrupt: copy the samples and return. */
#define IC_AUDIO_RX_RATE 48000
#define IC_AUDIO_RX_BLOCK 36

/* Hook "audio.tx" (permission "tx"): while a voice transmission asked for
 * with ic_tx_request (IC_TX_VOICE) is on the air, the next transmit samples
 * (8 kHz, signed 16-bit) before they go to the DSP; the handler may replace
 * them. Not called for a voice memory the user sends from the radio's own
 * buttons. The rate is the same on every radio: on the IC-9700, whose own is
 * 16 kHz, the resident part doubles it. Runs in a firmware thread. This changes the transmitted audio
 * only, never the transmit frequency. */
#define IC_AUDIO_TX_RATE 8000
#define IC_AUDIO_TX_BLOCK 6

/* ---- transmitting (permission "tx", SDK 0.2) ----
 * Every transmission goes through one request: the SDK checks before keying
 * (the radio not transmitting, no other request, the radio's own "may
 * transmit" judgement, the channel clear for clear_ms), keys through the
 * radio's own paths only (a voice-TX memory, or the radio's CW keyer), and
 * stops it: at its end, at ic_tx_end, at max_ms (counted on the radio's
 * millisecond counter), and when the module is taken out. One request at a
 * time. The user's PTT always wins: a waiting request is dropped when the
 * radio starts transmitting by itself. The transmit frequency, power,
 * modulation settings and the radio's own checks are never touched. */
#define IC_TX_VOICE 1                 /* voice memory T<channel+1>; the sound from "audio.tx" */
#define IC_TX_CW    2                 /* text to the radio's own CW keyer (its speed, break-in) */
#define IC_TX_DV    3                 /* a line of D-STAR slow data through the radio's own DV data path
                                         (as from USB(B)); the radio keys by itself ("DV data TX" Auto).
                                         The SDK adds a LF and queues the line twice */
#define IC_TX_VOICE_MAX_MS 30000u     /* the owner's limits (2026-12-17) */
#define IC_TX_CW_MAX_MS    90000u
#define IC_TX_TEXT_MAX     128
#define IC_TX_DV_TEXT_MAX  200
#define IC_TX_DV_MAX_MS    30000u     /* as voice (2026-12-18)  */
struct ic_tx_req {
    uint8_t  kind;                    /* IC_TX_VOICE or IC_TX_CW */
    uint8_t  channel;                 /* IC_TX_VOICE: voice memory 0..7 (its file must be there) */
    uint16_t clear_ms;                /* clear this long before keying (0 = at the next check) */
    uint32_t max_ms;                  /* from keying to the stop: 1..IC_TX_*_MAX_MS */
    uint32_t give_up_ms;              /* not keyed within this: IC_TX_E_BUSY (0 = 10000) */
    const char *text;                 /* IC_TX_CW: 1..IC_TX_TEXT_MAX characters; IC_TX_DV: 1..IC_TX_DV_TEXT_MAX; copied */
};
/* the states of a request */
#define IC_TX_WAITING 1               /* waiting for a clear channel */
#define IC_TX_ON      2               /* on the air */
#define IC_TX_DONE    3               /* ended normally (its end, or ic_tx_end) */
#define IC_TX_CANCELLED 4             /* ic_tx_end while it waited: it never went on the air */
/* refusals and abnormal ends (negative) */
#define IC_TX_E_CONTEXT (-1)          /* not called from ui.tick, touch.event, key.event or key.filter */
#define IC_TX_E_ARG     (-2)          /* bad kind, channel, max_ms or text */
#define IC_TX_E_OTHER   (-3)          /* another transmission (the radio's, the user's PTT, another request) */
#define IC_TX_E_EMPTY   (-4)          /* the voice memory has no file */
#define IC_TX_E_MODE    (-5)          /* CW: not CW / CW-R, or break-in OFF; DV: not DV, DV data TX not Auto,
                                         DV fast data ON, MY call sign empty, or the DV data path in use */
#define IC_TX_E_INHIBIT (-6)          /* the radio's own judgement: it may not transmit now; or a state in which the SDK
                                         does not (IC-9700: DD, satellite, dualwatch, SUB operated), also one that
                                         came while on the air: the SDK stopped it */
#define IC_TX_E_BUSY    (-7)          /* the channel did not clear within give_up_ms */
#define IC_TX_E_TIMEOUT (-8)          /* stopped by the SDK at max_ms */
#define IC_TX_E_STOPPED (-9)          /* stopped because the module was taken out */
#define IC_TX_E_RADIO   (-10)         /* the radio did not go on the air (it refused) */
#define IC_TX_E_LOCKED  (-11)         /* refused: an earlier stop did not take; until the module starts again */
/* > 0: the request's handle; < 0: refused at once (above). From "ui.tick",
 * "touch.event", "key.event" or "key.filter" only; the keying itself happens
 * in the SDK's next ui.tick. */
int ic_tx_request(const struct ic_tx_req *r);
/* IC_TX_WAITING, IC_TX_ON, IC_TX_DONE, IC_TX_CANCELLED, a negative end, or 0 (an unknown
 * handle); anywhere. A finished request keeps its end until another request finishes. */
int ic_tx_state_of(int handle);
/* stop it (or drop it while waiting); anywhere; done at the SDK's next ui.tick */
void ic_tx_end(int handle);
/* the module's own "the channel is in use" (a packet, a signal near our frequency): 1 = busy. A
 * request waits for clear_ms without it. Cleared when the module is taken out. */
void ic_tx_channel_busy(int busy);
/* the radio's own voice TX: 1 while it plays a memory (any, also the user's) */
int ic_voice_tx_busy(void);
/* what the firmware knows of memory T<ch+1>: 0 = recorded, 1 = empty,
 * 2 = a file the radio does not take (IC-9700: its rate, ic_voice_tx_wav_rate), 3 = not checked yet */
int ic_voice_tx_memory(uint32_t ch);
/* ask the firmware to check the voice TX files again (as when a card goes
 * in); returns 0 if its file thread was busy (try again later) */
int ic_voice_tx_rescan(void);

/* permission "ui.input": while grabbed, what a "key.filter" handler returns is
 * what the firmware sees (return 0 to keep a key from it). Grab only while
 * the module shows its own full-screen panel. EXIT pressed twice in a row
 * always releases the grab (the harness checks it, not the module). */
void ic_input_grab(int on);
int ic_input_grabbed(void);
/* the touch panel now (call from "touch.event"): 1 and the screen position
 * (0..479, 0..271) while touched, else 0. It is the finger itself: the same
 * while the touch is hidden from the firmware (ic_input_grab) or one is
 * injected (ic_touch_inject) */
int ic_touch(uint32_t *x, uint32_t *y);
/* permission "ui.input": make the firmware see a touch at (x, y) for the
 * next `polls` touch readings (1..50), then a release; e.g. to press a button
 * of the radio's own screen. The module's own touch.event handler still sees
 * the real touch. SDK 0.2: only at the places the profile lists
 * ([[touch_targets]], e.g. the mode list's return button while the list is
 * open; nothing that transmits); 1 = done, 0 = refused.
 * See ic_touch_inject below. */
/* permission "ui.input": the dials. Steps turned since the
 * module's last call for that dial (+ = up / clockwise [G], the first call 0).
 * They are counts, not key codes: key.event never sees the dials. While the
 * module holds the input (ic_input_grab), the firmware does not act on them. */
enum { IC_DIAL_MAIN = 0, IC_DIAL_MULTI = 1, IC_DIAL_AF = 2, IC_DIAL_PBT = 3 };
int ic_dial_delta(int which);

int ic_touch_inject(uint32_t x, uint32_t y, uint32_t polls);

/* permission "log": a RAM ring buffer the harness and the emulator can read */
void ic_log(const char *msg);
void ic_log_u32(const char *label, uint32_t value);

/* permission "time.read": number of "ui.tick" periods since start-up */
uint32_t ic_tick_count(void);

/* permission "thread": a worker thread of the firmware's RTOS, at a priority
 * below every firmware thread, for long work (decoding). It runs only when
 * the radio's own threads are idle. Up to 4 threads in one build.
 * stack_bytes: 1024..65536. Returns 0 on failure. Floating point is allowed
 * in threads (the RTOS saves the VFP registers), never in "audio.rx".
 * A thread whose function returns is kept and used again by a later start.
 * No thread is started (0) once ic_module_stopping() is true. */
uint32_t ic_thread_start(void (*fn)(void *arg), void *arg, uint32_t stack_bytes);
/* Sleep in a thread (never in a hook). */
void ic_sleep_ms(uint32_t ms);

/* permission "heap": memory from RAM the firmware does not use (about
 * 100 KiB cacheable + 51 KiB uncached). Zero-filled, 8-byte aligned, never
 * freed. Requests of 32 KiB and more come from the cacheable part first,
 * smaller ones from the uncached part first. Returns 0 when nothing fits.
 * Shared by all modules of a build. */
void *ic_alloc(uint32_t bytes);
uint32_t ic_alloc_left(void);

/* permission "parts" (SD builds): the module's own parts, files
 * built with it ([[part]] in module.toml, <FILE>.ICP on the card), read while it runs into the
 * room [parts] room reserves after its library in heap_a. One part at a time: reading another
 * takes the one in out (its stop function first). Call ic_part_load from the module's own
 * thread (it reads the card and waits); 0 = read, < 0 = refused (the log says why).
 * ic_part_fn(n): the part's function n (IC_PART_<FILE>_<FUNCTION> from ic705_config.h), 0 when
 * no part is in or it has no such function. A part may call the module's functions, use its
 * variables, the SDK the module's permissions allow, and the module's library. */
int ic_part_load(const char *file);
void ic_part_unload(void);
void *ic_part_fn(uint32_t n);

/* permission "heap.firmware": memory borrowed from the firmware's own heap
 * (its malloc), for data only. Never more than
 * the profile's cap in all (IC-705: 128 KiB), and only while the firmware keeps
 * the profile's reserve free (IC-705: 200,000 bytes); 0 otherwise. The limits
 * are per model (core/models.toml); state the most a module borrows in its
 * [resources] fw_heap_bytes (needed on the IC-7300, whose heap is about 348 KB).
 * When it gets 0, the module must then
 * do without (or use ic_alloc). Zero-filled, never given back. Call from a
 * worker thread only (the firmware's heap lock is an RTOS mutex). */
void *ic_fw_alloc(uint32_t bytes);
uint32_t ic_fw_free(void);                /* the firmware heap's free bytes now (0 if unknown) */

/* permission "borrow.picture": the DV picture buffer,
 * cacheable, for data that can be thrown away and made again (never code).
 * The module must also handle the hook "picture.guard" and answer non-zero
 * while it uses the buffer, so that the radio's picture threads leave it
 * alone (a picture received or chosen meanwhile is dropped). Put a marker
 * word in it and check it before trusting the contents. *bytes = its size. */
void *ic_borrow_picture(uint32_t *bytes);

/* permission "ui.draw": one text band on the display layer the firmware does
 * not use (VDC5 GR3), drawn over the radio's screen. Screen rows top..top+h-1
 * (0..271), full width (480). Characters are 12 x 16 pixels (5x7 glyphs at
 * twice the size; lower case has its own glyphs). Needs the heap
 * permission's uncached memory: 64 bytes per row. Call from a thread or
 * "ui.tick", not from "audio.rx".
 * With the profile's [overlay] color, the layer is in colour (256 colours,
 * borrowed from the firmware heap, 130,560 bytes for the whole screen): ink 1
 * and ink 0 below are two of its colours, and sdk/include/ic705_ui.h draws
 * in any colour and the radio's own parts. */
#define IC_OVERLAY_CHAR_W 12
#define IC_OVERLAY_CHAR_H 16
int ic_overlay_open(uint32_t top, uint32_t height);      /* 1 = ok */
void ic_overlay_color(uint32_t argb);                     /* default yellow 0xFFFFE000 */
void ic_overlay_clear(void);
void ic_overlay_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
uint32_t ic_overlay_text(uint32_t x, uint32_t y, const char *s);   /* returns the x after the text */
void ic_overlay_show(int on);
/* colour 0 (default transparent: the radio's screen shows through; make it
 * opaque, e.g. 0xFF000000, for a full-screen panel) */
void ic_overlay_background(uint32_t argb);
/* show only buffer rows top..top+height-1, at the same place on the screen */
void ic_overlay_window(uint32_t top, uint32_t height);
/* text at scale 1 (6 x 8 per character) or 2 (12 x 16); ink 1 = colour 1,
 * ink 0 = colour 0 (dark text on a filled bar) */
uint32_t ic_overlay_print(uint32_t x, uint32_t y, const char *s, int scale, int ink);
void ic_overlay_paint(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int ink);

/* permission "ui.draw": the firmware's own screen layer (RGB565), to draw
 * something that looks like the radio's own buttons (copy a part of the
 * screen, fill, text in the 5 x 7 font scaled 1..4). The firmware redraws
 * its screen when it changes it: draw again while it should be seen. */
void ic_screen_copy(uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, uint32_t dx, uint32_t dy);
void ic_screen_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t rgb565);
uint32_t ic_screen_print(uint32_t x, uint32_t y, const char *s, uint32_t scale, uint16_t rgb565);
/* draw (and copy from) only this buffer, e.g. the one the hook "display.flip"
 * is about to show; 0 = every buffer seen again */
void ic_screen_use(uint32_t buffer);

/* Reading the frame the hook "display.flip" passes (RGB565, 480 x 272, 960
 * bytes a line): where the radio draws. "Nothing" is the screen's background,
 * which is not always black: the IC-7300's display type B (SET > Display >
 * Display type) fills it with one blue (on a radio 2026-12-21: the modules
 * that tested for 0 took the whole screen for drawn and never showed their
 * band). The background is the bottom-left pixel, which the radio's main
 * screen leaves empty on both radios. */
static inline uint16_t ic_screen_background(const uint16_t *frame)
{
    return frame[271u * 480u];
}
/* does the radio draw anything in row y (every 16th pixel from x 4)? */
static inline int ic_screen_row_drawn(const uint16_t *frame, uint32_t y, uint16_t background)
{
    for (uint32_t x = 4u; x < 480u; x += 16u)
        if (frame[y * 480u + x] != background)
            return 1;
    return 0;
}

/* permission "time.read": the radio's clock, local time (UTC plus the radio's
 * time-zone setting), set from GPS when there is a fix. The second changes
 * once a second; FT8/FT4 slot boundaries can use it because time zones here
 * are whole hours (minutes and seconds equal UTC's). */
struct ic_clock { uint8_t sec, min, hour, day, month; uint16_t year; };
void ic_clock(struct ic_clock *c);

/* permission "radio.read": the operating frequency in Hz (read only), and
 * whether the radio's mode list (tap the mode at the top left) is open */
uint32_t ic_frequency_hz(void);
/* the frequency a transmission started now would go out on (split, duplex, a satellite mode's other
 * band ... as the radio itself reckons it); 0 = this radio's profile does not give it: then only the
 * operating frequency is known, and a module must not take it for the transmit frequency where the
 * two can differ. Read only; it decides nothing (the radio's own judgement does) */
uint32_t ic_tx_frequency_hz(void);
int ic_ui_mode_list_open(void);
/* the CW pitch set on the radio (MULTI > CW PITCH), 300..900 Hz; 0 if unknown */
uint32_t ic_cw_pitch_hz(void);
/* the MY call sign in use (SET > My Station > My Call Sign, the one chosen of
 * MY1..6), without its note ("/0"): up to 8 characters, the trailing spaces
 * removed, ended with 0 (out needs 9 bytes); the length, 0 = empty. Read only;
 * anywhere */
int ic_my_call(char out[9]);
/* 1 if this radio has the permission's functions and hooks ("dv.read", "gps.read",
 * "net", ...), else 0. A module that lists a permission under [permissions] optional
 * asks this before it uses one: there, the hooks are not joined, and a function of it
 * returns -1 and does nothing. Anywhere; no permission needed */
int ic_has(const char *permission);
/* the radio's transmit state: 0 = receiving, else transmitting or switching
 * over (a CW send stays non-zero for the break-in delay after the last
 * element, about 0.3 s); -1 if unknown */
int ic_tx_state(void);

/* The radio's own CW keyer: sending is ic_tx_request with
 * IC_TX_CW (SDK 0.2). These only read its state. */
/* permission "radio.read": 1 while the keyer sends from its queue or a
 * memory (the transmitter stays on for the break-in delay after it: see
 * ic_tx_state); the KEY SPEED in WPM (0 = unknown); break-in 0 = OFF,
 * 1 = semi (BKIN), 2 = full (F-BKIN), -1 = unknown */
int ic_cw_busy(void);
uint32_t ic_cw_wpm(void);
int ic_cw_breakin(void);

/* permission "radio.preset": the preset memory in use (0-based, -1 = none)
 * and loading one (0..4), as MENU > PRESET > YES does: the radio keeps the
 * settings from before, so "release" on the preset screen brings them back.
 * A preset holds mode, filter and USB audio settings, never a frequency.
 * Call from a hook in task context (touch.event, key.filter, ui.tick), not
 * from a worker thread. 0 = loaded. */
int ic_preset_active(void);
int ic_preset_load(int n);
/* release the preset in use, as MENU > PRESET > release > YES: the settings
 * from before its load come back. 0 = none in use afterwards */
int ic_preset_unload(void);

/* permission "radio.tune": set the receiver as a CI-V command would:
 * the operating frequency in Hz (command 05), and the
 * mode with its filter (command 06; the CI-V numbers: 0 LSB, 1 USB, 2 AM,
 * 3 CW, 4 RTTY, 5 FM, 6 WFM, 7 CW-R, 8 RTTY-R, 0x17 DV; filter 1..3, or 0 to
 * leave it). The firmware's own checks apply: a frequency the receiver does
 * not cover is refused, and the transmit range is not touched. Not while
 * transmitting. Call from a hook in task context (touch.event, key.filter,
 * ui.tick), not from a worker thread. 0 = set, -1 = bad arguments,
 * -2 = transmitting, -3 = refused by the radio, or (a radio with two receivers) the SUB band is the one
 * operated: these set the MAIN band, the one ic_frequency_hz reads, and never pick the band. */
int ic_radio_tune(uint32_t hz);
int ic_radio_mode(int mode, int filter);

/* permission "settings": the module's [[settings]] (module.toml) can be read
 * and changed at run time and kept on the SD card in C:\IC-705\<NAME>.SET
 * ("key=value" lines; NAME is [module] short, or made from the id). The
 * values in module.toml (IC_CFG_*) are the defaults; ic_settings_load()
 * (worker thread, after the card is ready) takes the file's values over
 * them. The radio's EEPROM is never written. */
int32_t ic_setting_int(const char *key);          /* int, bool (0/1), enum (index of the choice) */
const char *ic_setting_str(const char *key);      /* str */
int ic_setting_set(const char *key, const char *text);   /* as in the file; 1 = taken (checked), 0 = refused */
int ic_setting_text(const char *key, char *out, uint32_t size);   /* the value as text; its length */
int ic_settings_load(void);                       /* worker: the file's values; how many were taken */
int ic_settings_save(void);                       /* worker: write all; 1 = written */

/* The common entry point (holding QUICK opens the list of modules with a
 * [launcher] in module.toml). A module that draws on the overlay should not
 * draw while the list is shown, and redraw when ic_launcher_epoch() changes. */
int ic_launcher_open(void);
uint32_t ic_launcher_epoch(void);

/* A module that draws a band over the lower rows (152..271), on a radio that can show its two bands
 * there (IC-9700, SDK 0.2.2). ic_ui_two_bands (permission "radio.read"): 1 while it does (dualwatch on, or
 * the satellite mode); draw no band then (the owner, 2026-12-25). Always 0 on a radio with one band. The
 * SDK only reads this, it never switches it.
 * ic_ui_band_notice (permission "ui.draw"): call it where the module STARTS, never where it stops, with its
 * short name: if the two bands are shown, "<name> BAND IS HIDDEN / DUALWATCH OFF SHOWS IT" stands in those
 * rows for 3 s, or until a key or a touch. ic_launcher_open() is 1 meanwhile, and ic_launcher_epoch() goes on
 * after it. Task context (ui.tick, touch.event, the launcher's entry); the name is copied. */
int ic_ui_two_bands(void);
void ic_ui_band_notice(const char *name);
/* SD builds: 1 once the module is being taken out of RAM
 * (another module was chosen in the launcher). Its threads then finish their
 * work and return; one still running 5 s later is ended at its next
 * ic_sleep_ms. [launcher] stop names a function called first (ui.tick). */
int ic_module_stopping(void);

/* permission "gps.read": the radio's own GPS position (its internal receiver; the IC-9700: one on its
 * [DATA] jack with GPS Select = External, which the user may not have: ask ic_my_position next. After it is
 * unplugged the radio takes its last position as good for 2 minutes, and so does this).
 * 1 = a fix (mode 2 = 2D or 3 = 3D) and f filled; 0 = no fix (f->mode 1, or
 * 0 if the receiver has said nothing yet; the position is then the last one
 * or zero and must not be used). Latitude and longitude in 1e-7 degrees,
 * + = north / east (the radio keeps 0.001 minute, about 1.9 m; its text has a
 * fourth decimal that is always 0). The date and time (UTC) are those of the last fix: compare them
 * with ic_clock() to see how old it is. Any context; it only reads RAM.
 *
 * Where the radio is, in a module: ask both calls each time, whatever ic_has("gps.read") says. It is 1 on a radio
 * whose receiver is an extra too, so it must not switch ic_my_position off, nor stand for "a fix will come".
 * ic_gps_fix first, then ic_my_position; never both answer 1 (the radio's GPS Select is one or the other). The
 * module's own setting comes last where it always has a value, before ic_my_position where the user typed it in.
 * A radio whose only place is its receiver: ic_has("gps.read") with ic_my_position() == -1 (the IC-705). */
struct ic_gps_fix {
    int32_t lat_e7, lon_e7;
    uint8_t mode;                         /* 0 nothing yet, 1 no fix, 2 2D, 3 3D */
    uint8_t day, month, year;             /* year - 2000 */
    uint8_t hour, min, sec;               /* UTC */
};
/* on a radio without "gps.read" (ic_has): -1, and *f is not written: test for == 1, not for non-zero */
int ic_gps_fix(struct ic_gps_fix *f);
/* permission "radio.read" (SDK 0.2.2): the position the user typed into the radio's own menu, on a radio
 * that has one (IC-9700: MY Position, with GPS Select = Manual). 1 = chosen there, and lat / lon filled as in
 * ic_gps_fix (0.001 minute); 0 = not chosen, or still as new (0, 0); -1 = this radio has none (IC-705,
 * IC-7300). Nothing was measured: it says where the user said the radio is, not where it is now. */
int ic_my_position(int32_t *lat_e7, int32_t *lon_e7);

/* Hook "gps.nmea" (permission "gps.read"): the GPS receiver's NMEA text as
 * the radio reads it, void handler(const char *bytes, uint32_t n). Only the
 * sentence types the radio knows (the IC-9700: every line its receiver sends);
 * every byte once, in order; a sentence comes
 * in several calls (n 1..200, never past its '\n'). Check the checksum yourself
 * (whether the radio has checked it by then is not known). Runs in a firmware thread (the GPS
 * reading): copy the bytes and return. Speed and course (RMC fields 7 and 8)
 * are only here: the radio keeps them as numbers nowhere. */

/* permission "sd": files on the SD card through the firmware's own file
 * system thread (requests are queued, so this is safe next to the radio's own
 * file work). Paths are absolute and must start with "C:\IC-705\\".
 * Call from a thread only (the calls wait for the card). Results: >= 0 done
 * (bytes, or a handle for open), negative = error. `write`: 0 = read,
 * 1 = create a new file and write (fails if the file exists), 2 = append to
 * an existing file (every write goes to its end; fails if it is missing). */
int ic_file_open(const char *path, int write);
int ic_file_read(int handle, void *buf, uint32_t len);
int ic_file_write(int handle, const void *buf, uint32_t len);
int ic_file_seek(int handle, uint32_t offset);
int ic_file_close(int handle);
int ic_file_delete(const char *path);     /* 0 = deleted (the file must not be open) */

/* permission "net": TCP through the radio's own WLAN.
 * Call only from a thread the module started (ic_thread_start); from a hook
 * or ui.tick every call returns IC_NET_E_CONTEXT and does nothing. Addresses
 * are numbers with the first byte highest (192.168.50.130 = 0xC0A83282).
 * ic_net_resolve and ic_tcp_open never try unless the radio is a WLAN station
 * with an address, a gateway and a DNS server (never in its access point
 * mode); the value says what is missing. Up to 2 connections per module; the
 * resident part closes those still open when the module is taken out. */
/* The words are the WLAN's; a wired LAN (ic705_radio.h ic_net_kind_name) answers OFF = not in use,
 * STATION_JOINING = no link or no address yet, STATION_UP = an address, never ACCESS_POINT. */
#define IC_NET_OFF              0   /* ic_net_state: WLAN off */
#define IC_NET_ACCESS_POINT     1   /* the radio is the access point */
#define IC_NET_STATION_JOINING  2   /* a station, not joined or no address yet */
#define IC_NET_STATION_UP       3   /* a station with an address */
#define IC_NET_E_CONTEXT    (-1)    /* not on a module's thread */
#define IC_NET_E_OFF        (-2)
#define IC_NET_E_AP_MODE    (-3)
#define IC_NET_E_NOT_READY  (-4)    /* a station without an access point or an address */
#define IC_NET_E_NO_GATEWAY (-5)
#define IC_NET_E_NO_DNS     (-6)
#define IC_NET_E_TIMEOUT    (-7)
#define IC_NET_E_HANDLES    (-8)    /* 2 connections open already */
#define IC_NET_E_CLOSED     (-9)    /* the other end closed, or the link went down */
#define IC_NET_E_STOPPING   (-10)   /* the module is being taken out */
#define IC_NET_E_ARG        (-11)   /* a bad handle or argument */
#define IC_NET_E_DRIVER     (-100)  /* -100 + the driver's own (negative) value */
struct ic_net_info { uint32_t ip, mask, gateway, dns1, dns2; };   /* 0 = none */
int ic_net_state(void);                            /* any context: reads RAM only */
int ic_net_info(struct ic_net_info *i);            /* 0 = read */
int ic_net_resolve(const char *name, uint32_t *ip);   /* 0 = *ip set; waits for the answer */
/* a handle (0 or 1), or negative; waits up to timeout_ms for the connection */
int ic_tcp_open(uint32_t ip, uint16_t port, uint32_t timeout_ms);
/* bytes sent (all of them unless the time ran out), or negative */
int ic_tcp_send(int h, const void *buf, uint32_t n, uint32_t timeout_ms);
/* never waits: bytes received, 0 = nothing yet, negative = closed or an error */
int ic_tcp_recv(int h, void *buf, uint32_t n);
int ic_tcp_close(int h);

/* Settings from module.toml are available as IC_CFG_<KEY> macros
 * (integers, booleans 0/1, enums as the index of the choice, strings as
 * C string literals of A-Z a-z 0-9 space / . + -). */

#endif
