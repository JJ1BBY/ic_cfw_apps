/* SPDX-License-Identifier: MIT */
/* APRS PLUS with the network (IC_CFG_BEACON and IC_CFG_IGATE) does not
 * fit the module area with its work buffers inside: there the big ones come from the heap
 * (ic_alloc, once, by the worker before anything uses them), and the station pictures' bits
 * are read from C:\IC-705\APRS\ICONS.BIN into the heap (without the file: circles). The
 * other builds (APRS RX, APRS IGATE, the PC tests) keep them as they were. */
#ifndef APRS_BIG_H
#define APRS_BIG_H
#if defined(IC_CFG_BEACON) && defined(IC_CFG_IGATE)
#define APRS_ICON_FILE 1                    /* the pictures' bits from APRS\ICONS.BIN (code area) */
/* APRS_BIG (the work buffers from ic_alloc) is no longer set: APRS PLUS has its variables
 * outside the module area ([resources] variables = "heap", SDK 0.2), so the buffers as plain
 * variables cost the area nothing and save the pointer code (about 300 B) */
#endif
#endif
