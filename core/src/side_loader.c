/* "Start the other side" in the loader itself: hold POWER at power-on (MIT, see core/LICENSE).
 *
 * The resident part's switch (core/src/side_switch.c) needs a program that runs. This one sits in the
 * second-stage loader, before any program is chosen, so it also leads out of the stock side and out of a
 * side that hangs while starting.
 *
 * It is never part of a normal build: tools/ic705mod/sideloader.py puts it into a DAT only when asked by
 * name. THE LOADER'S 64 KB HAVE NO SPARE COPY: a radio whose loader is damaged starts nothing.
 *
 * How it gets in: the stock loaders' 64 KB get bits cleared only, never set, so it can be put in without an
 * erase. The first stage ends with a jump through a word behind it; clearing one bit of that instruction
 * makes it take the next word, which was erased flash and now points to side_loader_stub(). The stub runs from
 * the flash, right after the first stage copied the second to RAM (0x20004000): it copies side_loader() behind
 * it (below the version mark at +0xF00), points the one call of "choose a side and unpack it" there, in the
 * RAM copy, and goes on to the second stage. A payload that is not complete is left alone: the stock start.
 * side_loader() then runs with the loader's caches and MMU table on, interrupts off.
 *
 *   POWER not down                          -> nothing is touched, the stock choice
 *   let go before SL_HOLD_MS                -> the stock choice
 *   held SL_HOLD_MS: the lamp blinks = let go now.
 *     let go before SL_MAX_MS               -> the mark is rewritten, the lamp is lit for a moment, the
 *                                              stock choice then takes the other side
 *     still down at SL_MAX_MS               -> nothing is written, the stock choice (a line that is stuck
 *                                              low must not switch, and wear the flash, at every start);
 *                                              for this one start the update below is allowed
 *   the other side's head is no program     -> no blinking, nothing is written
 *
 * As the switch is made after the key is up, the resident part's own long hold cannot see the same press.
 * The mark is what the stock update writes: erased = side A, the loader's own version mark = side B. The
 * erase comes first, so a power cut in between leaves side A chosen, or the mark as it was.
 *
 * A second thing (SL_GUARD): A PROGRAM THAT MAY REFUSE A MOD DOES NOT UPDATE THE FIRMWARE. Its update would overwrite
 * the other side, where the mod is, and no mod could be put back. Every program is looked through once it is unpacked:
 *   - a mod of this project's tools has its version text in it, "CFW 1.": it runs as it is;
 *   - in anything else the update is looked for by the shape of its loop over the 64 KB blocks, which is the same in
 *     every stock version seen (sl_shape, tools/ic705mod/sideloader.py shape()), and a few words IN RAM are changed.
 *     The loop goes on to the next block for the first one, as it does when nothing differs: the update keeps this
 *     loader;
 *   - and if it is newer than the last stock version known to take a mod (SL_TAKES, by the version number behind the
 *     program's text "Ver"), or has no such number: the function that does the whole update returns its own "file
 *     could not be read" at once, so nothing is erased or written, and the radio shows this project's text (SL_TEXT, Japanese; in English its own notice stays).
 *     Not after POWER was held for SL_MAX_MS: the way to repair the other side when it does not start any more;
 *   - no such loop, or two: the program runs as it is, and is NOT stopped.
 * The flash, the DAT and every check of the DAT stay as they are.
 *
 * Parameters (SL_*) come from tools/ic705mod/sideloader.py; no byte of the stock firmware is in here. */
#include <stdint.h>

#define R8(a)  (*(volatile uint8_t *)(a))
#define R16(a) (*(volatile uint16_t *)(a))
#define R32(a) (*(volatile uint32_t *)(a))

/* RZ/A1H hardware manual: ports (54), OSTM channel 1 (11), STBCR5 (55), SPIBSC channel 0 (17) */
#define P(n)    (0xFCFE3000u + 4u * (n))
#define PPR(n)  (0xFCFE3200u + 4u * (n))
#define PM(n)   (0xFCFE3300u + 4u * (n))
#define PMC(n)  (0xFCFE3400u + 4u * (n))
#define PIBC(n) (0xFCFE7000u + 4u * (n))
#define STBCR5  0xFCFE0428u
#define OSTM1   0xFCFEC400u                 /* +0 CMP, +4 CNT, +0x10 TE, +0x14 TS, +0x18 TT, +0x20 CTL */
#define SPIBSC  0x3FEFA000u                 /* +0 CMNCR, +8 SPBCR, +0xC DRCR, +0x20 SMCR, +0x24 SMCMR, +0x28 SMADR, +0x30 SMENR,
                                             * +0x38 SMRDR0, +0x40 SMWDR0, +0x48 CMNSR, +0x60 SMDMCR, +0x64 SMDRENR */
#define MS      (SL_P0_HZ / 1000u)

#define FLASH   0x18000000u
#define SIDE_MARK (FLASH + SL_MARK_AT)      /* the 16 bytes the loader compares */
#define OWN_MARK  (FLASH + 0x4F00u)         /* the loader's version mark */

typedef void (*fn)(void);

/* From the linker script: the payload in the flash, its place in RAM; and its sum, put in by the tool. */
extern const uint32_t sl_sum[], sl_sum_words[], sl_load[], sl_words[];
extern uint32_t sl_start[];
__attribute__((section(".stubdata"), used)) const uint32_t sl_tag[4] = { 0x4C534349u, 0x31u, 0xFFFFFFFFu, 0 };  /* "ICSL", 1, sum */

#ifdef SL_GUARD                             /* read from the flash, to save the RAM behind the second stage; in the sum */
#define FLASHDATA __attribute__((section(".flashdata"), used, aligned(4))) static const
FLASHDATA uint32_t sl_shape[] = { SL_SHAPE };   /* which bits of the nine words around the compare's call count: at - 6 .. at + 2 */
FLASHDATA uint8_t sl_text[] = { SL_TEXT };  /* Shift-JIS, five lines, each ends with 0 */
#endif

/* caches and MMU are off here, as for the first stage's own copy; the stack is the first stage's */
__attribute__((target("arm"), noinline, section(".stub.copy"), used)) static void copy(void)
{
    uint32_t n = (uint32_t)sl_words, sum = 0;
    for (uint32_t i = 0; i < (uint32_t)sl_sum_words; i++)
        sum = (sum << 1 | sum >> 31) ^ ((const volatile uint32_t *)sl_sum)[i];
    if (sum == *(const volatile uint32_t *)&sl_tag[2] && R32(SL_CALL) == SL_CALL_WAS) {
        for (uint32_t i = 0; i < n; i++)
            ((volatile uint32_t *)sl_start)[i] = sl_load[i];
        R32(SL_CALL) = SL_CALL_NEW;
        __asm__ volatile("dsb\n isb" ::: "memory");
    }
}

__attribute__((target("arm"), naked, section(".stub"), used)) void side_loader_stub(void)
{
    __asm__("bl copy\n ldr pc, =%c0\n .ltorg" :: "i"(SL_STAGE2));     /* the stack as the first stage had it */
}

static uint32_t now(void) { return R32(OSTM1 + 4u); }

__attribute__((noinline)) static int down(void) { return !(R16(PPR(SL_KEY_PORT)) >> SL_KEY_BIT & 1u); }

#ifdef SL_LAMP_PORT
static void lamp(int on)
{
    uint32_t v = R16(P(SL_LAMP_PORT)), b = 1u << SL_LAMP_BIT;
    R16(P(SL_LAMP_PORT)) = (uint16_t)(on ? v | b : v & ~b);
}

static int lamp_is(void) { return R16(P(SL_LAMP_PORT)) >> SL_LAMP_BIT & 1u; }
#else                                       /* no lamp on a pin of this CPU: only the time tells */
#define lamp(on) ((void)(on))
#define lamp_is() 0
#endif

/* one SPI transfer; `cr`: SMCR without the start bit */
static void spi(uint32_t enr, uint32_t cr)
{
    R32(SPIBSC + 0x30) = enr;
    R32(SPIBSC + 0x20) = cr | 1u;
    while (!(R32(SPIBSC + 0x48) & 1u))
        ;
}

static uint32_t status(void)
{
    R32(SPIBSC + 0x24) = 0x05u << 16;       /* read status */
    spi(0x4000, 0x100);                     /* the command, chip select kept */
    spi(0x8, 0x4);                          /* one byte in */
    return R32(SPIBSC + 0x38);
}

/* write enable, a command with an address, `n` words, and wait until the flash is done */
static void flash_op(uint32_t cmd, const uint32_t *w, uint32_t n)
{
    uint32_t t = now();
    do {
        R32(SPIBSC + 0x24) = 0x06u << 16;
        spi(0x4000, 0);
    } while (!(status() & 2u) && now() - t < 100u * MS);
    R32(SPIBSC + 0x24) = cmd << 16;
    R32(SPIBSC + 0x28) = SL_MARK_AT;
    spi(0x4700, n ? 0x100 : 0);
    while (n--) {
        R32(SPIBSC + 0x40) = *w++;
        spi(0xF, n ? 0x102 : 0x2);
    }
    t = now();
    while ((status() & 1u) && now() - t < SL_FLASH_MS * MS)
        ;
}

__attribute__((noinline)) static int same_mark(void)
{
    for (uint32_t i = 0; i < 16u; i += 4u)
        if (R32(SIDE_MARK + i) != R32(OWN_MARK + i))
            return 0;
    return 1;
}

/* the head of a side: a plausible length, and a stream whose first four bytes are plain (flag bits 1) and
 * make the instruction every ARM vector table of this kind starts with, LDR PC, [PC, #24] */
__attribute__((noinline)) static int is_program(uint32_t at)
{
    uint32_t len = R32(at + SL_HEAD - 4u);
    const volatile uint8_t *s = (const volatile uint8_t *)(at + SL_HEAD);
    return len >= 0x10000u && len <= SL_MAX_PROGRAM && (s[0] & 15u) == 15u
        && s[1] == 0x18 && s[2] == 0xF0 && s[3] == 0x9F && s[4] == 0xE5;
}

/* From here until the flash is mapped again nothing may be read from it: this code, its constants and its
 * stack are in RAM, no interrupt is on. The transfer settings are the stock loader's kind: the clock one
 * step slower than for mapped reads, idle lines not driven. */
static void switch_side(int from_b)
{
    uint32_t mark[4], cmncr = R32(SPIBSC), spbcr = R32(SPIBSC + 8), drcr = R32(SPIBSC + 0xC);
    for (uint32_t i = 0; i < 4u; i++)
        mark[i] = R32(OWN_MARK + 4u * i);
    __asm__ volatile("dsb");
    R32(SPIBSC + 0xC) = drcr | 1u << 24;    /* the chip select of the mapped reads goes up */
    (void)R32(SPIBSC + 0xC);
    while (!(R32(SPIBSC + 0x48) & 1u))
        ;
    R32(SPIBSC) = cmncr | 0x80FFF300u | SL_CMNCR;     /* SPI operating mode */
    R32(SPIBSC + 8) = (spbcr & ~0xFF03u) | 0x200u;
    R32(SPIBSC + 0x60) = 0;
    R32(SPIBSC + 0x64) = 0;
    flash_op(0xD8, 0, 0);                   /* 64 KB erase */
    if (!from_b)
        flash_op(0x02, mark, 4);
    R32(SPIBSC + 8) = spbcr;
    R32(SPIBSC) = cmncr;                    /* mapped reads again */
    R32(SPIBSC + 0xC) = drcr | 1u << 9;     /* with the read buffer emptied */
    (void)R32(SPIBSC + 0xC);
    __asm__ volatile("dsb");
    __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(SIDE_MARK) : "memory");   /* the stale cache line */
    __asm__ volatile("dsb\n isb" ::: "memory");
}

/* the key is down; the timer and the lamp's pin are set up. 1: it was held to the end, SL_MAX_MS */
__attribute__((noinline)) static int held(int from_b, int other)
{
    uint32_t t0 = now(), t;
    int lit = lamp_is();
    uint32_t up = 0;
    for (;;) {
        t = (now() - t0) / MS;
        if (down())
            up = 0;
        else if (++up > SL_UP_READS)        /* (not a bounce of the contact) */
            break;
        if (t >= SL_MAX_MS)
            break;
        if (other && t >= SL_HOLD_MS)
            lamp((int)((t - SL_HOLD_MS) / 125u & 1u));
    }
    lamp(lit);
    if (t >= SL_MAX_MS)
        return 1;
    if (!other || t < SL_HOLD_MS)
        return 0;
    lamp(1);
    switch_side(from_b);
    t0 = now();
    while (now() - t0 < 500u * MS)          /* the lamp stays on: done */
        ;
    lamp(lit);
    return 0;
}

#ifdef SL_GUARD
#define PUSH(w) (((w) & 0xFFFF4000u) == 0xE92D4000u)                /* PUSH {.., LR}: a function begins */
#define TO(p)   ((p) + 2 + ((int32_t)(*(p) << 8) >> 8))             /* where the branch at p goes */

__attribute__((noinline)) static uint32_t fold(const uint32_t *p, uint32_t n)
{
    uint32_t sum = 0;
    while (n--)
        sum = (sum ^ *p++) * 0x01000193u;
    return sum;
}

/* where the function around p begins */
__attribute__((noinline)) static uint32_t *head(uint32_t *p)
{
    while (!PUSH(*p) && p > (uint32_t *)SL_PROGRAM)
        p--;
    return p;
}

/* The stock choice has just unpacked a program; the loader cleans the caches behind this, before it starts it. */
__attribute__((noinline)) static void guard(int allowed)
{
    uint32_t *const w = (uint32_t *)SL_PROGRAM, *at = 0, *line = 0, *update = 0, *error, *loop, *p;
    uint32_t version = 0;
    uint32_t len = R32(FLASH + (same_mark() ? SL_SIDE_B : SL_SIDE_A) + SL_HEAD - 4u), k;
    if (len - 0x10000u > SL_MAX_PROGRAM - 0x10000u)
        return;
    uint32_t *const end = w + len / 4u - 8u;
    for (p = w + 32; p < end; p++) {
        const uint8_t *b = (const uint8_t *)p;
        for (k = 0; k < 4u; k++, b++)
            if (b[0] == 'C' && b[1] == 'F' && b[2] == 'W' && b[3] == ' ' && b[4] == '1')     /* a mod */
                return;
        if ((p[-3] ^ p[-2]) == SL_SHAPE_XOR) {      /* the update's loop, by numbers made from its words */
            uint32_t sum = 0;
            for (k = 0; k < sizeof sl_shape / sizeof *sl_shape; k++)
                sum = (sum ^ (p[(int)k - 7] & sl_shape[k])) * 0x01000193u;
            if (sum == SL_SHAPE_SUM) {
                if (at)
                    return;
                at = p - 1;
            }
        }
        if (p[-1] == 0x00726556u && p[1] == 0) {    /* "Ver", 0, "1.43", 0; first digit on top. no digits: "new" */
            uint32_t v = __builtin_bswap32(p[0]);
            if (v > version)
                version = v;
        }
        if ((p[0] ^ p[1]) == SL_LINE_XOR && fold(p, 8) == SL_LINE_SUM)      /* the notices' "the update was stopped" */
            line = p;
    }
    if (!at)
        return;
    loop = head(at);
    for (error = at - 7; *error != at[-5]; error--)                 /* the same error exit once more, before it */
        if (error == loop)
            return;
    for (p = w; p < end; p++)
        if (*p >> 24 == 0xEBu && TO(p) == loop) {                   /* who calls the loop: one function, the update */
            uint32_t *f = head(p);
            if (update && update != f)
                return;
            update = f;
        }
    if (!update)
        return;
    if (version && version <= SL_TAKES)
        allowed = 1;
    at[-6] = 0x1A000000u | ((uint32_t)(error - at + 4) & 0xFFFFFFu);    /* BNE error */
    at[-5] = 0xE3570000u;                                               /* CMP R7, #0: the first block? */
    at[-4] = at[2] + 6u;                                                /* BEQ skip, from six words before */
    if (allowed)
        return;
    update[0] = 0xE3E00012u;                                        /* MVN R0, #18: the update's own error number */
    update[1] = 0xE12FFF1Eu;                                        /* BX LR */
    for (p = w + 1; p < end; p++)
        if (line && *p == (uint32_t)line) {                         /* the second of a notice's five lines */
            const uint8_t *t = sl_text;
            for (int n = -1; n < 4; n++) {
                p[n] = (uint32_t)t;
                while (*t++)
                    ;
            }
        }
}
#endif

__attribute__((target("arm"), noinline, section(".entry"), used)) void side_loader(void)
{
    uint32_t pibc = R16(PIBC(SL_KEY_PORT));
    int allowed = 0;
    R16(PIBC(SL_KEY_PORT)) = (uint16_t)(pibc | 1u << SL_KEY_BIT);     /* the pin can be read */
    __asm__ volatile("dsb");
    (void)R16(PPR(SL_KEY_PORT));
    if (down()) {
        uint32_t stb = R8(STBCR5);
#ifdef SL_LAMP_PORT
        uint32_t pm = R16(PM(SL_LAMP_PORT)), pmc = R16(PMC(SL_LAMP_PORT)), bit = 1u << SL_LAMP_BIT;
#endif
        int from_b = same_mark();
        int other = is_program(FLASH + (from_b ? SL_SIDE_A : SL_SIDE_B));
        R8(STBCR5) = (uint8_t)(stb & ~1u);  /* OSTM1 gets its clock */
        (void)R8(STBCR5);
        R8(OSTM1 + 0x18) = 1;
        R32(OSTM1) = 0xFFFFFFFFu;           /* its compare is never reached: no interrupt is left behind */
        R8(OSTM1 + 0x20) = 2;               /* free running */
        R8(OSTM1 + 0x14) = 1;
#ifdef SL_LAMP_PORT
        R16(PMC(SL_LAMP_PORT)) = (uint16_t)(pmc & ~bit);
        R16(PM(SL_LAMP_PORT)) = (uint16_t)(pm & ~bit);
#endif
        allowed = held(from_b, other);
#ifdef SL_LAMP_PORT                         /* everything as it was found */
        R16(PM(SL_LAMP_PORT)) = (uint16_t)pm;
        R16(PMC(SL_LAMP_PORT)) = (uint16_t)pmc;
#endif
        R8(OSTM1 + 0x18) = 1;
        R8(OSTM1 + 0x20) = 0;
        R32(OSTM1) = 0;
        R8(STBCR5) = (uint8_t)stb;
        (void)R8(STBCR5);
    }
    R16(PIBC(SL_KEY_PORT)) = (uint16_t)pibc;
    ((fn)SL_CHOOSE)();                      /* the loader's own: choose by the mark, unpack */
#ifdef SL_GUARD
    guard(allowed);
#else
    (void)allowed;
#endif
}
