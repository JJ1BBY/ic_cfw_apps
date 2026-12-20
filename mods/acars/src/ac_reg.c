/* SPDX-License-Identifier: MIT */
/* See ac_reg.h. */
#include "ac_reg.h"

int ac_reg_head(const uint8_t *h, uint32_t *entries, uint32_t *flags)
{
    if (h[0] != 'A' || h[1] != 'R' || h[2] != 'G' || h[3] != '1')
        return 0;
    *entries = (uint32_t)h[4] | (uint32_t)h[5] << 8;
    *flags = (uint32_t)h[6] | (uint32_t)h[7] << 8;
    return 1;
}

int ac_reg_flag(const uint8_t *entries, uint32_t n, const char *addr)
{
    char r[8];
    uint32_t len = 0;
    for (uint32_t i = 0; i < 7 && addr[i]; i++) {
        char c = addr[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            r[len++] = c;
        else if (c != '.' && c != '-' && c != ' ')
            return -1;
    }
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *e = entries + k * AC_REG_ENTRY;
        uint32_t m = 0;
        while (m < 5 && e[m])
            m++;
        if (!m || m > len)
            continue;
        uint32_t i = 0;
        while (i < m && (uint8_t)r[i] == e[i])
            i++;
        if (i < m)
            continue;
        if (e[5]) {
            if (len - m != e[5])
                continue;
            for (i = m; i < len && r[i] >= '0' && r[i] <= '9'; i++)
                ;
            if (i < len)
                continue;
        }
        return e[6] == 0xFF ? -1 : e[6];
    }
    return -1;
}
