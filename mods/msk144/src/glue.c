/* SPDX-License-Identifier: MIT */
/* ft8_lib's warnings (LOG, fprintf(stderr, ...)) go to the module's log, as
 * in the FT8 module (mods/ft8/src/glue.c): there is no stdio here. */
#include <stdint.h>
#include "ic705.h"

int fprintf(void *f, const char *fmt, ...) { (void)f; ic_log(fmt); return 0; }
int fputs(const char *s, void *f) { (void)f; ic_log(s); return 0; }
/* fprintf(stderr, ...) reads stderr through _impure_ptr: point it at zeros */
static uint32_t impure_dummy[16];
void *_impure_ptr = impure_dummy;
