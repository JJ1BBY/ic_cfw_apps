/* SDK: the resident part's module loader, MIT.
 * Built into the resident part only (tools/ic705mod/split.py, -DIC_LOADER).
 *
 * At the first ui.tick a thread starts. It waits for the SD card and reads
 * C:\IC-705\MODS\LIST.TXT (one module file name per line). Each listed file
 * is checked whole (header, CRC-32, HMAC-SHA256 signature; read into the
 * empty module area as scratch), and the ones that pass make the launcher's
 * list (name, modes and order from their header). If ACTIVE.TXT names one
 * of them, it is loaded (its entry is not called).
 *
 * Choosing an entry in the launcher (QUICK held, or FUNCTION page 2): the
 * module in RAM gets its entry called; another one is taken out first
 * (its stop function, its threads return or are ended, its hooks out of the
 * table, the resident part's things given back) and the chosen one is read,
 * checked again, put in place and its entry called. Entry and stop run from
 * ui.tick (task context). The chosen file is checked whole before the module
 * in RAM is touched; if it fails then, that module goes on. If it fails only
 * while being read into place, the module taken out is read back (not
 * started). The screen says what is being done and why it failed
 * (launcher.c banner). Results in the log ("loader.*"). */
#include <stdint.h>
#include "ic705.h"
#include "ic_sha256.h"
#include "ic_settings.h"

#ifdef IC_LOADER
int ic__heap_far_ok(uint32_t n, int now);   /* now = 0: before a swap (runtime.c) */
void ic__heap_far_set(uint32_t n);
#define MAGIC 0x444D4349u                 /* "ICMD" */
#ifdef IC_ICM4
/* format 4: one file for every radio model. No firmware or
 * resident build named: the SDK functions by number (sdk/abi/exports.txt), filled into the
 * module's import slots from ic__exports; the hooks by number (sdk/abi/hooks.txt), mapped by
 * ic__hook_map; the module linked anywhere, moved here by its relocation list. */
#define FORMAT 4u
#define HEAD 0x90u
#define MAX_IMPORTS 1024u
extern const uint32_t ic__exports[IC_NEXPORTS];   /* split.py: by number, 0 = not on this radio */
extern const uint8_t ic__hook_map[IC_NHOOK_IDS];  /* split.py: hook number -> table index, 0xFF = none */
uint32_t ic__mod_base, ic__mod_delta;             /* where the module in RAM was put (the tests read them) */
#else
#define FORMAT 3u                 /* 3: 0x7C = zeroed variables at the top of heap_a */
#define HEAD 0x80u
#endif
#define MAX_HOOKS 16u
#define MAX_MODS 20u                      /* the launcher shows them in pages of 7 */
#define PERM_TX_RANGE 0x80000000u         /* never loaded */
#define PERM_LIB      0x40000000u         /* a library (split.py libraries): read into heap_a */
#define PERM_PART     0x20000000u         /* a module's part: read while it runs */
#define LIB_OF(p)     (((p) >> 8) & 0xFFu) /* the library a module needs (1..ic__lib_count) */
extern void *volatile ic__lib_slots[];
extern const char *const ic__lib_files[];
extern const uint32_t ic__lib_count;
uint32_t ic__heap_lib_base(void);
uint32_t ic__heap_lib_room(void);
void ic__heap_lib_set(uint32_t n);
#ifdef IC_CODE_HEAP
uint32_t ic__heap_lib_take(void);
#endif
static uint32_t lib_loaded, lib_stop;      /* the library in heap_a (its number), its stop function */
static uint32_t lib_bytes;                 /* what the library takes at heap_a's head */
/* the module's parts: its room after the library in heap_a, the module's
 * id (header 0x0C) a part must name, what the module may do; the part in the room */
#if defined(IC_ICM4) && defined(IC_PARTS)
static uint32_t part_base, part_room, mod_owner, mod_perms, mod_far_delta;
static volatile uint32_t part_n, part_stop;
static const uint32_t *volatile part_fn;
static char part_name[13];
static volatile uint32_t file_lock;        /* read_file's buffers: the loader's thread or a module's */
#endif
#ifdef IC_ICM4
#define MAX_LIB_EXPORTS 64u
static const uint32_t *lib_fn;             /* the library's export table (in heap_a), lib_n entries */
static uint32_t lib_n;
#endif
#define GRACE_MS 5000u                    /* threads return by themselves */
#ifndef IC_SD_ROOT
#define IC_SD_ROOT "C:\\IC-705\\"             /* the radio's folder (profile [sdk] sd_root) */
#endif

extern void *volatile ic__hook_slots[];
extern const uint8_t ic__loader_key[32];  /* the user's signing key (split.py, work/keys/module.key) */
extern const uint32_t ic__loader_abi[2];  /* this resident part's ABI words (split.py) */
extern char __module_base[];               /* resident.ld: after the resident part, 256-byte aligned */
#define IC_LOADER_BASE ((uint32_t)__module_base)
extern volatile uint32_t ic__module_stopping;
void ic__module_begin(void);
void ic__module_end(void);
uint32_t ic__module_threads(void);
uint32_t ic__slots_busy(void);                /* split.py: a call still inside a hook function */
static uint32_t area_locked;              /* a hook never came out: the module area is not written again */
int ic__overlay_ready(void);
int ic__file_open_sdk(const char *path);     /* runtime.c: the loader's own file slot */
void ic__text_reserve(void);                  /* text.c: its work surface, before any module's memory */

/* what the loader is doing, on the screen (launcher.c) */
void ic__launcher_banner(const char *what, const char *name, const char *detail, const char *extra);
void ic__launcher_banner_off(void);
volatile uint32_t ic__loader_busy;        /* a choice is being carried out: the list does not open */

volatile int32_t ic__loader_state;        /* 0 not yet, 1 running, 2 loaded, < 0 refused (reason) */
static uint32_t started;

/* the launcher's list (launcher.c) */
/* extra rows behind the card's modules, placed at listing time in this order: LOADER SETUP
 * (core/src/loader_write.c), then FW UPDATE (core/src/fw_update.c). */
#ifdef IC_LOADER_SETUP
#define IC__LS_ROWS 1u
void ic__lw_choose(void);
void ic__lw_tick(void);
#ifdef IC_FW_UPDATE
extern volatile uint32_t ic__lw_may, ic__lw_settled;   /* core/src/loader_write.c: it is put in by itself, before any app */
#endif
#else
#define IC__LS_ROWS 0u
#endif
#ifdef IC_FW_UPDATE
#define IC__FU_ROWS 1u
void ic__fu_choose(void);
void ic__fu_tick(void);
extern volatile uint32_t ic__fu_saving;           /* fw_update.c: 1 from the backup to the restart */
/* Before an app is read in, fu_out asks ui.tick, which alone calls the updater, to stop doing so once its screens are
 * closed and its worker has ended; then the memory it took goes back. IC_FU_IN_AREA: its code is in the module area
 * (split.py) until the first app is read in over it, and it is not called again; IC_FU_FROM_CARD: it is read back from
 * the card when it is chosen (fu_back). In the other build (the IC-7300) it is
 * resident, and is there again when the app is in (it says so) or was taken out. */
int ic__fu_in_use(void);
void ic__fu_heap(int in);
void ic__fu_forget(void);
#ifdef IC_FU_FROM_CARD
void ic__fu_gone(const char *row, int file);     /* core/src/fw_gone.c */
#elif defined(IC_FU_IN_AREA)
void ic__fu_gone(void);
#endif
static volatile uint32_t fu_out_now;             /* 0 its code is there, 1 asked to go, 2 gone */
static void fu_out(void)
{
    if (fu_out_now)
        return;
    fu_out_now = 1;
    while (fu_out_now != 2u)
        ic_sleep_ms(20);
    ic__fu_heap(0);
#ifndef IC_FU_IN_AREA
    ic__fu_forget();
#endif
}
#else
#define IC__FU_ROWS 0u
#endif
#define IC__EXTRA_ROWS (IC__LS_ROWS + IC__FU_ROWS)
#if IC__EXTRA_ROWS && !defined(IC_FU_IN_AREA)
struct ic__launch ic__sd_launch[MAX_MODS + IC__EXTRA_ROWS] = {
#ifdef IC_LOADER_SETUP
    {"LOADER SETUP", 0xFFFFFFFFu, 0},
#endif
#ifdef IC_FW_UPDATE
    {"FW UPDATE", 0xFFFFFFFFu, 0},
#endif
};
#else
struct ic__launch ic__sd_launch[MAX_MODS + IC__EXTRA_ROWS];     /* IC_FU_IN_AREA: the extra rows from ic__loader_tick */
#endif
volatile uint32_t ic__sd_count;
volatile int32_t ic__sd_loaded = -1;
char ic__sd_file[MAX_MODS][13];          /* the files (a test may rename one) */
char ic__sd_name[MAX_MODS][24];           /* the names shown (a test may write some) */
static uint32_t sd_order[MAX_MODS];
static volatile int32_t chosen = -1;      /* asked by the launcher (ui.tick) */
static void (*volatile call_now)(void);   /* run by ui.tick for the loader thread */
static uint32_t in_ram_entry, in_ram_stop;

static uint32_t crc32(uint32_t c, const uint8_t *p, uint32_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the new code must be fetched from memory, not from stale caches (ARMv7-A:
 * clean the data cache to the point of unification, then invalidate the
 * instruction cache and the branch predictor) */
static void sync_caches(uint32_t a, uint32_t end)
{
    for (a &= ~31u; a < end; a += 32u)
        __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" :: "r"(a) : "memory");   /* DCCMVAU */
    __asm__ volatile("dsb" ::: "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0" :: "r"(0) : "memory");        /* ICIALLU */
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 6" :: "r"(0) : "memory");        /* BPIALL */
    __asm__ volatile("dsb" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
}

static uint32_t reading_part;              /* ic_part_load: a part refused is not the loader's state */
static int32_t fail(int32_t why, const char *what)
{
    ic_log(what);
    if (reading_part)
        return why;                            /* ic_part_load logs "loader.part_refused" */
    ic_log_u32("loader.refused", (uint32_t)-why);
    ic__loader_state = why;
    return why;
}

static int in_image(uint32_t fn, uint32_t base, uint32_t image)
{
    return (fn & ~1u) >= base && (fn & ~1u) < base + image;
}

#ifdef IC_ICM4
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* a Thumb MOVW / MOVT's 16-bit value (imm4:i:imm3:imm8 over its two halfwords) */
static uint32_t thm_imm16(const uint8_t *p)
{
    uint32_t hw1 = (uint32_t)p[0] | (uint32_t)p[1] << 8, hw2 = (uint32_t)p[2] | (uint32_t)p[3] << 8;
    return (hw1 & 0xFu) << 12 | ((hw1 >> 10) & 1u) << 11 | ((hw2 >> 12) & 7u) << 8 | (hw2 & 0xFFu);
}

static void thm_set_imm16(uint8_t *p, uint32_t v)
{
    uint32_t hw1 = (uint32_t)p[0] | (uint32_t)p[1] << 8, hw2 = (uint32_t)p[2] | (uint32_t)p[3] << 8;
    hw1 = (hw1 & ~0x040Fu) | ((v >> 12) & 0xFu) | ((v >> 11) & 1u) << 10;
    hw2 = (hw2 & ~0x70FFu) | ((v >> 8) & 7u) << 12 | (v & 0xFFu);
    p[0] = (uint8_t)hw1; p[1] = (uint8_t)(hw1 >> 8); p[2] = (uint8_t)hw2; p[3] = (uint8_t)(hw2 >> 8);
}

/* [permissions] optional: an import (bit 29 of its number) or a hook
 * (bit 16 of its entry) used only where this radio has it. Elsewhere the hook is not joined and
 * the function is this one: it does nothing and returns -1; data reads as zeros */
#define HOOK_OPTIONAL 0x10000u
static int absent_function(void)
{
    return -1;
}
static const uint32_t absent_data[8];

/* the map from a hook's number to this resident part's table; IC_LOADER_NHOOKS if none */
static uint32_t hook_slot(uint32_t id)
{
    uint32_t i = id < IC_NHOOK_IDS ? ic__hook_map[id] : 0xFFu;
    return i < IC_LOADER_NHOOKS ? i : IC_LOADER_NHOOKS;
}
#endif

/* "C:\IC-705\MODS\" + name */
static const char *mods_path(const char *name)
{
#ifdef IC_SD_ROOT_LEN
    /* another radio's folder (profile [sdk] sd_root; split.py gives its length) */
    static char path[IC_SD_ROOT_LEN + 22u] = IC_SD_ROOT "MODS\\";
    int i = 0;
    for (; name[i] && i < 12; i++)
        path[IC_SD_ROOT_LEN + 5u + i] = name[i];
    path[IC_SD_ROOT_LEN + 5u + i] = 0;
#else
    static char path[32] = "C:\\IC-705\\MODS\\";
    int i = 0;
    for (; name[i] && i < 12; i++)
        path[15 + i] = name[i];
    path[15 + i] = 0;
#endif
    return path;
}

/* One module file checked whole. install 0: read through a small buffer
 * (the module in RAM is not touched: the list at power-on, and the check
 * before another module is taken out); install 1: read into the module
 * area, then its variables zeroed, the caches made to see it and the hook
 * table filled. */
static uint8_t scratch[512];
static void call_in_tick(uint32_t fn);
static void lib_out(void);
#if defined(IC_ICM4) && defined(IC_PARTS)
static void part_out(void);
#endif
static int32_t read_file(const char *name, uint8_t *head, int install, int lib);
static int32_t read_module(const char *name, uint8_t *head, int install)
{
    return read_file(name, head, install, 0);
}

/* lib: 1 a library file (PERM_LIB), checked against the head of heap_a instead of the module area;
 * 2 a part of the module in RAM (PERM_PART), into its room. One reader at a time: the loader's thread
 * and a module's thread (ic_part_load) share the buffers below. */
#if defined(IC_ICM4) && defined(IC_PARTS)
static int32_t read_file_one(const char *name, uint8_t *head, int install, int lib);
static int32_t read_file(const char *name, uint8_t *head, int install, int lib)
{
    while (__atomic_exchange_n(&file_lock, 1u, __ATOMIC_ACQUIRE))
        ic_sleep_ms(5);
    int32_t r = read_file_one(name, head, install, lib);
    __atomic_store_n(&file_lock, 0u, __ATOMIC_RELEASE);
    return r;
}

static int32_t read_file_one(const char *name, uint8_t *head, int install, int lib)
#else
#define PARTS_OFF 1                                /* no parts in this build: lib is 0 or 1 */
static int32_t read_file(const char *name, uint8_t *head, int install, int lib)
#endif
{
    const char *path = mods_path(name);
    ic_log(path);
    /* tried again for a second: a module still running may be using the card
     * (GEOLOC's query) when the next one is checked */
    int f = ic__file_open_sdk(path);
    for (int k = 0; f < 0 && k < 10; k++) {
        ic_sleep_ms(100);
        f = ic__file_open_sdk(path);
    }
    if (f < 0) {
        ic_log_u32("loader.open", (uint32_t)-f);
        return fail(f == -101 ? -19 : -4, f == -101 ? "loader.no_file_slot" : "loader.no_file");
    }
    if (ic_file_read(f, head, HEAD) != (int)HEAD) {
        ic_file_close(f);
        return fail(-5, "loader.short_header");
    }
    uint32_t base = rd32(head + 24), image = rd32(head + 28), bss = rd32(head + 32);
    uint32_t hooks_off = rd32(head + 36), nhooks = rd32(head + 40), perms = rd32(head + 44);
    uint32_t far = rd32(head + 0x7C);                      /* [resources] variables = "heap" (split.py) */
    int32_t why = 0;
    const char *what = 0;
#ifdef IC_ICM4
    uint32_t link = base, nimports = rd32(head + 0x10), nrelocs = rd32(head + 0x14);
    uint32_t far_link = rd32(head + 0x80);
    uint32_t lib_exp = rd32(head + 0x84), lib_nexp = rd32(head + 0x88);   /* a library's export table */
    /* the module goes to the module area, a library to the head of heap_a, a part to its module's
     * room, wherever it was linked */
#ifdef IC_CODE_HEAP
    if (install && lib == 1 && !ic__heap_lib_take()) {     /* no room lent for code (runtime.c) */
        ic_file_close(f);
        return fail(-9, "loader.no_code_room");
    }
#endif
#ifdef PARTS_OFF
    base = lib ? ic__heap_lib_base() : IC_LOADER_BASE;
    uint32_t room = lib ? ic__heap_lib_room() : IC_LOADER_END - base;
#else
    base = lib == 1 ? ic__heap_lib_base() : lib == 2 ? part_base : IC_LOADER_BASE;
    uint32_t room = lib == 1 ? ic__heap_lib_room() : lib == 2 ? part_room : IC_LOADER_END - base;
#endif
    if (rd32(head) != MAGIC || rd32(head + 4) != FORMAT)
        why = -6, what = "loader.not_a_module";
    else if (!(rd32(head + 8) & IC_MODEL_BIT))
        why = -22, what = "loader.other_radio";
    else if (!!(perms & PERM_LIB) != (lib == 1) || !!(perms & PERM_PART) != (lib == 2)
             || (lib == 1 && (LIB_OF(perms) || far)) || (!lib && (lib_exp || lib_nexp)))
        why = -6, what = "loader.not_a_module";
#ifndef PARTS_OFF
    else if (lib == 2 && (!mod_owner || rd32(head + 12) != mod_owner || far || nhooks
                          || LIB_OF(perms) != LIB_OF(mod_perms) || ((perms & 1u) && !(mod_perms & 1u))))
        why = -24, what = "loader.not_its_part";       /* another module's, or asks for more than its module */
#endif
    else if (image > room || bss > room - image || (link & 3u))
        why = -9, what = "loader.does_not_fit";
    else if (!lib && LIB_OF(perms) > ic__lib_count)
        why = -20, what = "loader.no_library";
    else if (nimports > MAX_IMPORTS || nrelocs > image / 4u || lib_nexp > MAX_LIB_EXPORTS
             || (lib_nexp && (lib_exp < link || (lib_exp & 3u) || lib_exp - link > image - 4u * lib_nexp
                              || image < 4u * lib_nexp)))
        why = -10, what = "loader.bad_layout";
#else
    if (rd32(head) != MAGIC || rd32(head + 4) != FORMAT)
        why = -6, what = "loader.not_a_module";
    else if (rd32(head + 8) != IC_LOADER_PROFILE0 || rd32(head + 12) != IC_LOADER_PROFILE1)
        why = -7, what = "loader.other_firmware";
    else if (rd32(head + 16) != ic__loader_abi[0] || rd32(head + 20) != ic__loader_abi[1])
        why = -8, what = "loader.other_resident";
    else if (!!(perms & PERM_LIB) != !!lib || (lib && (LIB_OF(perms) || far)))
        why = -6, what = "loader.not_a_module";
    else if (!lib && (base != IC_LOADER_BASE || image > IC_LOADER_END - base || bss > IC_LOADER_END - base - image))
        why = -9, what = "loader.does_not_fit";
    else if (lib && (base != ic__heap_lib_base() || image > ic__heap_lib_room() || bss > ic__heap_lib_room() - image))
        why = -9, what = "loader.does_not_fit";
    else if (!lib && LIB_OF(perms) > ic__lib_count)
        why = -20, what = "loader.no_library";
#endif
    else if (far && ((far & 7u) || !ic__heap_far_ok(far, install || ic__sd_loaded < 0)))
        why = -9, what = "loader.does_not_fit";
    else if (hooks_off != HEAD + image || nhooks > MAX_HOOKS)
        why = -10, what = "loader.bad_layout";
    else if (perms & PERM_TX_RANGE)
        why = -11, what = "loader.tx_range";
    if (why) {
        ic_file_close(f);
        return fail(why, what);
    }
    /* the signature: HMAC-SHA256 of the file with its 32 signature bytes as 0,
     * computed while the file is read */
    static struct ic_hmac mac;
    uint8_t sig[32];
    for (int i = 0; i < 32; i++) {
        sig[i] = head[0x40 + i];
        head[0x40 + i] = 0;
    }
    ic_hmac_init(&mac, ic__loader_key, 32u);
    ic_sha256_update(&mac.inner, head, HEAD);
    for (int i = 0; i < 32; i++)
        head[0x40 + i] = sig[i];
    uint32_t crc = crc32(0, head + 0x60, HEAD - 0x60);    /* the CRC covers 0x60..: the signature is not in it */
    uint8_t *dst = (uint8_t *)base;
    uint32_t step = install ? 4096u : sizeof scratch;
    for (uint32_t done = 0; done < image; ) {
        uint32_t want = image - done < step ? image - done : step;
        uint8_t *at = install ? dst + done : scratch;
        int got = ic_file_read(f, at, want);
        if (got <= 0) {
            ic_file_close(f);
            return fail(-12, "loader.short_image");
        }
        crc = crc32(crc, at, (uint32_t)got);
        ic_sha256_update(&mac.inner, at, (uint32_t)got);
        done += (uint32_t)got;
    }
    static uint8_t ent[MAX_HOOKS * 8u];
    if (nhooks && ic_file_read(f, ent, nhooks * 8u) != (int)(nhooks * 8u)) {
        ic_file_close(f);
        return fail(-13, "loader.short_hooks");
    }
#ifndef IC_ICM4
    ic_file_close(f);
    crc = crc32(crc, ent, nhooks * 8u);
    if (crc != rd32(head + 52))
        return fail(-14, "loader.crc");
    ic_sha256_update(&mac.inner, ent, nhooks * 8u);
#else
    crc = crc32(crc, ent, nhooks * 8u);
    ic_sha256_update(&mac.inner, ent, nhooks * 8u);
    /* the imports [offset, number | 0x80000000 = add to the word there] and the relocations
     * [offset << 2 | 0 = into the module, 1 = into its variables at the top of heap_a], read
     * through the scratch buffer; with install, applied to the image just read */
    uint32_t delta = base - link;
    uint32_t far_delta = far ? IC_HEAP_A_END - far - far_link : 0;
    int32_t bad = 0;
    uint32_t movt_at = 0, movt_d = 0;                      /* a MOVT waiting for its low half (offset + 1) */
    for (uint32_t done = 0, n = nimports * 8u + nrelocs * 4u; done < n; ) {
        uint32_t want = n - done < sizeof scratch ? n - done : sizeof scratch;
        if (ic_file_read(f, scratch, want) != (int)want) {
            ic_file_close(f);
            return fail(-13, "loader.short_hooks");
        }
        crc = crc32(crc, scratch, want);
        ic_sha256_update(&mac.inner, scratch, want);
        for (uint32_t k = 0; k < want; ) {                 /* the imports first (8 bytes), then 4 */
            uint32_t at = done + k;
            if (at < nimports * 8u) {
                uint32_t off = rd32(scratch + k), id = rd32(scratch + k + 4u), add = id >> 31;
                uint32_t from_lib = (id >> 30) & 1u;       /* a function of the module's library */
                uint32_t optional = (id >> 29) & 1u;       /* [permissions] optional: used where there is one */
                id &= 0x1FFFFFFFu;
                uint32_t v = from_lib ? (id < lib_n ? lib_fn[id] : 0) : (id < IC_NEXPORTS ? ic__exports[id] : 0);
                if (!v && optional && !from_lib)           /* not on this radio: returns -1 / reads zeros */
                    v = add ? (uint32_t)absent_data : (uint32_t)absent_function;
                if (off > image - 4u || image < 4u || (from_lib && (lib == 1 || add)))
                    bad = bad ? bad : -10;
                else if (from_lib && !install)
                    ;                                      /* checked when it is put in, after its library */
                else if (!v)
                    bad = bad ? bad : -23;
                else if (install)
                    wr32(dst + off, add ? rd32(dst + off) + v : v);
                k += 8u;
            } else if (movt_at) {                          /* the low half of a MOVT's address */
                if (install) {
                    uint32_t v = (thm_imm16(dst + movt_at - 1u) << 16 | (rd32(scratch + k) & 0xFFFFu)) + movt_d;
                    thm_set_imm16(dst + movt_at - 1u, v >> 16);
                }
                movt_at = 0;
                k += 4u;
            } else {
                uint32_t e = rd32(scratch + k), off = e >> 4, kind = e & 15u;
                /* kind | 8: a part's word into its module (| 1: the module's variables at the top of heap_a) */
#ifdef PARTS_OFF
                uint32_t owner = 0, d = (kind & 1u) ? far_delta : delta;
#else
                uint32_t owner = kind & 8u;
                uint32_t d = owner ? ((kind & 1u) ? mod_far_delta : ic__mod_delta) : (kind & 1u) ? far_delta : delta;
                kind &= 7u;
#endif
                if (off > image - 4u || image < 4u || kind > 5u || (owner && lib != 2)
                    || ((kind & 1u) && !owner && !far))
                    bad = bad ? bad : -10;
                else if (kind >= 4u)
                    movt_at = off + 1u, movt_d = d;        /* applied with the next word */
                else if (install && kind >= 2u)
                    thm_set_imm16(dst + off, (thm_imm16(dst + off) + d) & 0xFFFFu);
                else if (install)
                    wr32(dst + off, rd32(dst + off) + d);
                k += 4u;
            }
        }
        done += want;
    }
    ic_file_close(f);
    if (movt_at)
        bad = bad ? bad : -10;                             /* the list ended inside a MOVT's entry */
    if (crc != rd32(head + 52))
        return fail(-14, "loader.crc");
#endif
    uint8_t want[32];
    ic_hmac_final(&mac, want);
    uint32_t diff = 0;                                     /* every byte compared, whatever differs */
    for (int i = 0; i < 32; i++)
        diff |= (uint32_t)(want[i] ^ sig[i]);
    if (diff)
        return fail(-16, "loader.signature");
    uint32_t entry = rd32(head + 0x30), stop = rd32(head + 0x38);
#ifdef IC_ICM4
    if (bad == -23)
        return fail(-23, "loader.missing_function");      /* uses an SDK function this radio lacks */
    if (bad)
        return fail(bad, "loader.bad_layout");
    if ((entry && !in_image(entry, link, image)) || (stop && !in_image(stop, link, image)))
        return fail(-15, "loader.bad_hook");
    for (uint32_t i = 0; i < nhooks; i++) {                /* every entry must point into the image */
        uint32_t hook = rd32(ent + 8u * i) & 0xFFFFu, fn = rd32(ent + 8u * i + 4u);
        if (!in_image(fn, link, image))
            return fail(-15, "loader.bad_hook");
        if (hook_slot(hook) >= IC_LOADER_NHOOKS && !(rd32(ent + 8u * i) & HOOK_OPTIONAL))
            return fail(-21, "loader.missing_hook");       /* a hook this radio lacks */
    }
    if (entry)
        entry += delta;
    if (stop)
        stop += delta;
#else
    if ((entry && !in_image(entry, base, image)) || (stop && !in_image(stop, base, image)))
        return fail(-15, "loader.bad_hook");
    for (uint32_t i = 0; i < nhooks; i++) {                /* every entry must point into the image */
        uint32_t hook = rd32(ent + 8u * i) & 0xFFFFu, fn = rd32(ent + 8u * i + 4u);
        if (hook >= IC_LOADER_NHOOKS || !in_image(fn, base, image))
            return fail(-15, "loader.bad_hook");
    }
#endif
    if (!install)
        return 0;
    for (uint32_t i = 0; i < bss; i++)
        dst[image + i] = 0;
    sync_caches(base, base + image + bss);
#ifndef PARTS_OFF
    if (lib == 2) {                                        /* a part: its export table, its stop */
        part_stop = stop;
        part_n = lib_nexp;
        __asm__ volatile("dmb" ::: "memory");
        part_fn = lib_nexp ? (const uint32_t *)(lib_exp + delta) : 0;
        ic_log_u32("loader.part", image + bss);
        return 0;
    }
#endif
    if (lib) {                                             /* heap_a's head: ic_alloc starts after it */
        lib_bytes = (image + bss + 7u) & ~7u;          /* as heap_lib keeps it (runtime.c) */
        ic__heap_lib_set(lib_bytes);
        lib_stop = stop;
#ifdef IC_ICM4
        lib_fn = lib_nexp ? (const uint32_t *)(lib_exp + delta) : 0;   /* moved with the library */
        lib_n = lib_nexp;
        for (uint32_t i = 0; i < nhooks; i++) {
            uint32_t k = hook_slot(rd32(ent + 8u * i) & 0xFFFFu);
            if (k < IC_LOADER_NHOOKS)                      /* an optional hook this radio lacks: not joined */
                ic__lib_slots[k] = (void *)(rd32(ent + 8u * i + 4u) + delta);
        }
#else
        for (uint32_t i = 0; i < nhooks; i++)
            ic__lib_slots[rd32(ent + 8u * i) & 0xFFFFu] = (void *)rd32(ent + 8u * i + 4u);
#endif
        __asm__ volatile("dmb" ::: "memory");
        call_in_tick(entry);                               /* its init, in ui.tick */
        ic_log_u32("loader.library", image + bss);
        return 0;
    }
#ifndef PARTS_OFF
    /* its parts' room, after the library (header 0x8C); ic_alloc's heap_a starts after it */
    uint32_t want_room = (rd32(head + 0x8C) + 63u) & ~63u;
    uint32_t room_at = want_room ? (lib_bytes + 63u) & ~63u : lib_bytes;   /* the room 64-byte aligned */
    if (want_room && room_at + want_room > ic__heap_lib_room())
        return fail(-9, "loader.no_part_room");
#ifdef IC_CODE_HEAP
    if (want_room && !ic__heap_lib_take())
        return fail(-9, "loader.no_code_room");
#endif
    part_base = ic__heap_lib_base() + room_at;
    part_room = want_room;
    ic__heap_lib_set(room_at + want_room);
    mod_owner = want_room ? rd32(head + 12) : 0;
    mod_perms = perms;
    mod_far_delta = far_delta;
    part_fn = 0;
    part_n = part_stop = 0;
#endif
    ic__heap_far_set(far);                                 /* zeroed; ic_alloc's heap_a ends below them */
    ic__module_begin();                                    /* threads started from now on are the module's */
    in_ram_entry = entry;
    in_ram_stop = stop;
#ifdef IC_ICM4
    ic__mod_base = base;
    ic__mod_delta = delta;
    for (uint32_t i = 0; i < nhooks; i++) {
        uint32_t k = hook_slot(rd32(ent + 8u * i) & 0xFFFFu);
        if (k < IC_LOADER_NHOOKS)                          /* an optional hook this radio lacks: not joined */
            ic__hook_slots[k] = (void *)(rd32(ent + 8u * i + 4u) + delta);
    }
#else
    for (uint32_t i = 0; i < nhooks; i++)
        ic__hook_slots[rd32(ent + 8u * i) & 0xFFFFu] = (void *)rd32(ent + 8u * i + 4u);
#endif
    __asm__ volatile("dmb" ::: "memory");
    ic_log_u32("loader.loaded", image + bss);
    ic__loader_state = 2;
    return 0;
}

/* a function of the module's, run by ui.tick (task context, as hooks are) */
static void call_in_tick(uint32_t fn)
{
    if (!fn)
        return;
    call_now = (void (*)(void))fn;
    for (int i = 0; i < 200 && call_now; i++)              /* up to 2 s */
        ic_sleep_ms(10);
    call_now = 0;
}

static int wait_threads(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 50u) {
        if (!ic__module_threads())
            return 1;
        ic_sleep_ms(50);
    }
    return !ic__module_threads();
}

/* the module in RAM out; 0 if it could not be */
static int take_out(void)
{
    if (ic__sd_loaded < 0)
        return 1;
    const char *name = ic__sd_name[ic__sd_loaded];
    ic__launcher_banner("STOPPING", name, "ASKED TO STOP", 0);
    ic__module_stopping = 1;
    call_in_tick(in_ram_stop);
    call_in_tick(lib_stop);                                /* its library's stop, after the module's */
    if (!wait_threads(GRACE_MS)) {
        ic_log("loader.ending_threads");
        ic__launcher_banner("STOPPING", name, "ENDING ITS THREADS", 0);
        ic__module_stopping = 2;                           /* ended at their next ic_sleep_ms, no file being written */
        if (!wait_threads(GRACE_MS)) {
            ic_log("loader.ending_writers");
            ic__launcher_banner("STOPPING", name, "CLOSING ITS FILES", 0);
            ic__module_stopping = 3;                       /* also with a file open for writing */
            if (!wait_threads(GRACE_MS)) {
                ic__module_stopping = 1;
                ic_log("loader.stop_timeout");             /* left in RAM, stopped: safer than overwriting */
                return 0;
            }
        }
    }
    for (uint32_t i = 0; i < IC_LOADER_NHOOKS; i++)
        ic__hook_slots[i] = ic__lib_slots[i] = 0;
    __asm__ volatile("dmb" ::: "memory");
    /* a call that took a function from the table before it was emptied may
     * still be inside the module (an interrupt, or a task preempted there):
     * the slot functions count calls in and out; wait until they match */
    int quiet = 0;
    for (int i = 0; i < 200 && !quiet; i++) {             /* up to 2 s */
        ic_sleep_ms(10);
        quiet = !ic__slots_busy();
    }
    if (!quiet || ic__module_threads()) {                  /* or a hook started a thread after the waits above */
        area_locked = 1;
        in_ram_entry = in_ram_stop = 0;                    /* its hooks are out: nothing of it is called again */
        ic_log("loader.hook_busy");                        /* never written over while code may run there */
        return 0;
    }
#ifndef PARTS_OFF
    part_out();
    mod_owner = 0;
    part_room = 0;
#endif
    ic__module_end();
    lib_out();                                             /* after the module's heap is given back */
    in_ram_entry = in_ram_stop = 0;
    ic__sd_loaded = -1;
    ic__loader_state = 0;
    ic_log("loader.taken_out");
    return 1;
}

static int read_line_file(const char *path, char *buf, int size)
{
    int f = ic__file_open_sdk(path);
    if (f < 0)
        return -1;
    int n = ic_file_read(f, buf, (uint32_t)size - 1u);
    ic_file_close(f);
    if (n < 0)
        n = 0;
    buf[n] = 0;
    return n;
}

/* the next name in a list (one per line); 0 at the end */
static const char *next_name(char **p, char *name)
{
    char *s = *p;
    for (;;) {
        while (*s == '\r' || *s == '\n' || *s == ' ' || *s == '\t')
            s++;
        if (!*s)
            return 0;
        int len = 0, bad = 0;
        while (s[len] && s[len] != '\r' && s[len] != '\n') {
            char c = s[len];
            if (c == '\\' || c == '/' || c == ':' || c <= ' ' || c > '~')
                bad = 1;
            len++;
        }
        char *line = s;
        s += len;
        if (bad || len > 12)
            continue;
        for (int i = 0; i < len; i++)
            name[i] = line[i];
        name[len] = 0;
        *p = s;
        return name;
    }
}

/* tries: how often LIST.TXT is asked for, 0.5 s apart. 0 if it could not be read */
#if IC__EXTRA_ROWS
static void extra_rows(uint32_t count)
{
#ifdef IC_LOADER_SETUP
    ic__sd_launch[count] = (struct ic__launch){"LOADER SETUP", 0xFFFFFFFFu, 0};
#endif
#ifdef IC_FW_UPDATE
    ic__sd_launch[count + IC__LS_ROWS] = (struct ic__launch){"FW UPDATE", 0xFFFFFFFFu, 0};
#endif
}
#endif

static int make_list(int tries)
{
    static char text[MAX_MODS * 14u + 64u];
    char name[13];
    uint8_t head[HEAD];
    int n = -1;
    for (int k = 0; k < tries && n < 0; k++) {
        n = read_line_file(IC_SD_ROOT "MODS\\LIST.TXT", text, sizeof text);
        if (n < 0 && k + 1 < tries)
#ifdef IC_FW_UPDATE
            do                                             /* the updater needs a second without a request (do_dat) */
                ic_sleep_ms(500);
            while (ic__fu_saving);
#else
            ic_sleep_ms(500);
#endif
    }
    if (n < 0) {
        if (tries > 1)
            ic_log("loader.no_list_txt");                  /* once, at power-on */
        return 0;
    }
    char *p = text;
    uint32_t count = 0;
    for (int i = 0; i < n; i++)
        if (!text[i])
            text[i] = '\n';                                /* a 0 byte would end the list early */
    if (n >= 3 && (uint8_t)text[0] == 0xEFu && (uint8_t)text[1] == 0xBBu && (uint8_t)text[2] == 0xBFu)
        p += 3;                                            /* a UTF-8 mark an editor put first: the first name is not lost */
    while (count < MAX_MODS && next_name(&p, name)) {
        if (read_module(name, head, 0))
            continue;                                      /* not listed: the reason is in the log */
        uint32_t k = count;
        uint32_t order = rd32(head + 0x3C);
        while (k > 0 && sd_order[k - 1] > order) {         /* by order, then as listed */
            for (int i = 0; i < 13; i++) ic__sd_file[k][i] = ic__sd_file[k - 1][i];
            for (int i = 0; i < 24; i++) ic__sd_name[k][i] = ic__sd_name[k - 1][i];
            sd_order[k] = sd_order[k - 1];
            ic__sd_launch[k].modes = ic__sd_launch[k - 1].modes;
            k--;
        }
        for (int i = 0; i < 13; i++) ic__sd_file[k][i] = name[i];
        for (int i = 0; i < 23; i++) ic__sd_name[k][i] = (char)head[0x60 + i];
        ic__sd_name[k][23] = 0;
        if (!ic__sd_name[k][0])
            ic__sd_name[k][0] = '?';
        sd_order[k] = order;
        ic__sd_launch[k].modes = rd32(head + 0x78);
        count++;
    }
    for (uint32_t i = 0; i < count; i++) {
        ic__sd_launch[i].name = ic__sd_name[i];
        ic__sd_launch[i].entry = 0;
    }
#if IC__EXTRA_ROWS
    extra_rows(count);
#endif
    __asm__ volatile("dmb" ::: "memory");
    ic__sd_count = count;
    ic_log_u32("loader.listed", count);
    return 1;
}

#ifndef PARTS_OFF
/* the part in the room taken out: its stop first (from the caller: a module's thread, or the loader's
 * after the module's stop); its functions answer 0 from then on */
static void part_out(void)
{
    uint32_t stop = part_stop;
    part_fn = 0;
    part_n = 0;
    part_stop = 0;
    part_name[0] = 0;
    __asm__ volatile("dmb" ::: "memory");
    if (stop)
        ((void (*)(void))stop)();
}
#endif

static void lib_out(void)
{
    for (uint32_t i = 0; i < IC_LOADER_NHOOKS; i++)
        ic__lib_slots[i] = 0;
    __asm__ volatile("dmb" ::: "memory");
    ic__heap_lib_set(0);
    lib_loaded = lib_stop = lib_bytes = 0;
#ifdef IC_ICM4
    lib_fn = 0;
    lib_n = 0;
#endif
}

/* the permission word of a module file (its header only) */
static uint32_t peek_perms(const char *name)
{
    uint8_t h[HEAD];
    int f = ic__file_open_sdk(mods_path(name));
    if (f < 0)
        return 0;
    int n = ic_file_read(f, h, HEAD);
    ic_file_close(f);
    return n == (int)HEAD ? rd32(h + 44) : 0u;
}

static int32_t put_in_app(uint32_t i)
{
    uint8_t head[HEAD];
    if (area_locked)
        return fail(-17, "loader.area_locked");
#ifdef IC_FW_UPDATE
    fu_out();
#endif
    uint32_t k = LIB_OF(peek_perms(ic__sd_file[i]));
    if (k) {                                               /* its library first, into heap_a */
        if (k > ic__lib_count || !ic__lib_files[k])
            return fail(-20, "loader.no_library");
        if (read_file(ic__lib_files[k], head, 1, 1)) {
            lib_out();
            ic_log("loader.no_library");
            return -1;
        }
        lib_loaded = k;
    }
    if (read_module(ic__sd_file[i], head, 1)) {
        if (lib_loaded)
            lib_out();
        return -1;
    }
    ic__sd_loaded = (int32_t)i;
    return 0;
}

static int32_t put_in(uint32_t i)
{
    int32_t r = put_in_app(i);
#if defined(IC_FW_UPDATE) && !defined(IC_FU_IN_AREA)
    fu_out_now = 0;                                        /* resident: it answers again, "in use" while the app is in */
#endif
    return r;
}

/* why a module was not loaded, in a few words for the screen */
static const char *reason(int32_t why)
{
    switch (why) {
    case -4: return "FILE NOT FOUND";
    case -5: case -12: case -13: return "FILE TOO SHORT";
    case -6: return "NOT A MODULE FILE";
    case -7: return "FOR OTHER FIRMWARE";
    case -8: return "FOR OTHER RESIDENT PART";
    case -9: return "TOO BIG";
    case -10: return "BAD LAYOUT";
    case -11: return "CHANGES THE TX RANGE";
    case -14: return "CRC ERROR";
    case -15: return "BAD HOOK";
    case -16: return "BAD SIGNATURE";
    case -17: return "MODULE AREA LOCKED";
    case -18: return "MODULE DID NOT STOP";
    case -19: return "NO FREE FILE SLOT";
#ifdef IC_ICM4
    case -20: return "NEEDS ITS LIBRARY";
    case -23: return "NEEDS A FUNCTION THIS RADIO LACKS";
    case -22: return "FOR ANOTHER RADIO";
    case -21: return "NEEDS A HOOK THIS RADIO LACKS";
#endif
    default: return "ERROR";
    }
}

static void failed_with(int32_t why, const char *name, const char *extra)
{
    ic_log_u32("loader.failed", (uint32_t)-why);
    ic__launcher_banner("CANNOT LOAD", name, reason(why), extra);
    ic_sleep_ms(extra ? 5000u : 3000u);                    /* long enough to be read */
}

static void failed(int32_t why, const char *name)
{
    failed_with(why, name, 0);
}

#ifdef IC_FU_FROM_CARD
/* The updater's code on the card (MODS\FWUPDATE.BIN, written by split.py): the very bytes this program has at the head
 * of the module area at power-on, known by their SHA-256, which split.py puts in here. install 0: only looked at,
 * through the small buffer; 1: read into its place. */
extern char __fu_end[];
const volatile uint8_t ic__fu_sum[32] = {0x5A};
static int fu_file(int install)
{
    static struct ic_sha256 s;
    uint8_t got[32];
    uint32_t n = (uint32_t)(__fu_end - __module_base), done = 0, diff = 0;
#ifndef PARTS_OFF
    while (__atomic_exchange_n(&file_lock, 1u, __ATOMIC_ACQUIRE))
        ic_sleep_ms(5);
#endif
    int f = ic__file_open_sdk(mods_path("FWUPDATE.BIN"));
    ic_sha256_init(&s);
    while (f >= 0 && done < n) {
        uint32_t want = install ? 4096u : sizeof scratch;
        uint8_t *at = install ? (uint8_t *)__module_base + done : scratch;
        int k = ic_file_read(f, at, want < n - done ? want : n - done);
        if (k <= 0)
            break;
        ic_sha256_update(&s, at, (uint32_t)k);
        done += (uint32_t)k;
    }
    if (f >= 0)
        ic_file_close(f);
#ifndef PARTS_OFF
    __atomic_store_n(&file_lock, 0u, __ATOMIC_RELEASE);
#endif
    ic_sha256_final(&s, got);
    for (int i = 0; i < 32; i++)
        diff |= (uint32_t)(got[i] ^ ic__fu_sum[i]);
    if (install)
        sync_caches((uint32_t)__module_base, (uint32_t)__fu_end);
    return done == n && !diff;
}

/* FW UPDATE or LOADER SETUP was chosen after an app was read in over the updater: its file is looked at first (if it is
 * not the right one the app goes on), then the app is taken out and the code read back. Until fu_out_now is 0, set last,
 * nothing calls it. */
static void fu_back(uint32_t i)
{
    int file = 0;
    if (area_locked || !(file = fu_file(0)) || !take_out() || !(file = fu_file(1))) {
        ic_log(file || area_locked ? "loader.updater_no_room" : "loader.updater_file");
        ic__fu_gone(ic__sd_launch[i].name, !file && !area_locked);
        return;
    }
    ic__launcher_banner_off();
    ic__fu_forget();                                       /* its memory went back in fu_out */
    ic__loader_busy = 0;
    fu_out_now = 0;
    if (i == ic__sd_count)
        ic__lw_choose();
    else
        ic__fu_choose();
}
#endif

/* the launcher chose entry i, not the one in RAM.
 * The file is checked whole first, through a small buffer: if it fails, the
 * module in RAM goes on as before. Then that one is taken out and the new
 * one read again into the module area (checked again: the card may have
 * changed). If that fails, the one taken out is read back (loaded, not
 * started). The screen says what is going on, and why when it fails. */
static void swap_to(uint32_t i)
{
    uint8_t head[HEAD];
    const char *name = ic__sd_name[i];
    int32_t was = ic__sd_loaded;
    ic__launcher_banner("LOADING", name, "CHECKING THE FILE", 0);
    if (area_locked) {
        failed(fail(-17, "loader.area_locked"), name);
    } else if (read_module(ic__sd_file[i], head, 0)) {
        failed(ic__loader_state, name);
    } else if (!take_out()) {
        failed(-18, name);
    } else {
        ic__launcher_banner("LOADING", name, "READING", 0);
        if (!put_in(i)) {
            ic__launcher_banner_off();
            return;
        }
        int32_t why = ic__loader_state;
        const char *now = "NO MODULE IN RAM";
        if (was >= 0 && !area_locked) {
            ic__launcher_banner("LOADING", ic__sd_name[was], "PUTTING IT BACK", 0);
            if (!put_in((uint32_t)was)) {
                ic_log("loader.put_back");
                now = "OLD ONE IN RAM, NOT STARTED";   /* say the state */
            }
        }
        failed_with(why, name, now);
    }
    ic__launcher_banner_off();
}

/* ACTIVE.TXT: one name of the list, loaded now (not started). Missing,
 * empty, unreadable, or naming a file that is not in the list (absent on
 * the card, or refused by the checks above): nothing is loaded, and the
 * log says which. At power-on (and, on a radio whose switch-off only sleeps,
 * at each switch-on: see power_tick) */
static void load_active(void)
{
    char text[40], name[13];
    int n_active = ic__sd_count ? read_line_file(IC_SD_ROOT "MODS\\ACTIVE.TXT", text, sizeof text) : -1;
    if (ic__sd_count && n_active < 0)
        ic_log("loader.no_active_txt");
    if (n_active >= 0) {
        char *p = text;
        for (int i = 0; i < n_active; i++)
            if (!text[i])
                text[i] = '?';                             /* a 0 byte would end the text early */
        if (!next_name(&p, name)) {
            ic_log("loader.active_empty");
        } else {
            uint32_t i = 0;
            while (i < ic__sd_count) {
                const char *a = ic__sd_file[i], *b = name;
                while (*a && (*a | 0x20) == (*b | 0x20))
                    a++, b++;
                if (!*a && !*b)
                    break;
                i++;
            }
            if (i < ic__sd_count) {
                if (!put_in(i))
                    ic_log_u32("loader.active", i);
            } else
                ic_log("loader.active_not_listed");
        }
    }
}

#ifdef IC_RADIO_POWER
/* The IC-7300's switch-off is a sleep: the program, and the module in RAM, go on at the
 * switch-on where they were (seen on a radio, 2026-12-21: an app that was running was still
 * running after the switch-on). The IC-705's switch-off is a real one, and
 * its switch-on starts with no module and ACTIVE.TXT's loaded. The same here: at the switch-off
 * the module is stopped and taken out; at the switch-on ACTIVE.TXT's is loaded (not started). */
static volatile uint32_t power_ask;               /* 1: switched off, take the module out; 2: on again */
static uint32_t power_was = 1u, power_ms;
#endif

static void loader(void *arg)
{
    (void)arg;
    ic__loader_state = 1;
    if (!ic__overlay_ready())
        ic_overlay_open(0, 272);                           /* the resident part's, for every module */
    ic__text_reserve();
#if defined(IC_LOADER_SETUP) && defined(IC_FW_UPDATE)
    ic__lw_may = 1;
    while (!ic__lw_settled && ic__overlay_ready())
        ic_sleep_ms(20);
    ic__lw_settled = 1;
#endif
    int listed = make_list(60);                            /* up to 30 s for the card */
    load_active();
    if (ic__loader_state == 1)
        ic__loader_state = 0;
    uint32_t idle = 0;
    for (;;) {
#ifdef IC_RADIO_POWER
        if (power_ask == 1u) {
            power_ask = 0;
            chosen = -1;                                   /* a choice made before the switch-off is dropped */
            if (ic__sd_loaded >= 0 || lib_loaded) {
                ic_log("loader.power_off");
                ic__loader_busy = 1;
                take_out();
                ic__loader_busy = 0;
                ic__launcher_banner_off();
            }
            while (*(volatile uint8_t *)IC_RADIO_POWER == IC_RADIO_POWER_OFF)
                ic_sleep_ms(50);                           /* asleep: the switch-on wakes this */
            if (ic__sd_loaded < 0 && !area_locked) {
                ic_log("loader.power_on");
                /* the radio finds its card again a while after the switch-on: ACTIVE.TXT asked for at once
                 * was "not there" (the IC-9700 in the emulator, 2026-12-25). The list was read before, so
                 * wait for it to open: up to 30 s, or until something else is asked */
                for (int k = 0; k < 60 && ic__sd_count && power_ask != 1u && chosen < 0; k++) {
                    int f = ic_file_open(IC_SD_ROOT "MODS\\LIST.TXT", 0);
                    if (f >= 0) {
                        ic_file_close(f);
                        break;
                    }
                    ic_sleep_ms(500);
                }
                if (power_ask != 1u && chosen < 0)
                    load_active();
            }
            continue;
        }
#endif
        int32_t i = chosen;
        if (i < 0) {
            /* no LIST.TXT at power-on (the card was out, seen on the radio
             * 2026-12-03): look again every 5 s until one has been read. A list
             * once read is never read again (a module in RAM keeps its place);
             * ACTIVE.TXT is for power-on only. */
            if (!listed && ++idle >= 100u) {
                idle = 0;
                listed = make_list(1);
                if (ic__loader_state < 0)
                    ic__loader_state = 0;                  /* a file refused while listing: nothing is in RAM */
            }
            ic_sleep_ms(50);
            continue;
        }
        chosen = -1;
        if (i != ic__sd_loaded) {
            ic__loader_busy = 1;
#ifdef IC_FU_IN_AREA
            if ((uint32_t)i >= ic__sd_count)
#ifdef IC_FU_FROM_CARD
                fu_back((uint32_t)i);                      /* the row FW UPDATE or LOADER SETUP: never ic__sd_loaded */
#else
                ic__fu_gone();                             /* the row FW UPDATE: never ic__sd_loaded */
#endif
            else
#endif
            swap_to((uint32_t)i);
            ic__loader_busy = 0;
            if (i != ic__sd_loaded)
                continue;
        }
        /* the module in RAM is started (again): if an earlier try to take it out
         * gave up ("loader.stop_timeout"), it is no longer "stopping" */
        ic__module_stopping = 0;
        call_in_tick(in_ram_entry);
    }
}

/* the launcher (ui.tick): entry i was chosen */
void ic__loader_choose(uint32_t i)
{
#ifdef IC_LOADER_SETUP
    if (i == ic__sd_count
#ifdef IC_FU_IN_AREA
        && fu_out_now != 2u                                /* its screens are the updater's */
#endif
        )
        ic__lw_choose();
#endif
#ifdef IC_FW_UPDATE
    if (i == ic__sd_count + IC__LS_ROWS
#ifdef IC_FU_IN_AREA
        && fu_out_now != 2u                                /* this runs in ui.tick, as what sets it */
#endif
        )
        ic__fu_choose();
#endif
#ifdef IC_FU_IN_AREA
    else if (IC__LS_ROWS == 0u || i != ic__sd_count || fu_out_now == 2u)   /* also FW UPDATE: the loader's thread reads it back, or says why it cannot */
#else
    if (i < ic__sd_count)
#endif
        chosen = (int32_t)i;
}

#ifndef PARTS_OFF
/* permission "parts": the module in RAM reads one of its parts into its
 * room, from its own thread (the card is read here, and waited for). The part in the room before is
 * taken out first, its stop called. The loader's state (the launcher's) is left as it was. */
int ic_part_load(const char *file)
{
    if (!file || !part_room || !mod_owner || ic__sd_loaded < 0 || ic__module_stopping)
        return -1;
    if (part_n) {
        const char *a = part_name, *b = file;
        while (*a && (*a | 0x20) == (*b | 0x20))
            a++, b++;
        if (!*a && !*b)
            return 0;                                      /* in already */
    }
    part_out();
    uint8_t head[HEAD];
    while (__atomic_exchange_n(&file_lock, 1u, __ATOMIC_ACQUIRE))
        ic_sleep_ms(5);
    reading_part = 1;
    int32_t r = read_file_one(file, head, 1, 2);
    reading_part = 0;
    __atomic_store_n(&file_lock, 0u, __ATOMIC_RELEASE);
    if (r) {
        part_out();                                        /* half read: nothing of it is called */
        ic_log_u32("loader.part_refused", (uint32_t)-r);
        return r;
    }
    uint32_t i = 0;
    for (; file[i] && i < sizeof part_name - 1u; i++)
        part_name[i] = file[i];
    part_name[i] = 0;
    return 0;
}

void ic_part_unload(void)
{
    part_out();
}

void *ic_part_fn(uint32_t n)
{
    const uint32_t *t = part_fn;
    return t && n < part_n ? (void *)t[n] : 0;
}
#endif

/* the resident part's ui.tick: start the loader once; run what it asks */
void ic__loader_tick(void)
{
    if (!started) {
        started = 1;
#ifdef IC_FU_IN_AREA
        extra_rows(0);                                     /* without a card too */
#endif
        ic_thread_start(loader, 0, 4096);
    }
    void (*f)(void) = call_now;
    if (f) {
        f();
        call_now = 0;
    }
#ifdef IC_LOADER_SETUP
    ic__lw_tick();
#endif
#ifdef IC_FW_UPDATE
    if (fu_out_now == 1u && !ic__fu_in_use())
        fu_out_now = 2;
    if (fu_out_now != 2u)
        ic__fu_tick();
#endif
#ifdef IC_RADIO_POWER
    /* the switch-off seen (the UI loop goes on about 0.5 s into it), or, if that was missed,
     * the switch-on: the millisecond counter stops while the radio is off, so a gap of 3 s
     * between two ui.ticks (every 20 ms or so) is a switch-off and on */
    uint32_t pw = *(volatile uint8_t *)IC_RADIO_POWER;
    uint32_t ms = *(volatile uint32_t *)IC_MS_COUNTER;
    if ((pw == IC_RADIO_POWER_OFF && power_was != IC_RADIO_POWER_OFF) || (power_ms && ms - power_ms >= 3000u))
        power_ask = 1u;
    power_was = pw;
    power_ms = ms ? ms : 1u;
#endif
}
#endif
