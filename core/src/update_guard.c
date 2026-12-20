/* Core: no firmware update while the mod runs (MIT, see core/LICENSE).
 *
 * The factory updater writes the side that is not running. Started from the mod's side, that is the side
 * with the factory firmware, which would then be gone. So a mod is always put
 * in from the factory side, and here the update cannot be started from the
 * mod: the harness replaces the call of the updater's writer (profile
 * [update_guard]) with a stub that calls ic__ug_refuse() and then returns the
 * writer's own "file read" error, before anything is written. The radio then
 * shows that error and waits for the power key; the panel drawn here covers
 * it and says what to do (back to the factory side by holding POWER,
 * core/src/side_switch.c, then update there).
 *
 * This runs in the SD-card task: by then the firmware has stopped its UI and
 * key-scan tasks for the update (ui.tick no longer comes), but the display
 * task still draws, so the text is queued here and frames are asked for. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"

volatile uint32_t ic__ug_blocked;          /* 1 once an update was refused */
extern volatile uint32_t ic__overlay_locked;
int ic__overlay_ready(void);
void ic__sdk_grab(int on);
void ic__text_tick(void);
void ic__text_drop(void);

/* Shift_JIS, one line each: 改造の面では / ファームアップできません。 / POWERを押したまま電源を /
 * 入れ、画面が出て3秒後に / 離し、電源を入れ直すと / 純正の面で起動します。 / そこで更新してください。 */
static const struct { uint8_t len; char s[27]; } lines[] = {
    { 12, "\x89\xfc\x91\xa2\x82\xcc\x96\xca\x82\xc5\x82\xcd" },
    { 26, "\x83\x74\x83\x40\x81\x5b\x83\x80\x83\x41\x83\x62\x83\x76\x82\xc5\x82\xab\x82\xdc\x82\xb9\x82\xf1\x81\x42" },
    { 23, "\x50\x4f\x57\x45\x52\x82\xf0\x89\x9f\x82\xb5\x82\xbd\x82\xdc\x82\xdc\x93\x64\x8c\xb9\x82\xf0" },
    { 23, "\x93\xfc\x82\xea\x81\x41\x89\xe6\x96\xca\x82\xaa\x8f\x6f\x82\xc4\x33\x95\x62\x8c\xe3\x82\xc9" },
    { 22, "\x97\xa3\x82\xb5\x81\x41\x93\x64\x8c\xb9\x82\xf0\x93\xfc\x82\xea\x92\xbc\x82\xb7\x82\xc6" },
    { 22, "\x8f\x83\x90\xb3\x82\xcc\x96\xca\x82\xc5\x8b\x4e\x93\xae\x82\xb5\x82\xdc\x82\xb7\x81\x42" },
    { 24, "\x82\xbb\x82\xb1\x82\xc5\x8d\x58\x90\x56\x82\xb5\x82\xc4\x82\xad\x82\xbe\x82\xb3\x82\xa2\x81\x42" },
};
#define NLINES (sizeof lines / sizeof lines[0])

/* frames for the queued text, for at most about 2 s */
static void flush_text(void)
{
    for (int n = 0; n < 100 && ic_text_pending(); n++) {
        ic__text_tick();
        ic_sleep_ms(20);
    }
}

void ic__ug_refuse(void)
{
    ic__ug_blocked = 1;
    ic_log("core.update_refused");
    if (!ic__overlay_ready() && !ic_overlay_open(0, 272))
        return;                            /* no panel; the radio's own error is still shown */
    ic__sdk_grab(1);                       /* the radio's dialog under the panel gets no touch or key */
    ic__text_drop();                       /* what the modules had queued */
    ic__overlay_locked = 0;
    ic_ui_panel();
    ic_ui_title("\xe3\x83\x95\xe3\x82\xa1\xe3\x83\xbc\xe3\x83\xa0\xe3\x82\xa2\xe3\x83\x83\xe3\x83\x97", 0);  /* ファームアップ (UTF-8) */
    ic_gfx_fill(40, 40, 400, 210, IC_COL_BG);
    ic_gfx_frame(40, 40, 400, 210, 0, IC_COL_DIALOG_FRAME);
    ic_gfx_frame(41, 41, 398, 208, 0, IC_COL_DIALOG_FRAME);
    ic_gfx_tri(80, 56, 56, 102, 104, 102, IC_COL_TEXT);       /* the warning mark, as the loader's banner */
    ic_gfx_tri(80, 60, 59, 100, 101, 100, IC_COL_WARN);
    ic_gfx_fill(78, 71, 5, 19, IC_COL_BG);
    ic_gfx_fill(78, 93, 5, 5, IC_COL_BG);
    for (uint32_t i = 0, tries = 0; i < NLINES && tries < 100; tries++) {
        if (ic_text_sjis(120, (int)(56u + 26u * i), lines[i].s, lines[i].len, 17, IC_COL_TEXT, IC_TEXT_LEFT))
            i++;
        else
            flush_text();                  /* the queue is full: let the display task take some */
    }
    ic_overlay_window(0, 272);
    ic_overlay_show(1);
    ic__overlay_locked = 1;                /* the modules' drawing is held back from now on */
    flush_text();
}
