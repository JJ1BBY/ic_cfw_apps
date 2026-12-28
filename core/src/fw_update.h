/* Core: the in-CFW firmware updater, between its engine (fw_update.c: the card, the flash, the worker) and its
 * screens (fw_screen.c: the list, the check, the confirmation). MIT, see core/LICENSE. */
#ifndef FW_UPDATE_H
#define FW_UPDATE_H
#include <stdint.h>

/* how a job ended (ic__fu_result; the emulator tests read it by its number) */
enum { R_NONE, R_LOOKED, R_WRITTEN, R_FAILED, R_NODAT, R_BADDAT, R_MODULE, R_TX, R_SIDE, R_PART, R_FONTS, R_CANCEL, R_CARD,
       R_FORM };                             /* not a plain DAT for this radio's loader, or a layout this app does not write */
/* the worker's jobs: read the folder; check the chosen DAT; check it again, save a backup and write it; make the name
 * (and the folder) for the radio's settings file */
enum { J_NONE, J_LIST, J_CHECK, J_WRITE, J_NAME };
/* a file of the list */
enum { F_OK, F_OTHER, F_REGION, F_BAD };        /* usable; another radio's; another region's; not a DAT */

#define FU_FILES 60u
struct fu_file {
    char name[48];                               /* its long name, or the 8.3 one if that does not fit or is not ASCII */
    uint32_t size;
    uint32_t kind;                               /* F_* */
};
struct fu_info {                                 /* what the check found in the DAT's program */
    char ver[5];                                 /* "1.60", or "" */
    char cfw[20];                                /* "CFW 1.50A" if a mod of this project, else "" */
};

extern struct fu_file *ic__fu_files;
extern volatile uint32_t ic__fu_count;
extern struct fu_info ic__fu_info;
extern char ic__fu_dat_path[72];                 /* the DAT chosen, C:\IC-705\<name> (runtime.c finds the radio's folder) */
extern char ic__fu_save_path[48];                /* J_NAME: C:\IC-705\Setting\Set20261227_01.icf, not on the card yet */
extern volatile uint32_t ic__fu_result, ic__fu_to_b, ic__fu_mode;
extern volatile uint32_t ic__fu_loader_ok;       /* the check: the DAT's loader is one this radio is known to start with */
extern volatile uint32_t ic__fu_loader_new;      /* the user's choice, for J_WRITE: the DAT's loader is written too */
extern volatile uint32_t ic__fu_prog;            /* the job's progress, 0..1000 */
extern volatile uint32_t ic__fu_saving;          /* J_WRITE: the backup is being written */
extern volatile uint32_t ic__fu_cancel;          /* the user went back: the job ends with R_CANCEL (never once the write began) */
extern volatile uint32_t ic__fu_done;            /* the job's result, 0 while it runs; the screens take it */

extern volatile uint32_t ic__fu_save_step;       /* fw_screen.c: the firmware's SD task is at the settings for us */

int ic__fu_ready(void);                          /* ui.tick: take the buffers; 1 when they are there */
int ic__fu_start(uint32_t job, uint32_t file);   /* file: of ic__fu_files (not for J_LIST); 0: no thread */
int ic__fu_sending(void);
int ic__fu_refuses_mods(void);                   /* the DAT checked: a stock version that takes no mod by its own update */
void ic__fu_hold_ui(void);                       /* ui.tick, when ic__fu_mode is 1: comes back only when it refuses */

void ic__fu_still(void);                         /* fw_screen.c: the still "writing" screen, drawn when it returns */
#endif
