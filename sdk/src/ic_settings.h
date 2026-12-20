/* SDK internal: the settings a module can change at run time (settings.c),
 * and the launcher's table (launcher.c). The harness generates the tables. MIT. */
#ifndef IC_SETTINGS_H
#define IC_SETTINGS_H
#include <stdint.h>

enum { IC__SET_INT, IC__SET_BOOL, IC__SET_ENUM, IC__SET_STR };
#define IC__SET_STR_MAX 32u              /* bytes kept per string setting, with its 0 */

struct ic__setting_def {
    const char *key;
    uint8_t type, nchoices;
    int32_t min, max, def;               /* int / bool / enum (index) */
    const char *defstr;                  /* str */
    const char *const *choices;          /* enum: the choice keys, in order */
};

struct ic__settings {
    const char *file;                    /* "C:\IC-705\<NAME>.SET" */
    uint32_t n;
    const struct ic__setting_def *defs;
    int32_t *ival;                       /* n values */
    char *sval;                          /* n * IC__SET_STR_MAX bytes */
    uint32_t ready;                      /* defaults put in */
};

int32_t ic__setting_int(struct ic__settings *s, const char *key);
const char *ic__setting_str(struct ic__settings *s, const char *key);
int ic__setting_set(struct ic__settings *s, const char *key, const char *text);
int ic__setting_text(struct ic__settings *s, const char *key, char *out, uint32_t size);
int ic__settings_load(struct ic__settings *s);
int ic__settings_save(struct ic__settings *s);

struct ic__launch {
    const char *name;
    uint32_t modes;                      /* bit n: allowed in internal mode n (0x203E1E10) */
    void (*entry)(void);
};

#endif
