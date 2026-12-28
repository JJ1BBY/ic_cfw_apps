/* SDK runtime, linked once into every mod build (MIT, see sdk/LICENSE). */
#include <stdint.h>
#include <stddef.h>
#include "ic705.h"
#include "ic705_radio.h"

#define LOG_SIZE 2048u

/* Found by the harness and the emulator through the symbol table. */
struct ic_log_buf {
    uint32_t magic;          /* "ICLG" */
    uint32_t head;           /* total bytes ever written */
    char data[LOG_SIZE];
};
#ifdef IC_LOG_FAR
/* format 4's resident part: the ring with the other zeroed variables
 * outside the loaded image (2 KB more for modules); its mark is written when they are cleared */
struct ic_log_buf ic__log;
#else
struct ic_log_buf ic__log = { 0x474C4349u, 0, {0} };
#endif
volatile uint32_t ic__ticks;

static void put(char c)
{
    ic__log.data[ic__log.head % LOG_SIZE] = c;
    ic__log.head++;
}

void ic_log(const char *msg)
{
    while (*msg)
        put(*msg++);
    put('\n');
}

void ic_log_u32(const char *label, uint32_t value)
{
    static const char hex[] = "0123456789abcdef";
    while (*label)
        put(*label++);
    put('=');
    for (int i = 28; i >= 0; i -= 4)
        put(hex[(value >> i) & 15]);
    put('\n');
}

uint32_t ic_tick_count(void)
{
    return ic__ticks;
}

/* the compiler may emit calls to these even without a C library */
void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}

/* ---- modules taken out of RAM (SD loader) ----
 * ic__module_active: a module is in RAM (threads started now are its own).
 * ic__module_stopping: 1 = asked to stop (ic_module_stopping()); 2 = its
 * threads still running are ended at their next ic_sleep_ms, unless a file
 * is open for writing (it may be half written); 3 = ended even then (the
 * file is closed afterwards: what was written stays, nothing more). */
static int files_writing(void);
void ic__net_end(void);
void ic__tx_module_end(void);
void ic__tx_module_begin(void);
volatile uint32_t ic__module_active, ic__module_stopping;

int ic_module_stopping(void)
{
    return ic__module_stopping != 0;
}

#ifdef IC_RTOS_THREAD_CREATE
/* CMSIS-RTOS v1 style thread definition, as the firmware's own (0x203005EC). */
struct ic_thread_def {
    void (*fn)(void *);
    uint32_t priority;
    uint32_t instances;
    uint32_t stack_bytes;
};
static struct ic_thread_def ic__threads[4];

/* A thread's slot. The RTOS thread never ends: when its function returns
 * (or a stopping module's thread is ended), it waits ("parked") until
 * ic_thread_start gives it another function. The firmware's RTOS has no
 * known way to delete a thread; this needs none. */
struct ic__tslot {
    void (*volatile fn)(void *);
    void *arg;
    uint32_t stack, sp0, id;
    volatile uint32_t state;              /* 0 unused, 1 running, 2 parked */
    volatile uint32_t module;             /* started by the module in RAM */
};
static struct ic__tslot ic__tslots[4];
static uint32_t ic__nthreads;

static void rtos_delay(uint32_t ms)
{
    typedef uint32_t (*delay_t)(uint32_t);
    ((delay_t)IC_RTOS_DELAY)(ms);
}

__attribute__((noreturn, noinline))
static void ic__thread_body(struct ic__tslot *t)
{
    for (;;) {
        void (*fn)(void *) = t->fn;
        if (fn) {
            t->state = 1;
            fn(t->arg);
        }
        t->fn = 0;
        t->module = 0;
        t->state = 2;
        while (!t->fn)
            rtos_delay(20);
    }
}

/* The SDK and the modules are Thumb-2 code (tools/ic705mod/harness.py); how
 * the firmware's RTOS enters a new thread (with or without switching to
 * Thumb for an odd address) is not known, so it is given an ARM entry. */
__attribute__((target("arm"), noinline))
static void ic__thread_entry(void *p)
{
    struct ic__tslot *t = p;
    uint32_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    t->sp0 = sp & ~7u;
    ic__thread_body(t);
}

#ifdef IC_RTOS_TASK_CREATE
/* The IC-7300 (profile [rtos_extend]): the program's RTOS has no room for
 * another thread as it comes; the build widens its thread table, and the SDK makes its threads with
 * the kernel's own task create, given a stack of their own from a part of RAM kept for them (never
 * given back: a parked thread keeps its stack). Called through SVC as the program's own wrappers
 * call it (the function in ip, arguments in r0-r3). The priority is the lowest a thread can have
 * (osPriorityIdle, 1 inside the kernel), below every thread of the program. */
static uint32_t stack_next = IC_RTOS_STACKS_START;

static uint32_t rtos_task_create(void (*fn)(void *), uint32_t stack_bytes, void *arg)
{
    if (stack_bytes > 0xFFF8u || stack_next + stack_bytes > IC_RTOS_STACKS_END)
        return 0;
    uint32_t stk = stack_next;
    register uint32_t r0 __asm__("r0") = (uint32_t)fn;
    register uint32_t r1 __asm__("r1") = 1u | stack_bytes << 8;
    register uint32_t r2 __asm__("r2") = stk;
    register uint32_t r3 __asm__("r3") = (uint32_t)arg;
    register uint32_t ip __asm__("ip") = IC_RTOS_TASK_CREATE;
    __asm__ volatile("svc 0" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), "+r"(ip) :: "memory", "lr", "cc");
    if (r0)
        stack_next += stack_bytes;
    return r0;
}
#endif

uint32_t ic_thread_start(void (*fn)(void *arg), void *arg, uint32_t stack_bytes)
{
#ifndef IC_RTOS_TASK_CREATE
    typedef uint32_t (*create_t)(const struct ic_thread_def *, void *);
#endif
    if (stack_bytes < 1024 || stack_bytes > 65536)
        return 0;
    if (ic__module_stopping)                  /* the module is being taken out: its area will be written over */
        return 0;
    stack_bytes = (stack_bytes + 7u) & ~7u;
    /* a parked thread with a large enough stack first */
    for (uint32_t k = 0; k < ic__nthreads; k++) {
        struct ic__tslot *t = &ic__tslots[k];
        if (t->state == 2 && !t->fn && t->stack >= stack_bytes) {
            t->arg = arg;
            t->module = ic__module_active;
            t->state = 1;
            __asm__ volatile("dmb" ::: "memory");
            t->fn = fn;
            return t->id;
        }
    }
    if (ic__nthreads >= 4)
        return 0;
    uint32_t k = ic__nthreads++;
    struct ic_thread_def *d = &ic__threads[k];
    struct ic__tslot *t = &ic__tslots[k];
    t->fn = fn;
    t->arg = arg;
    t->stack = stack_bytes;
    t->module = ic__module_active;
    t->state = 1;
    d->fn = ic__thread_entry;
    d->priority = IC_RTOS_WORKER_PRIORITY;
    d->instances = 1;
    d->stack_bytes = stack_bytes;
#ifdef IC_RTOS_TASK_CREATE
    (void)d;
    t->id = rtos_task_create(ic__thread_entry, stack_bytes, t);
#else
    t->id = ((create_t)IC_RTOS_THREAD_CREATE)(d, t);
#endif
    if (!t->id) {
        t->fn = 0;
        t->state = 0;
        ic__nthreads--;
    }
    return t->id;
}

/* the module's threads still running (not parked) */
uint32_t ic__module_threads(void)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < ic__nthreads; k++)
        if (ic__tslots[k].module && ic__tslots[k].state == 1)
            n++;
    return n;
}

/* 1 when called on a thread started by ic_thread_start (in a built-in build
 * t->module stays 0, so it is not looked at), found by the stack pointer as
 * in ic_sleep_ms: the network API (net.c) runs only there */
int ic__in_module_thread(void)
{
    uint32_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    for (uint32_t k = 0; k < ic__nthreads; k++) {
        struct ic__tslot *t = &ic__tslots[k];
        if (t->state == 1 && t->sp0 && sp <= t->sp0 && sp > t->sp0 - t->stack)
            return 1;
    }
    return 0;
}

void ic_sleep_ms(uint32_t ms)
{
    if (ic__module_stopping >= 3 || (ic__module_stopping == 2 && !files_writing())) {
        /* a stopping module's thread that did not return in time: end it here,
         * with its stack back at the start, never returning to the module */
        uint32_t sp;
        __asm__ volatile("mov %0, sp" : "=r"(sp));
        for (uint32_t k = 0; k < ic__nthreads; k++) {
            struct ic__tslot *t = &ic__tslots[k];
            if (t->module && t->state == 1 && t->sp0 && sp <= t->sp0 && sp > t->sp0 - t->stack) {
                t->fn = 0;
                ic_log("sdk.thread_ended");
                __asm__ volatile("mov r0, %0\n\tmov sp, %1\n\tbx %2"
                                 :: "r"(t), "r"(t->sp0), "r"(ic__thread_body) : "r0", "memory");
                __builtin_unreachable();
            }
        }
    }
    rtos_delay(ms);
}
#endif

/* SD builds: the resident part's zeroed variables live at the head of heap_a, outside the
 * loaded image (tools/ic705mod/split.py). The first entry into the
 * resident part clears them (the harness's site wrappers call this while ic__bss_ready is 0;
 * the flag is in .data, so it is 0 in the image the loader unpacks). */
extern uint32_t __bss_far_start[] __attribute__((weak)), __bss_far_end[] __attribute__((weak));
extern char ic__heap_a_floor[] __attribute__((weak));
volatile uint32_t ic__bss_ready __attribute__((section(".data.ic__bss_ready"))) = 0;

void ic__bss_zero(void)
{
    uint32_t cpsr;
    __asm__ volatile ("mrs %0, cpsr\n\tcpsid if" : "=r"(cpsr) :: "memory");
    if (!ic__bss_ready) {
        for (volatile uint32_t *p = __bss_far_start; p < __bss_far_end; p++)
            *p = 0;
#ifdef IC_LOG_FAR
        ic__log.magic = 0x474C4349u;
#endif
        ic__bss_ready = 1;
    }
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

#ifdef IC_HEAP_A_START
static uint32_t ic__heap_next[2];

static uint32_t heap_lib;                      /* a library at heap_a's head (loader.c) */

static uint32_t heap_a_start(void)
{
    return (ic__heap_a_floor ? (uint32_t)ic__heap_a_floor : IC_HEAP_A_START) + heap_lib;
}

/* the loader: where a library goes, the room for it, and its bytes (0 = none) */
#ifdef IC_CODE_HEAP
/* heap_a cannot hold code here (the IC-9700's SDRAM): libraries and module parts go into a block of the
 * firmware's own heap, which can (profile [code_heap]). Taken once, when the
 * first module that needs it comes in, and kept: the firmware takes the heap's lock away as the radio
 * is switched off, so nothing is given back and nothing is taken unless the radio is on. */
static uint32_t code_at;
/* the loader, as a library or a module with parts is put in (not when a file is only checked): 0 = none */
uint32_t ic__heap_lib_take(void)
{
    typedef void (*lock_t)(void);
    typedef void *(*malloc_t)(uint32_t);
    uint32_t free = 0, n = 0, p;
    if (code_at)
        return code_at;
    /* near the end of a switch-off the state still says "on" while the lock is gone already (0.2 s); the UI
     * loop has stopped more than a second before: only while ui.tick goes on */
    p = ic__ticks;
    ic_sleep_ms(60);
    if (ic__ticks == p)
        return 0;
    if (*(const volatile uint8_t *)IC_CODE_WHEN_AT != IC_CODE_WHEN || *(const volatile uint8_t *)IC_CODE_READY != 1u)
        return 0;
    ((lock_t)IC_CODE_LOCK)();
    for (const uint32_t *b = *(uint32_t *const *)IC_CODE_FREE_LIST; b && n < 100000u; b = (const uint32_t *)b[1], n++)
        free += b[0];
    ((lock_t)IC_CODE_UNLOCK)();
    if (free < IC_CODE_HEAP + 64u + IC_CODE_RESERVE) {
        ic_log_u32("sdk.code_heap_refused_free", free);
        return 0;
    }
    p = (uint32_t)((malloc_t)IC_CODE_MALLOC)(IC_CODE_HEAP + 64u);     /* it takes the lock itself */
    if (p) {
        code_at = (p + 63u) & ~63u;
        ic_log_u32("sdk.code_heap", code_at);
    }
    return code_at;
}

uint32_t ic__heap_lib_base(void)
{
    return code_at;
}

uint32_t ic__heap_lib_room(void)
{
    return IC_CODE_HEAP;
}

void ic__heap_lib_set(uint32_t n)
{
    (void)n;                                        /* heap_a keeps its whole length */
}
#else
uint32_t ic__heap_lib_base(void)
{
    return ic__heap_a_floor ? (uint32_t)ic__heap_a_floor : IC_HEAP_A_START;
}

uint32_t ic__heap_lib_room(void)
{
    if (ic__heap_next[0] && ic__heap_next[0] > ic__heap_lib_base())
        return 0;                                   /* the resident part already took from heap_a: no room */
    return IC_HEAP_A_END - ic__heap_lib_base() - 0x4000u;
}

void ic__heap_lib_set(uint32_t n)
{
    heap_lib = (n + 7u) & ~7u;
}
#endif

/* a module's zeroed variables at the top of heap_a ([resources] variables = "heap", the SD
 * loader): heap_a ends below them while the module is in */
static uint32_t heap_far;

static uint32_t heap_a_end(void)
{
    return IC_HEAP_A_END - heap_far;
}

static uint32_t heap_mark[2];                  /* the heaps as a module found them (ic__module_begin) */

/* the loader: n bytes at the top of heap_a are free of what the resident part took (1 = yes).
 * now = 0: the check before a swap, while a module is in RAM and still holds what it took
 * from heap_a; that is given back before the new one comes in (ic__module_end puts heap_a
 * back to the mark set as that module came in; 0 there: the resident part had taken none).
 * now = 1: as the module is put in, or with no module in RAM: what is taken now counts. */
int ic__heap_far_ok(uint32_t n, int now)
{
    uint32_t used = now ? ic__heap_next[0] : heap_mark[0];
    if (!used)
        used = heap_a_start();
    return n <= IC_HEAP_A_END - used;
}

/* the loader, as the module comes in: clear them, and keep ic_alloc below them; 0 = none */
void ic__heap_far_set(uint32_t n)
{
    for (volatile uint32_t *p = (volatile uint32_t *)(IC_HEAP_A_END - n); p < (volatile uint32_t *)IC_HEAP_A_END; p++)
        *p = 0;
    heap_far = n;
}

static void *take(int r, uint32_t n)
{
    const uint32_t start[2] = { heap_a_start(), IC_HEAP_B_START };
    const uint32_t end[2] = { heap_a_end(), IC_HEAP_B_END };
    uint32_t p = ic__heap_next[r] ? ic__heap_next[r] : start[r];
    if (p + n > end[r] || p + n < p)
        return 0;
    ic__heap_next[r] = p + n;
    for (uint32_t *q = (uint32_t *)p; q < (uint32_t *)(p + n); q++)
        *q = 0;
    return (void *)p;
}

void *ic_alloc(uint32_t bytes)
{
    uint32_t n = (bytes + 7u) & ~7u;
    int first = n >= 32768u ? 0 : 1;
    void *p = take(first, n);
    return p ? p : take(1 - first, n);
}

/* uncached memory (heap_b) only, for buffers the display controller reads */
void *ic__alloc_uncached(uint32_t bytes)
{
    return take(1, (bytes + 7u) & ~7u);
}

uint32_t ic_alloc_left(void)
{
    uint32_t a = heap_a_end() - (ic__heap_next[0] ? ic__heap_next[0] : heap_a_start());
    uint32_t b = IC_HEAP_B_END - (ic__heap_next[1] ? ic__heap_next[1] : IC_HEAP_B_START);
    return a + b;
}

#if defined(IC_FW_FROM_HEAP_A) && !defined(IC_FW_MALLOC)
/* the IC-7300: "heap.firmware" from the SDK's own heaps, never from the
 * firmware's; zeroed, given back with the rest of the module's memory when it is taken out */
void *ic_fw_alloc(uint32_t bytes)
{
    return bytes ? ic_alloc(bytes) : 0;
}

uint32_t ic_fw_free(void)
{
    return ic_alloc_left();
}
#endif
#endif

#ifdef IC_FW_MALLOC
static uint32_t ic__fw_taken;

uint32_t ic_fw_free(void)
{
    typedef void (*lock_t)(void);
    if (*(const volatile uint8_t *)IC_FW_READY != 1)
        return 0;
    uint32_t free = 0, n = 0;
    ((lock_t)IC_FW_LOCK)();
    for (const uint32_t *p = *(uint32_t *const *)IC_FW_FREE_LIST; p && n < 100000u; p = (const uint32_t *)p[1], n++)
        free += p[0];
    ((lock_t)IC_FW_UNLOCK)();
    return free;
}

/* The firmware's blocks taken so far. No free function of the firmware's is
 * known, so a block is never given back; when a module is taken out of RAM
 * (SD loader), its blocks are lent again to the next module (whole blocks,
 * the smallest that fits). */
#define FW_POOL 8
static struct { uint8_t *p; uint32_t size, used; } fw_pool[FW_POOL];

void *ic_fw_alloc(uint32_t bytes)
{
    typedef void *(*malloc_t)(uint32_t);
    int best = -1;
    for (int i = 0; i < FW_POOL; i++)
        if (fw_pool[i].p && !fw_pool[i].used && fw_pool[i].size >= bytes
            && (best < 0 || fw_pool[i].size < fw_pool[best].size))
            best = i;
    if (bytes && best >= 0) {
        fw_pool[best].used = 1;
        for (uint32_t i = 0; i < bytes; i++)
            fw_pool[best].p[i] = 0;
        return fw_pool[best].p;
    }
    if (!bytes || bytes > IC_FW_CAP - ic__fw_taken)
        return 0;
    uint32_t free = ic_fw_free();
    if (free < bytes + IC_FW_RESERVE)
        return 0;
    uint8_t *p = ((malloc_t)IC_FW_MALLOC)(bytes);
    if (!p)
        return 0;
    ic__fw_taken += bytes;
    for (uint32_t i = 0; i < bytes; i++)
        p[i] = 0;
    for (int i = 0; i < FW_POOL; i++)
        if (!fw_pool[i].p) {
            fw_pool[i].p = p;
            fw_pool[i].size = bytes;
            fw_pool[i].used = 1;
            break;
        }
    return p;
}

/* A block the SDK keeps for itself for good (the colour layer, overlay.c):
 * outside the modules' cap and never lent to a module. The same reserve is
 * left to the firmware. 0 if the firmware heap is not ready or too small. */
static uint32_t ic__fw_kept;
void *ic__fw_alloc_keep(uint32_t bytes)
{
    typedef void *(*malloc_t)(uint32_t);
    if (!bytes || *(const volatile uint8_t *)IC_FW_READY != 1)
        return 0;
    uint32_t free = ic_fw_free();
    if (free < bytes + IC_FW_RESERVE) {
        /* not the normal case: say what was there and what was needed */
        ic_log_u32("sdk.fw_keep_refused_free", free);
        ic_log_u32("sdk.fw_keep_refused_needed", bytes + IC_FW_RESERVE);
        return 0;
    }
    void *p = ((malloc_t)IC_FW_MALLOC)(bytes);
    if (p)
        ic__fw_kept += bytes;
    return p;
}
#endif

#ifdef IC_BORROW_PICTURE
void *ic_borrow_picture(uint32_t *bytes)
{
    if (bytes)
        *bytes = IC_BORROW_PICTURE_SIZE;
    return (void *)IC_BORROW_PICTURE;
}
#endif

#ifdef IC_GPS_POS
/* digits at p (n of them) as a number; -1 if any is not a digit */
static int32_t gps_digits(const volatile char *p, int n)
{
    int32_t v = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9')
            return -1;
        v = v * 10 + (p[i] - '0');
    }
    return v;
}

/* "ddmm" + 4 decimals of minutes (deg_digits 2) or "dddmm" + 4 (3) -> 1e-7 degrees */
static int32_t gps_e7(const volatile char *p, int deg_digits, char neg_ch)
{
    int32_t d = gps_digits(p, deg_digits), m = gps_digits(p + deg_digits, 6);
    if (d < 0 || m < 0)
        return 0x7FFFFFFF;
    /* minutes x 1e4 -> degrees x 1e7: m * 1e7 / (60 * 1e4) = m * 50 / 3 */
    int32_t v = d * 10000000 + (int32_t)(((uint32_t)m * 50u + 1u) / 3u);
    return p[deg_digits + 6] == neg_ch ? -v : v;
}

int ic_gps_fix(struct ic_gps_fix *f)
{
    const volatile char *pos = (const volatile char *)IC_GPS_POS;
    const volatile char *when = (const volatile char *)IC_GPS_WHEN;
    char a[19], b[19];
    for (int tries = 0; tries < 4; tries++) {        /* the same text twice: not half rewritten */
        for (int i = 0; i < 19; i++) a[i] = pos[i];
        for (int i = 0; i < 19; i++) b[i] = pos[i];
        int same = 1;
        for (int i = 0; i < 19; i++) same &= a[i] == b[i];
        if (same)
            break;
    }
    char m = *(const volatile char *)IC_GPS_MODE;
    f->mode = (uint8_t)(m >= '1' && m <= '3' ? m - '0' : 0);
    f->lat_e7 = gps_e7(a, 2, 'S');
    f->lon_e7 = gps_e7(a + 9, 3, 'W');
    int32_t dmy = gps_digits(when, 6), hms = gps_digits(when + 6, 6);
    f->day = (uint8_t)(dmy < 0 ? 0 : dmy / 10000);
    f->month = (uint8_t)(dmy < 0 ? 0 : dmy / 100 % 100);
    f->year = (uint8_t)(dmy < 0 ? 0 : dmy % 100);
    f->hour = (uint8_t)(hms < 0 ? 0 : hms / 10000);
    f->min = (uint8_t)(hms < 0 ? 0 : hms / 100 % 100);
    f->sec = (uint8_t)(hms < 0 ? 0 : hms % 100);
    if (f->lat_e7 == 0x7FFFFFFF || f->lon_e7 == 0x7FFFFFFF || (a[8] != 'N' && a[8] != 'S')
        || (a[18] != 'E' && a[18] != 'W'))
        return 0;
#ifdef IC_GPS_VALID_AT
    /* a receiver on a cable: the texts stay as they were when it is gone, or when the user chooses another
     * source. The radio's own mark, and its GPS Select */
    if (!(*(const volatile uint8_t *)IC_GPS_VALID_AT & IC_GPS_VALID)
        || *(const volatile uint8_t *)IC_GPS_SELECT_AT != IC_GPS_SELECT) {
        if (f->mode > 1)
            f->mode = 1;
        return 0;
    }
#endif
    return f->mode >= 2;
}
#endif

int ic_my_position(int32_t *lat_e7, int32_t *lon_e7)
{
#ifdef IC_MY_POS
    /* degrees, minutes x 1000 (the high byte first), 'N' / 'S'; the same for the longitude, 'E' / 'W' */
    const volatile uint8_t *p = (const volatile uint8_t *)IC_MY_POS;
    uint8_t a[8];
    int same = 0;
    for (int tries = 0; tries < 4 && !same; tries++) {        /* the same twice: not half rewritten */
        for (int i = 0; i < 8; i++)
            a[i] = p[i];
        same = 1;
        for (int i = 0; i < 8; i++)
            same &= a[i] == p[i];
    }
    uint32_t la = (uint32_t)a[1] << 8 | a[2], lo = (uint32_t)a[5] << 8 | a[6];
    if (*(const volatile uint8_t *)IC_MY_POS_SELECT != IC_MY_POS_MANUAL || !same || !(a[0] | la | a[4] | lo)
        || a[0] > 90u || a[4] > 180u || la >= 60000u || lo >= 60000u
        || (a[3] != 'N' && a[3] != 'S') || (a[7] != 'E' && a[7] != 'W'))
        return 0;
    int32_t y = (int32_t)(a[0] * 10000000u + (la * 500u + 1u) / 3u);
    int32_t x = (int32_t)(a[4] * 10000000u + (lo * 500u + 1u) / 3u);
    *lat_e7 = a[3] == 'S' ? -y : y;
    *lon_e7 = a[7] == 'W' ? -x : x;
    return 1;
#else
    (void)lat_e7;
    (void)lon_e7;
    return -1;
#endif
}

#ifdef IC_RADIO_FREQ
uint32_t ic_frequency_hz(void)
{
    return *(const volatile uint32_t *)IC_RADIO_FREQ;
}
#endif

/* where a transmission started now would go out: the radio's own reckoning, the function its "may
 * transmit" judgement asks (profile [radio] tx_freq: ARM, it only reads). tx_freq_side: the bit that
 * says which side transmits, the function's argument; tx_freq_bad: a byte a side, not 0 = the duplex
 * or split sum is out of range, and the function would answer the receive frequency. 0 = not known */
uint32_t ic_tx_frequency_hz(void)
{
#ifdef IC_RADIO_TX_FREQ
    uint32_t side = 0;
#ifdef IC_RADIO_TX_FREQ_SIDE
    side = *(const volatile uint8_t *)IC_RADIO_TX_FREQ_SIDE >> IC_RADIO_TX_FREQ_SIDE_BIT & 1u;
#endif
#ifdef IC_RADIO_TX_FREQ_BAD
    if (((const volatile uint8_t *)IC_RADIO_TX_FREQ_BAD)[side])
        return 0;
#endif
    return ((uint32_t (*)(uint32_t))IC_RADIO_TX_FREQ)(side);
#else
    return 0;
#endif
}

/* the radio's facts for modules (ic705_radio.h); the table is made at the build (harness.radio_info_source) */
extern const struct ic_radio_info ic__radio_info;
const struct ic_radio_info *ic_radio_info(void)
{
    return &ic__radio_info;
}

/* the CW pitch as set on the radio (MULTI > CW PITCH, 300..900 Hz); 0 if this
 * firmware's profile does not give it */
uint32_t ic_cw_pitch_hz(void)
{
#ifdef IC_RADIO_CW_PITCH
    const volatile uint8_t *p = (const volatile uint8_t *)IC_RADIO_CW_PITCH;
    uint32_t hz = (uint32_t)p[0] | (uint32_t)p[1] << 8;
    return hz >= 300u && hz <= 900u ? hz : 0u;
#else
    return 0;
#endif
}

/* the MY call sign in use (the radio's MY1..6 choice): its 8 characters
 * without the trailing spaces, ended with 0; the length (0 = empty or not given by the profile) */
int ic_my_call(char out[9])
{
    int n = 0;
#ifdef IC_RADIO_MY_CALL
    const volatile uint8_t *p = (const volatile uint8_t *)IC_RADIO_MY_CALL;
    for (int i = 0; i < 8; i++) {
        uint8_t c = p[i];
        if (c < 0x21u || c > 0x7Eu)
            c = ' ';                                /* 0 or a control byte: a blank */
        out[i] = (char)c;
        if (c != ' ')
            n = i + 1;
    }
#endif
    out[n] = 0;
    return n;
}

/* whether this radio has a permission's functions and hooks: 0 for
 * those its model or profile lacks (IC_LACKS, harness.core_defines: "dv.read,gps.read,..."), else 1 */
int ic_has(const char *permission)
{
#ifdef IC_LACKS
    const char *l = IC_LACKS;
    while (*l) {
        const char *p = permission;
        while (*p && *p == *l)
            p++, l++;
        if (!*p && (!*l || *l == ','))
            return 0;
        while (*l && *l != ',')
            l++;
        if (*l)
            l++;
    }
#endif
    (void)permission;
    return 1;
}

/* the transmit state machine (0 = receiving); -1 if the profile does not give it */
int ic_tx_state(void)
{
#ifdef IC_RADIO_TX_STATE
    return *(const volatile uint8_t *)IC_RADIO_TX_STATE;
#else
    return -1;
#endif
}

/* ---- the radio's own CW keyer ----
 * K = IC_CW_STATE: +3 memory-send flags (bit7 sending), +4/+5/+6 the character
 * queue's read index, write index and free count (ring of IC_CW_RING_LEN
 * bytes, 64 usable), +7 the queue's flags (bit7 sending), +0x16 the dot
 * length. ic__cw_put does what the firmware's CI-V "send CW text" handler
 * does: append to the queue, then start it if it is not sending. Without the
 * profile's [cw_keyer] these do nothing and answer 0 / -1. */
#ifdef IC_CW_STATE
#define CW_K ((volatile uint8_t *)IC_CW_STATE)
#define IC_CW_RING_LEN 0x41u
/* the characters taken, a bit per ASCII code 32..95: A-Z 0-9 space / ? . , @ ^ */
static const uint8_t cw_chars[8] = { 0x01, 0xd0, 0xff, 0x83, 0xff, 0xff, 0xff, 0x47 };
#endif

/* the CI-V "send CW text" handler's checks: the current VFO's mode is of the
 * CW kind (1) and a flag of its entry (+0xE bit0) is clear; and break-in is on
 * (else the keyer keys without transmitting). 1 = may send */
int ic__cw_ready(void)
{
#ifdef IC_CW_STATE
    const volatile uint8_t *vfo;
#ifdef IC_CW_VFO_SELECT
    vfo = (const volatile uint8_t *)IC_CW_VFO_TABLE + 7u * ((*(const volatile uint8_t *)IC_CW_VFO_SELECT >> 1) & 1u);
#else
    vfo = (const volatile uint8_t *)IC_CW_VFO_TABLE;  /* the IC-7300: one entry, the VFO in use */
#endif
    return !((vfo[0xE] & 1u) || ((uint32_t (*)(uint32_t))IC_CW_MODE_KIND)(vfo[0xF] >> 4) != 1u
             || *(const volatile uint8_t *)IC_CW_BREAKIN == 0);
#else
    return 0;
#endif
}

/* SDK only (sdk/src/tx.c, SDK 0.2): modules send through ic_tx_request */
int ic__cw_put(const char *text)
{
#ifdef IC_CW_STATE
    volatile uint8_t *k = CW_K;
    const char *p = text;
    uint32_t w, room, n = 0;
    if (!ic__cw_ready())
        return 0;
    room = k[6];
    w = k[5];
    for (; *p && n < room; p++) {
        uint32_t c = (uint8_t)*p;
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (c - 32u >= 64u || !(cw_chars[(c - 32u) >> 3] >> (c & 7u) & 1u))
            continue;                                 /* skipped, but counted as used */
        ((volatile uint8_t *)IC_CW_RING)[w] = (uint8_t)c;
        w = w + 1u == IC_CW_RING_LEN ? 0u : w + 1u;
        n++;
    }
    if (n) {
        /* the keyer reads the queue in this same task: nothing was taken meanwhile */
        k[5] = (uint8_t)w;
        k[6] = (uint8_t)(room - n);
        if (!(k[7] & 0x80u))
            ((void (*)(void))IC_CW_START)();
    }
    return (int)(p - text);
#else
    (void)text;
    return 0;
#endif
}

int ic_cw_busy(void)
{
#ifdef IC_CW_STATE
    return ((CW_K[7] | CW_K[3]) & 0x80u) != 0;
#else
    return 0;
#endif
}

void ic__cw_stop(void)
{
#ifdef IC_CW_STATE
    ((void (*)(void))IC_CW_STOP_FIFO)();
    ((void (*)(void))IC_CW_STOP_MEMORY)();
#endif
}

uint32_t ic_cw_wpm(void)
{
#ifdef IC_CW_STATE
    if (*(const volatile uint16_t *)(IC_CW_STATE + 0x16u) == 0)
        return 0;                                     /* the firmware's own division would divide by 0 */
#ifdef IC_CW_WPM
    return ((uint32_t (*)(void))IC_CW_WPM)();
#else
    /* the IC-7300 has no such function: the IC-705's is 120000 / (50 * dot), its dot is set
     * from the KEY SPEED the same way on both (102000 / (7 * speed + 255)) */
    return (2400u / *(const volatile uint16_t *)(IC_CW_STATE + 0x16u)) & 0xFFu;
#endif
#else
    return 0;
#endif
}

int ic_cw_breakin(void)
{
#ifdef IC_CW_STATE
    uint32_t v = *(const volatile uint8_t *)IC_CW_BREAKIN;
    return v <= 2u ? (int)v : -1;
#else
    return -1;
#endif
}

int ic_ui_two_bands(void)
{
#ifdef IC_UI_TWO_BANDS_AT
    return (*(const volatile uint8_t *)IC_UI_TWO_BANDS_AT & IC_UI_TWO_BANDS_MASK) != 0u;
#else
    return 0;
#endif
}

#ifdef IC_UI_MODE_LIST
int ic_ui_mode_list_open(void)
{
    return *(const volatile uint16_t *)IC_UI_MODE_LIST == IC_UI_MODE_LIST_OPEN;
}
#endif

#ifdef IC_TUNE_SET_FREQ
/* the CI-V command's handler with n bytes of data where it reads them; the
 * bytes there before are put back (a CI-V frame being taken apart meanwhile
 * keeps its data) */
static int tune_call(uint32_t fn, const uint8_t *data, uint32_t n)
{
    typedef uint32_t (*civ_t)(uint32_t);
    volatile uint8_t *d = (volatile uint8_t *)IC_TUNE_DATA;
    uint8_t keep[5];
    uint32_t i, r;
    if (ic_tx_state() != 0)
        return -2;
#ifdef IC_TUNE_REFUSE_AT
    /* the command acts on the band operated: SUB (profile [tune] refuse) is not what the SDK reads */
    if ((*(const volatile uint8_t *)IC_TUNE_REFUSE_AT & IC_TUNE_REFUSE_MASK) == IC_TUNE_REFUSE_VALUE)
        return -3;
#endif
    for (i = 0; i < 5u; i++)
        keep[i] = d[i];
    for (i = 0; i < n; i++)
        d[i] = data[i];
    r = ((civ_t)fn)(n);                    /* ARM code: the call switches over */
    for (i = 0; i < 5u; i++)
        d[i] = keep[i];
    return r == 0u ? 0 : -3;
}

int ic_radio_tune(uint32_t hz)
{
    uint8_t b[5];
    if (hz == 0u)                          /* any 32-bit frequency fits the 10 digits; the radio refuses what it cannot */
        return -1;
    for (uint32_t i = 0; i < 5u; i++) {    /* BCD, the lowest two digits first */
        uint32_t lo = hz % 10u, hi = hz / 10u % 10u;
        b[i] = (uint8_t)(hi << 4 | lo);
        hz /= 100u;
    }
    return tune_call(IC_TUNE_SET_FREQ, b, 5u);
}

int ic_radio_mode(int mode, int filter)
{
    uint8_t b[2];
    if (mode < 0 || mode > 0x17 || (mode > 8 && mode != 0x17) || filter < 0 || filter > 3)
        return -1;
    b[0] = (uint8_t)mode;                  /* CI-V numbers are BCD: 0x17 = DV */
    b[1] = (uint8_t)filter;
    return tune_call(IC_TUNE_SET_MODE, b, filter ? 2u : 1u);
}
#endif

#ifdef IC_PRESET_LOAD
/* The radio reads which preset is in use from its EEPROM only as the PRESET screen opens; until then the
 * byte is 0, "the first one in use", after every power-on (all three radios in the emulator, 2026-12-25:
 * FT8 then loaded preset 1 as it ended). So the function that screen calls (profile [preset] list: it reads
 * the EEPROM into RAM, no more) is called once before the first use. In the UI task, as the screen does; on
 * a module's thread nothing is read and "none" is the answer until then. */
static uint32_t preset_known;
static int preset_list(void)
{
    if (!preset_known) {
        if (ic__in_module_thread())
            return 0;
        ((void (*)(void))IC_PRESET_LIST)();
        preset_known = 1;
    }
    return 1;
}

int ic_preset_active(void)
{
    if (!preset_list())
        return -1;
    uint8_t v = *(const volatile uint8_t *)IC_PRESET_ACTIVE;
    return v == 0xFF ? -1 : (int)v;
}

int ic_preset_load(int n)
{
    typedef void (*load_t)(void);
    if (n < 0 || n > 4 || !preset_list())
        return -1;
    *(volatile uint8_t *)IC_PRESET_SELECT = (uint8_t)n;
    ((load_t)IC_PRESET_LOAD)();
    return ic_preset_active() == n ? 0 : -2;
}

int ic_preset_unload(void)
{
    typedef void (*unload_t)(void);
    if (ic_preset_active() < 0)
        return 0;
    ((unload_t)IC_PRESET_UNLOAD)();
    return ic_preset_active() < 0 ? 0 : -2;
}
#endif

#if !defined(IC_CLOCK_BASE) && defined(IC_FRONT_TABLE)
/* the IC-7300: the radio's clock is not joined yet: all 0 */
void ic_clock(struct ic_clock *c)
{
    c->sec = c->min = c->hour = c->day = c->month = 0;
    c->year = 0;
}
#endif

#if defined(IC_CLOCK_BASE) && defined(IC_CLOCK_YMD)
/* the IC-7300: plain binary bytes, year - 2000,
 * month, day, the weekday (a bit), hour, minute, second; the program copies them from its clock chip's
 * copy, which it renews at times not known here (in the emulator never after start-up). The time given
 * is the program's time at the moment it last changed, plus the milliseconds since (IC_MS_COUNTER): so
 * the seconds run whether the program's clock moves every second, every minute or not at all. */
static uint32_t clk_w0, clk_w1, clk_ms, clk_set;   /* the program's bytes as last seen, the ms then */

static uint32_t days_in(uint32_t month, uint32_t year)
{
    static const uint8_t d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2u && year % 4u == 0u)           /* 2000..2099: every fourth year */
        return 29u;
    return month >= 1u && month <= 12u ? d[month - 1u] : 31u;
}

void ic_clock(struct ic_clock *c)
{
    const volatile uint8_t *b = (const volatile uint8_t *)IC_CLOCK_BASE;
    uint32_t w0, w1, cpsr, ms, since;
    do {                                   /* the same bytes twice: not taken while being written */
        w0 = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[4] << 24;
        w1 = b[5] | (uint32_t)b[6] << 8;
    } while (w0 != (b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[4] << 24)
             || w1 != (b[5] | (uint32_t)b[6] << 8));
    __asm__ volatile ("mrs %0, cpsr\n\tcpsid if" : "=r"(cpsr) :: "memory");
    ms = *(const volatile uint32_t *)IC_MS_COUNTER;
    if (!clk_set || w0 != clk_w0 || w1 != clk_w1) {
        clk_w0 = w0;
        clk_w1 = w1;
        clk_ms = ms;
        clk_set = 1;
    }
    since = (ms - clk_ms) / 1000u;
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    uint32_t year = 2000u + (w0 & 0xFFu), month = w0 >> 8 & 0xFFu, day = w0 >> 16 & 0xFFu;
    uint32_t hour = w0 >> 24, min = w1 & 0xFFu, sec = (w1 >> 8 & 0xFFu) + since;
    min += sec / 60u;
    sec %= 60u;
    hour += min / 60u;
    min %= 60u;
    while (hour >= 24u) {                  /* past midnight: the date too (only if the program's stays) */
        hour -= 24u;
        if (++day > days_in(month, year)) {
            day = 1u;
            if (++month > 12u) {
                month = 1u;
                year++;
            }
        }
    }
    c->sec = (uint8_t)sec;
    c->min = (uint8_t)min;
    c->hour = (uint8_t)hour;
    c->day = (uint8_t)day;
    c->month = (uint8_t)month;
    c->year = (uint16_t)year;
}
#elif defined(IC_CLOCK_BASE)
void ic_clock(struct ic_clock *c)
{
    /* plain binary bytes (: day 0x1B = 27) */
    const volatile uint8_t *b = (const volatile uint8_t *)IC_CLOCK_BASE;
    uint8_t s;
    do {                                   /* read again if the second changed meanwhile */
        s = b[0];
        c->min = b[1];
        c->hour = b[2];
        c->day = b[4];
        c->month = b[5];
        c->year = (uint16_t)(2000u + b[6]);
    } while (s != b[0]);
    c->sec = s;
}
#endif

#ifdef IC_VTX_SEND
void ic__vtx_start(uint32_t ch)
{
    if (ch < 8)
        ((void (*)(uint32_t))IC_VTX_SEND)(ch);
}

void ic__vtx_stop(void)
{
    ((void (*)(void))IC_VTX_STOP)();
}

int ic_voice_tx_busy(void)
{
    return *(volatile uint8_t *)IC_VTX_STATE != 0;
}

int ic_voice_tx_memory(uint32_t ch)
{
    return ch < 8 ? ((volatile uint8_t *)IC_VTX_TABLE)[ch] : 1;
}

int ic_voice_tx_rescan(void)
{
    if (((int (*)(void))IC_VTX_RESCAN_BUSY)() > 0)
        return 0;
    ((void (*)(uint32_t, uint32_t))IC_VTX_RESCAN)(3u, 0u);
    return 1;
}
#endif

#ifdef IC_FS_OPEN
typedef int (*fs_req4)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef int (*fs_wait_t)(int, uint32_t, uint32_t);

static int fs_call(uint32_t fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    int id = ((fs_req4)fn)(a, b, c, d);
    return (int)(int8_t)((fs_wait_t)IC_FS_WAIT)(id, IC_FS_WAIT_CODE, 0);
}

static int path_ok(const char *p)
{
    static const char root[] = "C:\\IC-705\\";
    for (int i = 0; root[i]; i++)
        if (p[i] != root[i])
            return 0;
    for (const char *q = p; *q; q++)
        if (q[0] == '.' && q[1] == '.')
            return 0;
    return 1;
}

#ifdef IC_SD_ROOT
/* The radio's own folder for the SDK's files (profile [sdk] sd_root): a
 * module written for "C:\IC-705\..." finds its files in this folder; a path in the folder itself is
 * taken as it is. 0 if neither, or the result does not fit. */
static const char *sd_path(const char *p, char *buf, uint32_t size)
{
    static const char root[] = IC_SD_ROOT;
    uint32_t i = 0;
    while (root[i] && p[i] == root[i])
        i++;
    if (root[i]) {
        if (!path_ok(p))
            return 0;
        p += sizeof "C:\\IC-705\\" - 1u;               /* the rest after the IC-705's folder */
    } else {
        p += i;
    }
    for (const char *q = p; *q; q++)
        if (q[0] == '.' && q[1] == '.')
            return 0;
    uint32_t n = 0;
    for (i = 0; root[i]; i++)
        buf[n++] = root[i];
    for (; *p; p++) {
        if (n + 1u >= size)
            return 0;
        buf[n++] = *p;
    }
    buf[n] = 0;
    return buf;
}
#endif

/* one caller-owned work area per open file (see the profile's [fs]). Slots
 * 0 and 1 are the module's (ic_file_open); slot 2 is the SD loader's own, so
 * that it can check the next module while the one in RAM holds both of its
 * files open (GEOLOC keeps two tables open: the loader said FILE NOT FOUND,
 * 2026-12-13) */
#define IC_FILES 3
#define IC_FILES_MODULE 2
/* the work areas come from the heap at a slot's first use, so that a
 * module that never opens a file does not pay for them */
static uint32_t *file_work[IC_FILES];
static int file_handle[IC_FILES] = { -1, -1, -1 };
static uint8_t file_writes[IC_FILES];             /* opened to write (1, 2) */
static volatile uint8_t file_opening[IC_FILES];   /* a thread is opening a file in this slot */
/* for the tests: bit i = slot i open; and how many
 * times a module was taken out with a file of its own still open (the SDK
 * closes it then, but the module should have: "sdk.files_left_open") */
volatile uint32_t ic__file_slots, ic__files_left;

static int file_open(const char *path, int write, int first, int last)
{
    uint32_t h = 0;
    int slot = -1;
#ifdef IC_SD_ROOT
    char where[96];
    if (!(path = sd_path(path, where, sizeof where)))
        return -100;
#else
    if (!path_ok(path))
        return -100;
#endif
    /* the slot is taken here, before the calls below wait for the card: another
     * thread (a module's second thread) must not take the same slot and its
     * work area meanwhile */
    for (int i = first; i < last; i++)
        if (file_handle[i] < 0 && !__atomic_test_and_set(&file_opening[i], __ATOMIC_SEQ_CST)) { slot = i; break; }
    if (slot < 0)
        return -101;
#ifdef IC_HEAP_A_START
    if (!file_work[slot])
        file_work[slot] = ic_alloc(256u * sizeof(uint32_t));
#endif
    uint32_t *work = file_work[slot];
    if (!work) {
        file_opening[slot] = 0;
        return -102;
    }
    for (int i = 0; i < 256; i++)
        work[i] = 0;
    int r;
    if (write == 1) {
        r = fs_call(IC_FS_CREATE, (uint32_t)path, 0, (uint32_t)work, 0);
        if (r) {
            file_opening[slot] = 0;
            return r < 0 ? r : -r;
        }
    }
    r = fs_call(IC_FS_OPEN, (uint32_t)path, write == 2 ? IC_FS_MODE_APPEND : write ? IC_FS_MODE_WRITE : IC_FS_MODE_READ, (uint32_t)&h, (uint32_t)work);
    if (r) {
        file_opening[slot] = 0;
        return r < 0 ? r : -r;
    }
    file_writes[slot] = write ? 1u : 0u;
    file_handle[slot] = (int)h;
    ic__file_slots |= 1u << slot;
    file_opening[slot] = 0;
    return (int)h;
}

int ic_file_open(const char *path, int write)
{
    return file_open(path, write, 0, IC_FILES_MODULE);
}

/* the SD loader's slot (loader.c) */
int ic__file_open_sdk(const char *path)
{
    return file_open(path, 0, IC_FILES_MODULE, IC_FILES);
}

int ic_file_read(int handle, void *buf, uint32_t len)
{
    uint32_t done = 0;
    int r = fs_call(IC_FS_READ, (uint32_t)handle, (uint32_t)buf, len, (uint32_t)&done);
    return r ? (r < 0 ? r : -r) : (int)done;
}

int ic_file_write(int handle, const void *buf, uint32_t len)
{
    uint32_t done = 0;
    int r = fs_call(IC_FS_WRITE, (uint32_t)handle, (uint32_t)buf, len, (uint32_t)&done);
    return r ? (r < 0 ? r : -r) : (int)done;
}

int ic_file_seek(int handle, uint32_t offset)
{
    uint32_t pos = 0;
    int r = fs_call(IC_FS_SEEK, (uint32_t)handle, offset, 0, (uint32_t)&pos);
    return r ? (r < 0 ? r : -r) : (int)pos;
}

#ifdef IC_FS_DIR_OPEN
/* The radio's own folder on the card, one file at a time, with the requests the firmware's own list makes (profile [fs]
 * dir_open, dir_read, dir_close: 6, 9, 7). On a thread, as the file functions.
 * An entry's record: the name's buffer and its room are given, and the place in the folder (0, then `next`). A long
 * name comes as a record of its own (kind 3), followed by its file's (kind 1, the 8.3 name). */
struct dirent_rec {
    uint32_t w0, w1;
    char *name;
    uint16_t room;                            /* in: the buffer's size; out: the name's length */
    uint8_t kind, b15;
    uint32_t w4, bytes, time[3], attr, w10, at, next, more[8];
};
static uint32_t dir_at;
#ifdef IC_FU_IN_AREA                             /* only the updater reads a folder: beside it in the module area (split.py) */
#define WITH_UPDATER __attribute__((section(".fu_text")))
#define FOLDER_AT __attribute__((section(".fu_rodata")))
#else
#define WITH_UPDATER
#define FOLDER_AT
#endif
#define IC_FS_DIR_END (-21)                    /* what the request gives after the last entry (all three radios, tried) */

WITH_UPDATER int ic__dir_open(void)
{
    static const char folder[] FOLDER_AT =
#ifdef IC_SD_ROOT
        IC_SD_ROOT;
#else
        "C:\\IC-705\\";
#endif
    char path[sizeof folder];
    uint32_t h = 0, work[64], n = sizeof folder - 2u;   /* without the last backslash */
    for (uint32_t i = 0; i < 64u; i++)
        work[i] = 0;
    for (uint32_t i = 0; i < n; i++)
        path[i] = folder[i];
    path[n] = 0;
    dir_at = 0;
    int r = fs_call(IC_FS_DIR_OPEN, (uint32_t)path, (uint32_t)&h, (uint32_t)work, 0);
    return r ? (r < 0 ? r : -r) : (int)h;
}

/* 1: a file: its name (the long one when it fits and is ASCII, else the 8.3 one) and length; 0: no more; < 0: failed */
WITH_UPDATER int ic__dir_next(int h, char *name, uint32_t size, uint32_t *bytes)
{
    char buf[2][256];
    int is_long = 0;
    for (;;) {
        struct dirent_rec e;
        char *to = buf[is_long];
        for (uint32_t i = 0; i < sizeof e / 4u; i++)
            ((uint32_t *)&e)[i] = 0;
        to[0] = 0;
        e.name = to;
        e.room = sizeof buf[0];
        e.at = dir_at;
        int r = fs_call(IC_FS_DIR_READ, (uint32_t)h, (uint32_t)&e, 0, 0);
        if (r)
            return r == IC_FS_DIR_END ? 0 : r < 0 ? r : -r;
        dir_at = e.next;
        if (!to[0])
            return 0;
        if (e.kind == 3u) {
            is_long = 1;
            continue;
        }
        if (e.kind != 1u) {                     /* a folder */
            is_long = 0;
            continue;
        }
        uint32_t n = 0;
        const char *from = to;
        if (is_long) {
            for (n = 0; buf[0][n] >= ' ' && buf[0][n] < 0x7F; n++)
                ;
            if (!buf[0][n] && n < size)
                from = buf[0];
        }
        for (n = 0; from[n] && n + 1u < size; n++)
            name[n] = from[n];
        name[n] = 0;
        *bytes = e.bytes;
        return 1;
    }
}

WITH_UPDATER void ic__dir_close(int h) { fs_call(IC_FS_DIR_CLOSE, (uint32_t)h, 0, 0, 0); }

/* request 10: make a folder (its whole path, the drive too) */
WITH_UPDATER void ic__dir_make(const char *path)
{
    uint32_t work[64];
    for (uint32_t i = 0; i < 64u; i++)
        work[i] = 0;
    fs_call(IC_FS_DIR_MAKE, (uint32_t)path, (uint32_t)work, 0, 0);
}
#endif

static uint32_t *delete_work;                 /* the resident part's once a module is in (ic__module_begin) */

int ic_file_delete(const char *path)
{
    uint32_t *work = delete_work;
#ifdef IC_SD_ROOT
    char where[96];
    if (!(path = sd_path(path, where, sizeof where)))
        return -100;
#else
    if (!path_ok(path))
        return -100;
#endif
#ifdef IC_HEAP_A_START
    if (!work)
        work = delete_work = ic_alloc(128u * sizeof(uint32_t));
#endif
    if (!work)
        return -102;
    for (int i = 0; i < 128; i++)
        work[i] = 0;
    int r = fs_call(IC_FS_DELETE, (uint32_t)path, (uint32_t)work, 0, 0);
    return r < 0 ? r : -r;
}

int ic_file_close(int handle)
{
    int r = fs_call(IC_FS_CLOSE, (uint32_t)handle, 0, 0, 0);
    for (int i = 0; i < IC_FILES; i++)
        if (file_handle[i] == handle) {
            file_handle[i] = -1;
            ic__file_slots &= ~(1u << i);
        }
    return r ? (r < 0 ? r : -r) : 0;
}
#endif

/* ---- input grab (key.filter) ----
 * Two holders: the module (ic_input_grab) and the SDK itself (the launcher's
 * list, its hold until the finger is up, the loader's banner: ic__sdk_grab).
 * The input is the module's while either holds it; one letting go does not
 * take the other's (the launcher's hold used to drop a grab a module had
 * just taken in its entry function, 2026-12-01). */
volatile uint32_t ic__input_grab;
static volatile uint32_t grab_module, grab_sdk;
static uint32_t grab_prev, grab_exits;

void ic_input_grab(int on)
{
    grab_module = on ? 1u : 0u;
    ic__input_grab = grab_module | grab_sdk;
    grab_exits = 0;
}

void ic__sdk_grab(int on)
{
    grab_sdk = on ? 1u : 0u;
    ic__input_grab = grab_module | grab_sdk;
}

int ic_input_grabbed(void)
{
    return (int)ic__input_grab;
}

/* The firmware's screen saver has closed the display (its EGL display handle is 0 then).
 * A held input must not keep the radio asleep: the key or the
 * touch that wakes it goes to the firmware (on the radio a module's full screen, ACARS's
 * DETAIL, stayed dark after the saver until this, 2026-12-13). */
int ic__screen_asleep(void)
{
#ifdef IC_TEXT_DISPLAY
    return *(volatile uint32_t *)IC_TEXT_DISPLAY == 0u;
#else
    return 0;
#endif
}

#if defined(IC_TOUCH_BLOCK) || defined(IC_FRONT_TABLE)
int ic_touch(uint32_t *x, uint32_t *y);
#endif
/* touch.event: 1 = the modules do not get this touch: the screen is asleep, or the finger that
 * woke the radio is still down (the radio opens its display while the finger is on the glass:
 * the rest of that touch is not a press on a module's screen; seen with the emulator's real saver,
 * DETAIL's back button) */
int ic__touch_skip(void)
{
#if defined(IC_TOUCH_BLOCK) || defined(IC_FRONT_TABLE)
    static uint32_t latch;
    uint32_t x, y;
    const int down = ic_touch(&x, &y);
    if (ic__screen_asleep()) {
        latch = 1;
        return 1;
    }
    if (latch) {
        if (down)
            return 1;
        latch = 0;
    }
#endif
    return 0;
}

/* called on every key scan; 1 = the grab was just released, or the key goes to the firmware */
/* While a module holds the input, the firmware never sees the keys, touches and dial steps it
 * takes, so its screen saver counted on (owner, 2026-12-17: a full-screen keyboard went to sleep
 * after the 1 minute set). The SDK tells the firmware "an operation happened" as its own key
 * handler does (profile [ui] activity: the time since the last operation back to 0).
 * At most once every 50 key scans while a finger stays down. */
static uint32_t activity_at __attribute__((unused));   /* unused without [ui] activity */

static void ic__activity(int edge)
{
#ifdef IC_UI_ACTIVITY
    if (!edge && ic__ticks - activity_at < 50u)
        return;
    activity_at = ic__ticks;
    ((uint32_t (*)(void))IC_UI_ACTIVITY)();               /* ARM code */
#else
    (void)edge;
#endif
}

uint32_t ic__grab_guard(uint32_t r)
{
    uint32_t edge = r && r != grab_prev;
    grab_prev = r;
    if (ic__input_grab && ic__screen_asleep())
        return 1;
    if (!ic__input_grab || !edge)
        return 0;
    ic__activity(1);                                 /* a key the module takes */
    if (r != IC_KEY_EXIT) {
        grab_exits = 0;
        return 0;
    }
    if (++grab_exits >= 2) {                         /* EXIT twice: everything lets go */
        grab_module = grab_sdk = 0;
        ic__input_grab = 0;
        grab_exits = 0;
        return 1;
    }
    return 0;
}

#ifdef IC_TOUCH_BLOCK
/* The touch is read from the firmware's own touch state (IC_TOUCH_STATE,
 * [V emulator]): byte +5 is 1 while
 * a finger is down (from the first position until about 50 ms after it is
 * lifted), +0x14 / +0x16 are the position now (they follow the finger). The
 * copies the firmware's screens read are +0x18.. and the block (IC_TOUCH_BLOCK
 * + 9..12): the firmware writes +0x18 only when the position changes, and
 * copies it into the block every 20 ms while the finger is down.
 * ic__touch_after hides a touch by writing "no touch" into those copies.
 * Before, ic_touch read the block: it read back the SDK's own "no touch" and
 * answered "released" with the finger still down (at once, then 50 ms later
 * with the hold that was tried 2026-12-03). The launcher then let its hold go,
 * and the next position the firmware wrote went to the radio's screen under
 * the list (seen on the radio 2026-12-03). The state is not written by the
 * SDK, so a hidden touch and an injected one do not change what is read here. */
int ic_touch(uint32_t *x, uint32_t *y)
{
    const volatile uint8_t *s = (const volatile uint8_t *)IC_TOUCH_STATE;
    if (!s[5])
        return 0;
    uint32_t px = *(const volatile uint16_t *)(IC_TOUCH_STATE + 0x14u);
    uint32_t py = *(const volatile uint16_t *)(IC_TOUCH_STATE + 0x16u);
    if (px >= 480u || py >= 272u)
        return 0;
    *x = px;
    *y = py;
    return 1;
}

static void touch_hide(void)
{
    volatile uint8_t *b = (volatile uint8_t *)IC_TOUCH_BLOCK;
    b[9] = 0x27; b[10] = 0x0F; b[11] = 0x27; b[12] = 0x0F;
    volatile uint16_t *s = (volatile uint16_t *)(IC_TOUCH_STATE + 0x18u);
    for (int i = 0; i < 4; i++)
        s[i] = 9999;
}

/* a touch for the firmware: `polls` readings at (x, y), then one release */
static volatile uint32_t inject_left, inject_x, inject_y;

/* only inside one of the profile's [[touch_targets]] while it is shown (:
 * nothing that transmits is listed); elsewhere refused: 0 */
extern const uint32_t ic__touch_targets[], ic__touch_target_count;
int ic_touch_inject(uint32_t x, uint32_t y, uint32_t polls)
{
    uint32_t i;
    const uint32_t *t;
    if (x >= 480u || y >= 272u || polls == 0 || polls > 50u)
        return 0;
    for (i = 0, t = ic__touch_targets; i < ic__touch_target_count; i++, t += 6)
        if (x >= t[0] && y >= t[1] && x <= t[2] && y <= t[3] && *(const volatile uint16_t *)t[4] == t[5])
            break;
    if (i == ic__touch_target_count) {
        ic_log_u32("sdk.touch_refused", x << 16 | y);
        return 0;
    }
    inject_x = x;
    inject_y = y;
    inject_left = polls + 1u;
    return 1;
}

/* key.filter (the harness's dispatcher): a module may pass a key on or
 * drop it (0); another key in its place is not taken */
uint32_t ic__key_keep(uint32_t in, uint32_t out)
{
    if (out == 0 || out == in)
        return out;
    ic_log_u32("sdk.key_refused", out);
    return in;
}

/* after the touch hook's handlers: hide the touch from the firmware while
 * grabbed, or give it the injected one */
void ic__touch_after(void)
{
    volatile uint8_t *b = (volatile uint8_t *)IC_TOUCH_BLOCK;
    if (inject_left) {
        inject_left--;
        uint32_t x = inject_left ? inject_x : 9999u, y = inject_left ? inject_y : 9999u;
        b[9] = (uint8_t)(x >> 8); b[10] = (uint8_t)x; b[11] = (uint8_t)(y >> 8); b[12] = (uint8_t)y;
        return;
    }
    /* a finger that was down while the input was held stays hidden until it is
     * lifted, whoever lets the hold go (the launcher choosing a module, a
     * module closing its screen at the press): the radio never gets the rest
     * of that touch as a touch of its own */
    static uint32_t latch;
    uint32_t tx, ty;
    int down = ic_touch(&tx, &ty);
    if (ic__screen_asleep()) {                    /* the touch wakes the radio (ic__grab_guard) */
        latch = 0;
        return;
    }
    if (!ic__input_grab) {
        if (latch && down)
            touch_hide();
        else
            latch = 0;
        return;
    }
    if (down) {
        ic__activity(!latch);                        /* a touch the module takes */
        latch = 1;
    }
#ifdef IC_DIAL_MAIN_AT
    if (*(volatile uint8_t *)IC_DIAL_SEEN_MAIN_AT != *(volatile uint8_t *)IC_DIAL_MAIN_AT
        || *(volatile uint8_t *)(IC_DIAL_SEEN_MAIN_AT + 1u) != *(volatile uint8_t *)(IC_DIAL_MAIN_AT + 1u)
#ifdef IC_DIAL_SEEN_PBT_AT
        || *(volatile uint8_t *)IC_DIAL_SEEN_PBT_AT != *(volatile uint8_t *)IC_DIAL_PBT_AT
#endif
#ifdef IC_DIAL_SEEN_AF_AT
        || *(volatile uint8_t *)IC_DIAL_SEEN_AF_AT != *(volatile uint8_t *)IC_DIAL_AF_AT
#endif
        || *(volatile uint8_t *)IC_DIAL_SEEN_MULTI_AT != *(volatile uint8_t *)IC_DIAL_MULTI_AT)
        ic__activity(1);                             /* dial steps the module takes */
    /* the dials' steps of this pass are "used" before the firmware's UI loop
     * sees them: copy the counts into its last-handled copies */
    *(volatile uint8_t *)IC_DIAL_SEEN_MAIN_AT = *(volatile uint8_t *)IC_DIAL_MAIN_AT;
    *(volatile uint8_t *)(IC_DIAL_SEEN_MAIN_AT + 1u) = *(volatile uint8_t *)(IC_DIAL_MAIN_AT + 1u);
#ifdef IC_DIAL_SEEN_PBT_AT
    *(volatile uint8_t *)IC_DIAL_SEEN_PBT_AT = *(volatile uint8_t *)IC_DIAL_PBT_AT;
#endif
#ifdef IC_DIAL_SEEN_AF_AT
    *(volatile uint8_t *)IC_DIAL_SEEN_AF_AT = *(volatile uint8_t *)IC_DIAL_AF_AT;
#endif
    *(volatile uint8_t *)IC_DIAL_SEEN_MULTI_AT = *(volatile uint8_t *)IC_DIAL_MULTI_AT;
#endif
    touch_hide();
}
#endif

#ifdef IC_FRONT_TABLE
/* the IC-7300: a touch for the program, as on the IC-705 only inside one of
 * the profile's [[touch_targets]] while it is shown (nothing that transmits is listed), elsewhere refused
 * (0). The program's touches come from the front unit's table through one reading (0x200640E4): for
 * `polls` readings ic__touch_after2 puts the position where that reading put it, then "no touch" (9999) */
extern const uint32_t ic__touch_targets[], ic__touch_target_count;
static volatile uint32_t inject_left, inject_x, inject_y, inject_on;
#define INJECT_UP 3u                                 /* readings of "no touch" before the position */
int ic_touch_inject(uint32_t x, uint32_t y, uint32_t polls)
{
    uint32_t i;
    const uint32_t *t;
    if (x >= 480u || y >= 272u || polls == 0 || polls > 50u)
        return 0;
    for (i = 0, t = ic__touch_targets; i < ic__touch_target_count; i++, t += 6)
        if (x >= t[0] && y >= t[1] && x <= t[2] && y <= t[3] && *(const volatile uint16_t *)t[4] == t[5])
            break;
    if (i == ic__touch_target_count) {
        ic_log_u32("sdk.touch_refused", x << 16 | y);
        return 0;
    }
    inject_x = x;
    inject_y = y;
    inject_on = polls + 1u;
    inject_left = polls + 1u + INJECT_UP;
    return 1;
}

/* The IC-7300: the panel, the keys and the dials come from the front
 * unit's status table (profile [front] table, written by the SCIF3 receive interrupt): byte 19 is 0
 * while a finger is down, bytes 20..23 the position (x, y, big-endian). Every reading of the
 * firmware goes through one function (0x200640E4), whose two calls are the touch hook's sites: after
 * it, the SDK hides the touch from the firmware (9999, as the function itself answers "no touch")
 * while a module holds the input. */
int ic_touch(uint32_t *x, uint32_t *y)
{
    const volatile uint8_t *t = (const volatile uint8_t *)IC_FRONT_TABLE;
    if (t[19] != 0u)
        return 0;
    uint32_t px = (uint32_t)t[20] << 8 | t[21], py = (uint32_t)t[22] << 8 | t[23];
    if (px >= 480u || py >= 272u)
        return 0;
    *x = px;
    *y = py;
    return 1;
}

/* key.filter: a module may pass a key on or drop it (0), never put another in its place (as on the
 * IC-705): no TRANSMIT, TUNER or VOX made by a module */
uint32_t ic__key_keep(uint32_t in, uint32_t out)
{
    if (out == 0 || out == in)
        return out;
    ic_log_u32("sdk.key_refused", out);
    return in;
}

/* the dials' steps are "used" before the firmware sees them while a module holds the input: the
 * counts copied into the program's copy of the table, which it compares them with (no copy for the
 * AF knob). After every touch reading, and (profile hook dial.hide) right before the firmware's MAIN
 * and MULTI dial handlers: its UI loop runs them before it reads the touch, so a step that came
 * between the reading and those handlers moved the frequency (on a radio, 2026-12-21: MULTI turned
 * while mahjong held the input moved the cursor and the frequency) */
void ic__dial_hide(void)
{
#ifdef IC_DIAL_MAIN_AT
    if (!ic__input_grab || ic__screen_asleep())
        return;
    if (*(volatile uint8_t *)IC_DIAL_SEEN_MAIN_AT != *(volatile uint8_t *)IC_DIAL_MAIN_AT
        || *(volatile uint8_t *)(IC_DIAL_SEEN_MAIN_AT + 1u) != *(volatile uint8_t *)(IC_DIAL_MAIN_AT + 1u)
#ifdef IC_DIAL_SEEN_PBT_AT
        || *(volatile uint8_t *)IC_DIAL_SEEN_PBT_AT != *(volatile uint8_t *)IC_DIAL_PBT_AT
#endif
        || *(volatile uint8_t *)IC_DIAL_SEEN_MULTI_AT != *(volatile uint8_t *)IC_DIAL_MULTI_AT)
        ic__activity(1);
    *(volatile uint8_t *)IC_DIAL_SEEN_MAIN_AT = *(volatile uint8_t *)IC_DIAL_MAIN_AT;
    *(volatile uint8_t *)(IC_DIAL_SEEN_MAIN_AT + 1u) = *(volatile uint8_t *)(IC_DIAL_MAIN_AT + 1u);
#ifdef IC_DIAL_SEEN_PBT_AT
    *(volatile uint8_t *)IC_DIAL_SEEN_PBT_AT = *(volatile uint8_t *)IC_DIAL_PBT_AT;
#endif
    *(volatile uint8_t *)IC_DIAL_SEEN_MULTI_AT = *(volatile uint8_t *)IC_DIAL_MULTI_AT;
#endif
}

/* after the touch hook's handlers: x, y are where the firmware's reading put the position */
void ic__touch_after2(uint32_t xp, uint32_t yp)
{
    static uint32_t latch;
    uint32_t tx, ty;
    if (inject_left) {             /* ic_touch_inject: let go (the finger that asked may be down), the */
        inject_left--;             /* position, let go; a finger still down stays hidden until it lifts */
        uint32_t on = inject_left >= 1u && inject_left < inject_on;
        *(volatile uint16_t *)xp = (uint16_t)(on ? inject_x : 9999u);
        *(volatile uint16_t *)yp = (uint16_t)(on ? inject_y : 9999u);
        if (!inject_left)
            latch = 1;
        return;
    }
    int down = ic_touch(&tx, &ty);
    if (ic__screen_asleep()) {
        latch = 0;
        return;
    }
    if (!ic__input_grab) {
        if (latch && down) {
            *(volatile uint16_t *)xp = 9999;
            *(volatile uint16_t *)yp = 9999;
        } else {
            latch = 0;
        }
        return;
    }
    if (down) {
        ic__activity(!latch);
        latch = 1;
    }
    ic__dial_hide();
    *(volatile uint16_t *)xp = 9999;
    *(volatile uint16_t *)yp = 9999;
}
#endif

#ifdef IC_DIAL_MAIN_AT
/* a dial's count now (MAIN 16 bit, the others 8 bit, free-running); 0, so never a step, for one the
 * radio does not have (PBT and AF: the profile's [dial] leaves them out) */
uint32_t ic__dial_count(int which)
{
    switch (which) {
    case IC_DIAL_MAIN:
        return (uint32_t)*(volatile uint8_t *)IC_DIAL_MAIN_AT << 8 | *(volatile uint8_t *)(IC_DIAL_MAIN_AT + 1u);
    case IC_DIAL_MULTI: return *(volatile uint8_t *)IC_DIAL_MULTI_AT;
#ifdef IC_DIAL_AF_AT
    case IC_DIAL_AF: return *(volatile uint8_t *)IC_DIAL_AF_AT;
#endif
#ifdef IC_DIAL_PBT_AT
    case IC_DIAL_PBT: return *(volatile uint8_t *)IC_DIAL_PBT_AT;
#endif
    default: return 0;
    }
}

/* the steps since this module's last call for that dial (the first call: 0;
 * ic__module_begin makes the next module's first call the first again) */
static uint32_t dial_last[4], dial_seen;
int ic_dial_delta(int which)
{
    if (which < 0 || which > 3)
        return 0;
    uint32_t now = ic__dial_count(which);
    int d;
    if (!(dial_seen >> which & 1u))
        d = 0;
    else if (which == IC_DIAL_MAIN)
        d = (int16_t)(uint16_t)(now - dial_last[which]);
    else
        d = (int8_t)(uint8_t)(now - dial_last[which]);
    dial_seen |= 1u << which;
    dial_last[which] = now;
    return d;
}
#else
int ic_dial_delta(int which)
{
    (void)which;
    return 0;
}
#endif

/* ---- the SD loader: a module comes into RAM / is taken out ---- */
void ic__overlay_reset(void);
static void heaps_mark(void)
{
#if defined(IC_FS_OPEN) && defined(IC_HEAP_A_START)
    for (int i = 0; i < IC_FILES; i++)
        if (!file_work[i])
            file_work[i] = ic_alloc(256u * sizeof(uint32_t));
    if (!delete_work)
        delete_work = ic_alloc(128u * sizeof(uint32_t));
#endif
#ifdef IC_HEAP_A_START
    heap_mark[0] = ic__heap_next[0];
    heap_mark[1] = ic__heap_next[1];
#endif
}

#ifdef IC_FW_UPDATE
/* the updater's memory (loader.c fu_out): in = 1: the heaps marked before it takes from them; 0: as they were then */
WITH_UPDATER void ic__fu_heap(int in)
{
    static uint32_t marked;
    if (in && !marked)
        heaps_mark();
    else if (!in && marked) {
        ic__heap_next[0] = heap_mark[0];
        ic__heap_next[1] = heap_mark[1];
    }
    marked = (uint32_t)in;
}

/* this thread (ic_thread_start's number) is still in the function it was started with */
WITH_UPDATER int ic__thread_busy(uint32_t id)
{
    for (uint32_t k = 0; k < ic__nthreads; k++)
        if (ic__tslots[k].id == id && ic__tslots[k].state == 1)
            return 1;
    return 0;
}
#endif

/* before a module's first ui.tick: what the resident part holds is set aside
 * (file work areas), and the heaps are marked to be given back later */
void ic__module_begin(void)
{
    heaps_mark();
#ifdef IC_DIAL_MAIN_AT
    dial_seen = 0;                                   /* the steps turned before are not this module's */
#endif
    ic__tx_module_begin();
    ic__module_stopping = 0;
    ic__module_active = 1;
}

/* after the module's threads are parked and its hooks are out of the table */
void ic__module_end(void)
{
#ifdef IC_FS_OPEN
    if (ic__file_slots & ((1u << IC_FILES_MODULE) - 1u)) {
        ic__files_left++;
        ic_log_u32("sdk.files_left_open", ic__file_slots);
    }
    for (int i = 0; i < IC_FILES; i++)
        if (file_handle[i] >= 0)
            ic_file_close(file_handle[i]);
#endif
    ic__net_end();                                   /* its sockets (net.c) */
    ic__tx_module_end();                             /* its transmission (tx.c) */
    grab_module = 0;                                 /* the module's; the SDK's own stays (its banner) */
    ic__input_grab = grab_sdk;
#if defined(IC_TOUCH_BLOCK) || defined(IC_FRONT_TABLE)
    inject_left = 0;
#endif
    ic__overlay_reset();
    ic_screen_use(0);
#ifdef IC_HEAP_A_START
    ic__heap_next[0] = heap_mark[0];
    ic__heap_next[1] = heap_mark[1];
    heap_far = 0;                                    /* its variables at the top of heap_a are free again */
#endif
#ifdef IC_FW_MALLOC
    for (int i = 0; i < FW_POOL; i++)
        fw_pool[i].used = 0;
#endif
    ic__module_active = 0;
    ic__module_stopping = 0;
}

/* a file open for writing (the SD loader's forced end waits for it, above) */
static int files_writing(void)
{
#ifdef IC_FS_OPEN
    for (int i = 0; i < IC_FILES; i++)
        if (file_handle[i] >= 0 && file_writes[i])
            return 1;
#endif
    return 0;
}
