/* SPDX-License-Identifier: MIT */
/* See aprs_icon.h. */
#include "aprs_icon.h"
#include "aprs_icons.h"

int aprs_icon_find(char table, char code, int *alt, char *overlay)
{
    char t = '/';
    *overlay = 0;
    *alt = 0;
    if (table == '\\') {
        t = '\\';
    } else if ((table >= '0' && table <= '9') || (table >= 'A' && table <= 'Z')) {
        t = '\\';
        *overlay = table;
    } else if (table >= 'a' && table <= 'j') {
        t = '\\';
        *overlay = (char)('0' + (table - 'a'));
    } else if (table != '/') {
        return -1;
    }
    *alt = t == '\\';
    for (int i = 0; i < APRS_ICONS; i++)
        if (aprs_icon_keys[i][0] == t && aprs_icon_keys[i][1] == code)
            return i;
    return -1;
}

char aprs_icon_ssid(uint32_t ssid)
{
    static const char sym[16] = {0, 'a', 'U', 'f', 'b', 'Y', 'X', '\'', 's', '>', '<', 'O', 'j', 'R', 'k', 'v'};
    return ssid < 16u ? sym[ssid] : 0;
}
