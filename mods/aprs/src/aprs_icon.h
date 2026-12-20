/* SPDX-License-Identifier: MIT */
/* Which picture of aprs_icons.h a symbol has (APRS 1.0.1 ch. 20): table '/' primary,
 * '\' alternate; 0-9 and A-Z, and a-j (compressed: 0-9), mean the alternate table with
 * that overlay character. Pure C. */
#ifndef APRS_ICON_H
#define APRS_ICON_H
#include <stdint.h>

/* the picture's index, or -1 (no picture: a circle with the code); *alt 1 for the
 * alternate table; *overlay the overlay character or 0 */
int aprs_icon_find(char table, char code, int *alt, char *overlay);
/* the primary symbol a source SSID gives (1..15), 0 for none */
char aprs_icon_ssid(uint32_t ssid);

#endif
