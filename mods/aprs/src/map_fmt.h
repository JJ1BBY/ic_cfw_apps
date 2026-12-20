/* SPDX-License-Identifier: MIT */
/* The offline map file C:\IC-705\APRS\MAP.BIN. Our own
 * format, made by tools/aprsmap/build.py from OpenStreetMap data (ODbL).
 * Little-endian. tools/aprsmap/fmt.py reads the numbers below from this file.
 *
 * Header (MAP_HEAD bytes):
 *   0  magic "IC7MAP1\0"
 *   8  u16 version (MAP_VERSION), u16 levels
 *  12  i32 lat_min, lon_min, lat_max, lon_max     (1e-7 degrees: the area)
 *  28  u32 data date (yyyymmdd)
 *  32  char attribution[MAP_ATTR] (ASCII, 0-ended)
 *  96  levels x MAP_LEVEL bytes:
 *        u32 tile_e7    a tile's edge, in latitude and in longitude (1e-7 degrees)
 *        i32 lat0, lon0 the south-west corner of tile (0, 0)
 *        u16 nx, ny     tiles west to east, south to north
 *        u32 index      where this level's index starts: nx * ny entries of
 *                       MAP_ENTRY bytes, row by row from the south: u32 offset, u16 length
 *                       (length 0: an empty tile)
 *        u32 reserved
 * A tile (at most MAP_TILE_MAX bytes): u16 features, then each feature:
 *   u8 class (MAP_C_*)
 *   lines (class < MAP_C_LABEL0): varint points; u16 x, u16 y of the first; then for
 *     each next point zigzag varints dx, dy. x 0..4095 west to east, y 0..4095 north
 *     to south, across the tile (MAP_UNITS)
 *   labels (class >= MAP_C_LABEL0): u16 x, u16 y; u8 n, n ASCII bytes (the English or
 *     romanised name, may be empty); u8 m, m Shift_JIS bytes (the Japanese name, may be empty)
 * Within a tile, features are in drawing order: water first, labels last. */
#ifndef MAP_FMT_H
#define MAP_FMT_H

#define MAP_VERSION 1
#define MAP_HEAD 96
#define MAP_LEVEL 24
#define MAP_ENTRY 6
#define MAP_ATTR 64
#define MAP_UNITS 4096
#define MAP_TILE_MAX 8192
#define MAP_LEVELS_MAX 4
#define MAP_ZOOMS 7                 /* z 0..6: level z / 2 (at most the last), 256 or 512 px a tile */

/* feature classes, in drawing order */
#define MAP_C_WATER 0          /* lakes, ponds, wide rivers (outlines) */
#define MAP_C_RIVER 1
#define MAP_C_RAIL 2
#define MAP_C_MINOR 3          /* tertiary roads and links */
#define MAP_C_SECONDARY 4
#define MAP_C_PRIMARY 5
#define MAP_C_MAJOR 6          /* motorway, trunk */
#define MAP_C_LABEL0 16
#define MAP_C_CITY 16          /* city, town */
#define MAP_C_SUBURB 17        /* village, suburb, quarter */
#define MAP_C_STATION 18
#define MAP_C_LOCAL 19         /* neighbourhood, hamlet */

#endif
