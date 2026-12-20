/* SPDX-License-Identifier: MIT */
/* The text of the DETAIL page and of a list row. Pure C,
 * tested on the PC (every line fits its columns). */
#ifndef APRS_DETAIL_H
#define APRS_DETAIL_H
#include <stdint.h>
#include "aprs_tab.h"

#define DETAIL_COLS 34u
#define DETAIL_MAX 24u

/* the lines of an entry's page; own: the station (1e-5 degrees) when own_ok. The count */
uint32_t detail_build(const struct tab_entry *e, int own_ok, const int32_t own[2], char lines[DETAIL_MAX][DETAIL_COLS + 1]);
/* the list row's text column: cols characters at most */
uint32_t detail_row_text(const struct tab_entry *e, char *out, uint32_t cols);
/* from the station to the entry: 1 and the km and bearing; 0 when not known (or past 9999 km) */
int detail_reach(const struct tab_entry *e, int own_ok, const int32_t own[2], uint32_t *km, uint32_t *bearing,
                 int32_t *dx, int32_t *dy);

#endif
