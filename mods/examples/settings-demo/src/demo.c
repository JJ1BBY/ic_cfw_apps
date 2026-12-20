/* Example: an entry in the launcher, and settings kept on the SD card (MIT). */
#include <stdint.h>
#include "ic705.h"

int32_t count_loaded = -1, count_now;      /* read by the emulator tests */
static volatile uint32_t launches;
static uint32_t started, done;

static void worker(void *arg)
{
    (void)arg;
    ic_sleep_ms(2000);                       /* the card */
    ic_log_u32("demo.loaded_lines", (uint32_t)ic_settings_load());
    count_loaded = count_now = ic_setting_int("count");
    ic_log_u32("demo.count", (uint32_t)count_now);
    ic_log(ic_setting_str("greeting"));
    for (;;) {
        if (launches != done) {               /* the launcher chose us: count it and keep it */
            done = launches;
            char t[12];
            ic_setting_text("count", t, sizeof t);
            uint32_t v = 0;
            for (char *p = t; *p; p++) v = v * 10u + (uint32_t)(*p - '0');
            char n[12], *q = n + sizeof n - 1;
            *q = 0;
            v++;
            do { *--q = (char)('0' + v % 10u); v /= 10u; } while (v);
            ic_setting_set("count", q);
            count_now = ic_setting_int("count");
            ic_log_u32("demo.saved", (uint32_t)ic_settings_save());
            ic_log_u32("demo.count", (uint32_t)count_now);
        }
        ic_sleep_ms(50);
    }
}

void on_launch(void)                         /* the launcher, task context */
{
    launches++;
    ic_log("demo.launched");
}

void on_tick(void)
{
    if (!started) {
        started = 1;
        ic_thread_start(worker, 0, 2048);
    }
}
