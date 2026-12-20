/* geoloc_ui.h — interface between main.c (the worker, the tables, the point)
 * and ui.c (the position screen, the entry screen, the keys).
 *
 * The worker thread (main.c) owns the data: the table, the last query's
 * result, the current point, and the last error. ui.c reads it through the
 * externs below and draws. Only the worker draws (geo_ui_draw); the key
 * handler (on_key in ui.c, called from the key-scan task) changes state and
 * asks for a redraw.
 */
#ifndef GEOLOC_UI_H
#define GEOLOC_UI_H

#include <stdint.h>
#include "geotab.h"

/* main.c, owned by the worker thread. */
extern struct geotab_result geo_res;
extern long long geo_lat_e7, geo_lon_e7;      /* the current point (degrees * 1e7) */
extern volatile uint32_t geo_err;             /* 0 = ok, else (-error) of geotab_open/query */
extern volatile uint32_t geo_point_src;       /* 0 = settings, 1 = the SD file (CFG),
                                              * 2 = the GPS fix (D-4),
                                              * 3 = the entry screen (manual,
                                              * this power-on) */
extern volatile uint32_t geo_manual;          /* entry confirmed this power-on */
extern volatile uint32_t geo_gps_nofix;      /* setting on, no GPS fix now */
void log_kv(const char *label, const char *val); /* "label value" log line */
/* D-5c: the run-time settings (GEOLOC.SET over module.toml), read by the
 * worker once the card is up; the build's values until then */
extern int32_t geo_set_gps, geo_set_near_n, geo_set_open_key, geo_set_style;
extern volatile uint32_t geo_launch_req;       /* the launcher chose geoloc (main.c on_launch) */

/* ui.c */
int  geo_ui_init(void);                        /* worker: open the overlay (0/1) */
void geo_ui_draw(void);                        /* worker: draw if dirty */
void geo_ui_update(void);                      /* worker: the query finished; redraw */

#endif
