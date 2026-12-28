/* Core: what stays in the resident part of an updater whose code is in the module area (MIT, see core/LICENSE;
 * profile [fw_update] in_module_area). The firmware's own loader unpacks fw_update.c
 * and fw_screen.c there with the rest of the program at every power-on; the first app read in from the card is written
 * over them (sdk/src/loader.c). FW UPDATE then says so here: the radio off and on brings them back (the IC-705, whose
 * switch-on is a restart). IC_FU_FROM_CARD (the IC-9700, which only sleeps): the loader reads them back from the card,
 * and only when that fails it is said here, with what does bring them back. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "fw_update.h"
#include "fw_text.h"

#ifdef IC_FU_IN_AREA
void ic__launcher_banner(const char *what, const char *name, const char *detail, const char *extra);
void ic__launcher_banner_off(void);
void ic__fu_hold_display(void);                  /* fw_update.c */
extern volatile uint32_t ic__overlay_locked;

/* the display task's hook is called for ever: it is not in the module area (fw_update.c has it in the other builds) */
#ifdef IC_LOADER_SETUP
extern volatile uint32_t ic__fu_display_held;    /* fw_update.c */
volatile uint32_t ic__fu_hold_only;              /* held for loader_write.c, which lets it go on again */
#endif
void ic__fu_display(void)
{
    if (ic__fu_mode == 2u)                       /* write mode: the updater is there, and stays */
        ic__fu_hold_display();
#ifdef IC_LOADER_SETUP
    if (!ic__fu_hold_only)
        return;
    ic__fu_display_held = 1;
    while (ic__fu_hold_only)
        ic_sleep_ms(5);
    ic__fu_display_held = 0;
#endif
}

/* the loader's thread: FW UPDATE (or LOADER SETUP, whose screens are the updater's) was chosen, and an app has been in
 * the module area. The IC-705's resident part has 24 bytes left with all apps: nothing here that it does not need. */
#ifdef IC_FU_FROM_CARD
void ic__fu_gone(const char *row, int file)      /* file: the file on the card is not there, or not the right one */
{
    static const char why[4][27] = {T_MODULE, T_FU_FILE, T_CABLE_1, T_CABLE_2};      /* a line is cut at 240 pixels */
    const char *what = file ? "FWUPDATE.BIN" : "";
    enum { TOP = 134, STEP = 24, LINES = 3 };
#define LINE(i) why[(i) ? (i) + 1 : !!file]
#else
#define row "FW UPDATE"
#define what ""
void ic__fu_gone(void)
{
    static const char why[2][27] = {T_MODULE, T_OFF_ON};
    enum { TOP = 112, STEP = 26, LINES = 2 };
#define LINE(i) why[i]
#endif
    ic__launcher_banner("CANNOT LOAD", row, what, 0);
    ic__overlay_locked = 0;                      /* the banner's own lines, which its small font has no letters for */
    for (int i = 0; i < LINES; i++)
        ic_text_sjis(110, TOP + STEP * i, LINE(i), 26, 17, IC_COL_WARN, IC_TEXT_LEFT);
    ic__overlay_locked = 1;
    ic_sleep_ms(4000);
    ic__launcher_banner_off();
}
#endif
