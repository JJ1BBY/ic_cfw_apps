/* Core: the side switch in the radio's loader (loader_write.c), as the firmware updater (fw_update.c) and its screens
 * (fw_screen.c) use it. MIT, see core/LICENSE. */
#ifndef LOADER_WRITE_H
#define LOADER_WRITE_H
#include <stdint.h>

/* what a loader's 64 KB are: the stock one this was built for; that with some of our bytes; with all of them; anything
 * else; the stock one with another version of our code, whole (its own sum is right), which works as well */
enum { LW_STOCK, LW_PART, LW_DONE, LW_OTHER, LW_OLDER };
uint32_t ic__lw_look(const void *block);

/* the end of one try (ic__lw_result, the file LOADER.TXT) */
enum { LW_NONE, LW_LOOKED, LW_WRITTEN, LW_ALREADY, LW_R_OTHER, LW_MODULE, LW_TX, LW_FAILED };
extern volatile uint32_t ic__lw_result;

#ifdef IC_FW_UPDATE
/* fw_screen.c */
extern volatile uint32_t ic__fu_screen;
extern volatile uint32_t ic__fu_save_step;       /* the settings are being saved, whatever the screen is */
int ic__fu_colour(void);                         /* there is memory for the screens */
void ic__fu_still_loader(void);                  /* "writing the loader", drawn when it returns */
void ic__fu_show_loader(int result);             /* LW_*: written (and how to switch), or why not */
/* fw_update.c */
int ic__fu_sending(void);
int ic__fu_display_hold(int on);                 /* the display task stays at the top of its loop, or goes on; 0: it did not come */
#endif
#endif
