/* SPDX-License-Identifier: MIT */
/* When the next beacon by itself is due (mods/aprs/src/aprs_auto.h). */
#include "../../aprs/src/aprs_auto.h"

void aprs_auto_set(struct aprs_auto *a, uint32_t on, uint32_t interval, uint32_t now)
{
    /* `now` wraps (9.6 kHz samples: 124 h): a beacon older than half of that is forgotten */
    if (a->have_last && now - a->last >= 0x80000000u)
        a->have_last = 0;
    a->interval = interval;
    if (on && !a->on)                        /* turned on: due now, unless one went out within the interval */
        a->due = !a->have_last || now - a->last >= interval;
    if (!on)
        a->due = 0;
    a->on = on;
}

uint32_t aprs_auto_due(struct aprs_auto *a, uint32_t now)
{
    if (!a->on)
        return 0;
    if (!a->due && (!a->have_last || now - a->last >= a->interval))
        a->due = 1;
    return a->due;
}

void aprs_auto_keyed(struct aprs_auto *a, uint32_t t)
{
    a->have_last = 1;
    a->last = t;
    a->due = 0;
}

uint32_t aprs_auto_left(const struct aprs_auto *a, uint32_t now)
{
    if (!a->on || a->due || !a->have_last || now - a->last >= a->interval)
        return 0;
    return a->interval - (now - a->last);
}
