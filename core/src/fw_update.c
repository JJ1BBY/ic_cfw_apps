/* Core: the in-CFW firmware updater (MIT, see core/LICENSE), shared across IC-705 / IC-7300 / IC-9700.
 *
 * Reads a firmware DAT from the SD card and writes it to the A/B side that is NOT running, with our own
 * code (no stock signature is read, checked or forged: the stock path verifies an ECDSA signature and so
 * refuses a changed main; this own path needs none). The running side is never touched, so a power loss
 * during the write leaves the radio starting as before. After the write the flash is read back and
 * byte-compared with the DAT; only on a full match is the side mark flipped (the stock 16 bytes,
 * through the stock mark writer) so the other side starts next. Sits on the A/B side switch in the
 * loader (loader_write.c, side_loader.c).
 *
 * The DAT is a plain one, which the user prepared (README, NOTICE.md). One in any other form is refused: its loader is
 * not this radio's (dat_verify_loader).
 *
 * Machine differences come from the profile as macros (no radio name here, no byte of Icom's firmware):
 *
 *   [fw_update] (side geometry + flash functions)
 *     IC_FU_SIDE_A      flash offset of side A's program (0x10000 on every radio so far)
 *     IC_FU_SIDE_B      flash offset of side B's program (705 0x600000, 7300 0x400000, 9700 0x800000)
 *     IC_FU_SIDE_CAP    a side's capacity in bytes (705 0x5F0000, 7300 0x3F0000, 9700 0x7F0000): the most
 *                       that is written/backed up; the actual side length comes from the DAT (below)
 *     IC_FU_FONTS       offset in main where the SHARED fonts begin (705 0x600000): then the side is
 *                       main[0x10000:IC_FU_FONTS]. 0 (7300/9700): fonts live in the side, so the side is
 *                       main[0x10000:main_len] (the whole of main after the loader)
 *     IC_FU_FONTS_FLASH flash offset of the shared fonts (705 0xC00000); set ONLY on a radio with shared
 *                       fonts. The app does not write them (they are common to both sides); if the DAT's
 *                       fonts differ from the flash it REFUSES, since writing them touches the running
 *                       side. 7300/9700 do not define it (their fonts are inside the per-side region)
 *     IC_FU_ENTER       stock SPIBSC "leave mapped reads, manual SPI" (= [loader_write] enter)
 *     IC_FU_PROGRAM     stock "program(at, words, bytes)"            (= [loader_write] program)
 *     IC_FU_LEAVE       stock "map the flash back as memory"         (= [loader_write] leave)
 *     IC_FU_ERASE       stock "erase one 64 KiB sector(at)"
 *     IC_FU_RESTART     the firmware's own "restart by the watchdog" (705 0x200780F4, 7300 0x20052D48, 9700
 *                       0x20068488). All three radios have a display task that reads the flash on its own, so all
 *                       write in "write mode", see below
 *     IC_FU_DISPLAY_KICK  the firmware's "wake the display task" (705 0x2013CD80, 7300 0x2007EDE4, 9700 0x2011AC0C); comes with IC_FU_RESTART
 *   [dat_update] (the SD container)
 *     IC_DU_HDR         header size = file offset of main (705 0x64, 7300 0x2C, 9700 0x38)
 *     IC_DU_MAIN_LEN    header offset of main's length    (705 0x38, 7300 0x10, 9700 0x1C)
 *   the second SPI flash's DV DSP/FPGA part (IC-9700, IC_FU_HAS_PART):
 *     IC_FU_CH1_ERASE   stock "erase(start,end)" on SPIBSC ch1 (0x2005C27C); same (start,end) shape as erase
 *     IC_FU_CH1_PROGRAM stock "program(at,buf,bytes)" on ch1 (0x2005C0C8); both self-contained (enter inside)
 *     IC_DU_PART_LEN / IC_DU_PART_SIZE  header offsets of the part's stored (LZSS) and unpacked lengths
 *     IC_DU_SUB0 / IC_DU_SUB1  header offsets of the sub region's two lengths (to place the part after it)
 *   [side_switch] (reused): IC_SS_SIDE_FLAG (1 = side A running), IC_SS_WRITE_MARKER, IC_SS_MARKER_AT or
 *     IC_SS_MARKER (the 16 bytes come from the running flash, main+0x4F00: no firmware bytes in here).
 *
 * When the write ends in the restart, a failure (and a failed part) is not told on the screen: the radio comes back on
 * the side it was on. The part is the 1.50 file's; a file with another layout (1.60) is refused (dat_open). The second
 * flash is not CPU-mapped, so it is not read back; the part is unpacked and summed whole before anything is written,
 * and the mark still gates on the MAIN side.
 *
 * Write mode: the display task goes on
 * drawing, with pictures and fonts it reads from the flash, and the flash cannot be read while it is erased or
 * programmed. So, with the DAT and its fonts checked and the backup written, a still "writing" screen is shown (the
 * overlay, in RAM), the UI task stays in ui.tick, and the display task stays at the top of its own loop (the site
 * [fw_update] display_site: just after its wait returned; no picture begun, no GPU work out). There is no way back:
 * it always ends in the firmware's own restart, on the new side when everything matched and the mark was written,
 * else, the mark untouched, on the side it came from. The UI task watches the worker: no progress for STALL_MS and
 * it restarts the radio.
 *
 * The loader (IC_LOADER_SETUP, the IC-7300 and the IC-9700): it stays as it is, with the side switch in it,
 * unless the user chose on the confirmation that the DAT's is written too. That choice is there only for a DAT whose
 * loader is known (the stock one this build was made for, or that with the switch) and whose program still takes a mod;
 * a DAT that takes none is written only while the loader has the switch: without it there would be no way back. The
 * loader is written last but for the mark, from bytes summed again; its 64 KB have no spare copy, so once they are
 * erased this goes on until they are right.
 *
 * The screens (the list, the check, the confirmation) are in fw_screen.c, in ui.tick; this file's jobs (J_*) run on a
 * worker thread, since the card's functions must not run in ui.tick. */
#include <stdint.h>
#include "ic705.h"
#include "fw_update.h"
#ifdef IC_LOADER_SETUP
#include "loader_write.h"
#endif

#ifdef IC_FW_UPDATE

#define FLASH       0x18000000u
#define BLOCK       0x10000u                 /* 64 KiB erase/compare unit */
#define LOADER_LEN  0x10000u                 /* main[0:LOADER_LEN] is the shared loader: written only when asked */
#define PAGEW       64u                      /* words per program page (as loader_write.c) */
#define MARK_SIZE   16u
#define IOBUF       BLOCK                     /* one 64 KiB block in RAM at a time */
#define ERR_LOADER  13u                       /* ... or its loader is not this radio's */
#define ERR_FORM    11u                       /* ic__fu_err: not the form this app writes (R_FORM) */

int ic__dir_open(void);                          /* runtime.c: the radio's own folder on the card */
int ic__dir_next(int h, char *name, uint32_t size, uint32_t *bytes);
void ic__dir_close(int h);
void ic__dir_make(const char *path);

typedef void (*marker_fn)(uint32_t to_side_b, const char *marker);

/* progress and outcome, read back by the emulator tests by symbol name */
volatile uint32_t ic__fu_result, ic__fu_step, ic__fu_block, ic__fu_blocks, ic__fu_to_b, ic__fu_backup;
volatile uint32_t ic__fu_prog, ic__fu_saving, ic__fu_cancel, ic__fu_done, ic__fu_count;
volatile uint32_t ic__fu_err, ic__fu_dbg_got, ic__fu_dbg_want;   /* diagnostics for the emulator tests */
struct fu_file *ic__fu_files;
struct fu_info ic__fu_info;
volatile uint32_t ic__fu_loader_ok, ic__fu_loader_new, ic__fu_loader_tries;
char ic__fu_dat_path[72];
char ic__fu_save_path[48];
static uint32_t *iobuf;                      /* one 64 KiB block, word-aligned (ic_alloc), reused */
static uint8_t *ring;                        /* the LZSS window, 4 KiB (ic_alloc) */

#define QUIET_MS    2200u                    /* 1 s, and the loader's look at the card, every 5 s, may come in it */
#define HOLD_MS     15000u                   /* the tasks must be held within this, or restart */
#define STALL_MS    60000u                   /* no progress of the worker for this long: restart */
/* write mode: 0 off, 1 the worker asks for it, 2 the UI task is held and the display task asked, 3 refused */
volatile uint32_t ic__fu_mode, ic__fu_display_held, ic__fu_beat, ic__fu_restarts;
#define BEAT() (ic__fu_beat++)

static uint32_t now_ms(void) { return *(volatile uint32_t *)IC_MS_COUNTER; }
static uint32_t flash_word(uint32_t at) { return *(volatile const uint32_t *)(FLASH + at); }

/* ---------------------------------------------------------------- MD5 (RFC 1321, own code) ---- */
/* The DAT carries MD5s of its own regions (its integrity, not a signature). We check them so a damaged
 * SD file is caught before anything is written. Standard algorithm; no firmware bytes. */
struct md5 { uint32_t a, b, c, d; uint64_t len; uint8_t buf[64]; uint32_t n; };

static uint32_t rol(uint32_t x, uint32_t s) { return (x << s) | (x >> (32u - s)); }

static void md5_block(struct md5 *m, const uint8_t *p)
{
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
    static const uint8_t S[64] = {7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
                                  5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
                                  4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
                                  6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
    uint32_t w[16];
    for (uint32_t i = 0; i < 16u; i++)
        w[i] = (uint32_t)p[4*i] | (uint32_t)p[4*i+1] << 8 | (uint32_t)p[4*i+2] << 16 | (uint32_t)p[4*i+3] << 24;
    uint32_t a = m->a, b = m->b, c = m->c, d = m->d;
    for (uint32_t i = 0; i < 64u; i++) {
        uint32_t f, g;
        if (i < 16u)      { f = (b & c) | (~b & d);        g = i; }
        else if (i < 32u) { f = (d & b) | (~d & c);        g = (5u*i + 1u) & 15u; }
        else if (i < 48u) { f = b ^ c ^ d;                 g = (3u*i + 5u) & 15u; }
        else              { f = c ^ (b | ~d);              g = (7u*i) & 15u; }
        uint32_t t = d; d = c; c = b;
        b += rol(a + f + K[i] + w[g], S[i]);
        a = t;
    }
    m->a += a; m->b += b; m->c += c; m->d += d;
}

static void md5_init(struct md5 *m)
{
    m->a = 0x67452301; m->b = 0xefcdab89; m->c = 0x98badcfe; m->d = 0x10325476;
    m->len = 0; m->n = 0;
}

static void md5_update(struct md5 *m, const void *data, uint32_t len)
{
    const uint8_t *p = data;
    m->len += len;
    while (len) {
        uint32_t k = 64u - m->n;
        if (k > len) k = len;
        for (uint32_t i = 0; i < k; i++)
            m->buf[m->n + i] = p[i];
        m->n += k; p += k; len -= k;
        if (m->n == 64u) { md5_block(m, m->buf); m->n = 0; }
    }
}

static void md5_final(struct md5 *m, uint8_t out[16])
{
    uint64_t bits = m->len * 8u;
    uint8_t pad = 0x80;
    md5_update(m, &pad, 1);
    pad = 0;
    while (m->n != 56u)
        md5_update(m, &pad, 1);
    uint8_t lenb[8];
    for (uint32_t i = 0; i < 8u; i++)
        lenb[i] = (uint8_t)(bits >> (8u*i));
    md5_update(m, lenb, 8);
    uint32_t v[4] = {m->a, m->b, m->c, m->d};
    for (uint32_t i = 0; i < 4u; i++)
        for (uint32_t j = 0; j < 4u; j++)
            out[4*i+j] = (uint8_t)(v[i] >> (8u*j));
}

/* ---------------------------------------------------------------- the DAT header on the card --- */
struct dat {
    int h;                                   /* open file handle */
    uint32_t size;                           /* file length */
    uint32_t main_off, main_len;             /* main's position and length */
    uint32_t side_len;                       /* bytes to write to a side = (fonts ? fonts : main_len) - 0x10000 */
#ifdef IC_FU_FONTS_FLASH
    uint32_t fonts_differ;                   /* the DAT's shared fonts are not the flash's */
#endif
    uint8_t md5[16];                         /* main's MD5 as the DAT has it (dat_verify_main found it right) */
#ifdef IC_LOADER_SETUP
    uint8_t loader_md5[16];                  /* of its first 64 KB, summed as they were checked */
#endif
#ifdef IC_FU_HAS_PART
    uint32_t part_off, part_len, part_size;  /* the DV DSP/FPGA part: position, stored (LZSS), unpacked */
    uint32_t full;                           /* where the check's progress ends */
#endif
};

static int rd(int h, uint32_t at, void *buf, uint32_t n)
{
    return ic_file_seek(h, at) >= 0 && ic_file_read(h, buf, n) == (int)n;   /* seek returns the new offset */
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }

/* The file length = the first offset that cannot be read (binary search over seek+read). Robust to
 * however the fs treats a seek past EOF (clamp, pass-through, or error): we only trust a 1-byte read.
 */
static uint32_t file_size(int h)
{
    uint32_t lo = 0, hi = 0x2000000u;        /* 32 MiB: above any firmware DAT */
    uint8_t b;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (ic_file_seek(h, mid) >= 0 && ic_file_read(h, &b, 1) == 1)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return lo;
}

/* What a file of the card is, from its first bytes and its length: this radio's DAT, another radio's, one for another
 * region (its program has other tables, so it is not offered), or no DAT. */
static uint32_t dat_kind(int h, uint32_t size)
{
    static const uint32_t others[] = IC_DU_OTHER_MAGICS;
    uint8_t hdr[0x80];
    if (size < (uint32_t)IC_DU_HDR + 64u || !rd(h, 0, hdr, (uint32_t)IC_DU_HDR))
        return F_BAD;
    uint32_t m = le32(hdr);
    if (m != IC_DU_MAGIC) {
        for (uint32_t i = 0; i < sizeof others / sizeof others[0]; i++)
            if (m == others[i])
                return F_OTHER;
        return F_BAD;
    }
    uint32_t n = le32(hdr + IC_DU_MAIN_LEN);
    if (n <= LOADER_LEN || n > size || (uint32_t)IC_DU_HDR + n + 16u > size)
        return F_BAD;
#ifdef IC_DU_REGION
    uint8_t c;
#ifdef IC_DU_REGION_AT
    c = hdr[IC_DU_REGION_AT];
#else
    if (!rd(h, size - (uint32_t)IC_DU_REGION_FROM_END, &c, 1))
        return F_BAD;
#endif
    if (c != (uint8_t)IC_DU_REGION)
        return F_REGION;
#endif
    return F_OK;
}

/* Open the DAT, read the header, work out main's position and length. Returns 0 on failure. */
static int dat_open(struct dat *d, const char *path)
{
    uint8_t hdr[0x80];
    d->h = ic_file_open(path, 0);
    if (d->h < 0) { ic__fu_err = 1; return 0; }
    d->size = file_size(d->h);
    if (dat_kind(d->h, d->size) != F_OK) { ic__fu_err = 12; ic_file_close(d->h); return 0; }
    if (!rd(d->h, 0, hdr, (uint32_t)IC_DU_HDR)) { ic__fu_err = 2; ic_file_close(d->h); return 0; }
    d->main_off = (uint32_t)IC_DU_HDR;
    d->main_len = le32(hdr + IC_DU_MAIN_LEN);
    uint32_t side_end = (uint32_t)IC_FU_FONTS ? (uint32_t)IC_FU_FONTS : d->main_len;
    if (side_end <= LOADER_LEN || d->main_len < side_end) { ic__fu_err = 3; ic_file_close(d->h); return 0; }
    d->side_len = side_end - LOADER_LEN;
    if (d->side_len > (uint32_t)IC_FU_SIDE_CAP) { ic__fu_err = 4; ic_file_close(d->h); return 0; }
#ifdef IC_FU_HAS_PART
    /* The part (DV DSP/FPGA) sits after main+MD5+sub+gap: hdr + main_len + 16 + sub_len + 16, and the file ends right after
     * it, its MD5, ident(16) and tail(2). The 1.60 file goes on after the part (another container, with a signature): its
     * part is not written by this app, so that file is refused. */
    d->part_len = le32(hdr + IC_DU_PART_LEN);
    d->part_size = le32(hdr + IC_DU_PART_SIZE);
    d->part_off = (uint32_t)IC_DU_HDR + d->main_len + 16u + le32(hdr + IC_DU_SUB0) + le32(hdr + IC_DU_SUB1) + 16u;
    if (d->part_len > d->size || d->part_off > d->size || d->size != d->part_off + d->part_len + 16u + 16u + 2u) {
        ic__fu_err = ERR_FORM; ic_file_close(d->h); return 0;
    }
#endif
    return 1;
}

/* ---------------------------------------------------------------- what the DAT holds ----------- */
/* The program inside main (LZSS, after the loader) is unpacked while main is summed, only to look at it: the version
 * is the text behind "Ver" (one place in every stock program looked at), and a mod of
 * this project has its own version text. Fed one byte of main at a time. */
struct scan {
    uint32_t on, r, out, size, item, hn, vs, cs;
    uint8_t h[8], flags, lo, st;
};

static void scan_char(struct scan *s, uint8_t c)
{
    struct fu_info *f = &ic__fu_info;
    int digit = c >= '0' && c <= '9';
    if (!f->ver[4]) {                            /* V e r, 1 to 4 zeros, d . d d, 0 */
        static const char v[] = "Ver";
        if (s->vs < 3u) s->vs = c == (uint8_t)v[s->vs] ? s->vs + 1u : c == 'V';
        else if (s->vs < 7u && c == 0) s->vs++;
        else if (s->vs > 3u && s->vs < 8u && digit) { f->ver[0] = (char)c; s->vs = 8; }
        else if (s->vs == 8u && c == '.') { f->ver[1] = '.'; s->vs = 9; }
        else if ((s->vs == 9u || s->vs == 10u) && digit) { f->ver[s->vs - 7u] = (char)c; s->vs++; }
        else if (s->vs == 11u && c == 0) f->ver[4] = 1;               /* complete */
        else s->vs = c == 'V';
    }
    if (s->cs < 6u) {                            /* "CFW", a space, "1." -- not written as one text here: it would be found */
        uint32_t k = s->cs;
        uint8_t w = k == 0u ? 'C' : k == 1u ? 'F' : k == 2u ? 'W' : k == 3u ? ' ' : k == 4u ? '1' : '.';
        if (c == w) { f->cfw[k] = (char)c; s->cs++; }
        else { s->cs = c == 'C'; f->cfw[0] = (char)c; }
    } else if (s->cs < sizeof f->cfw) {          /* up to the text's end */
        if (c > 0x20u && c < 0x7Fu && s->cs < sizeof f->cfw - 1u) f->cfw[s->cs++] = (char)c;
        else { f->cfw[s->cs] = 0; s->cs = sizeof f->cfw; }
    }
}

static void scan_byte(struct scan *s, uint8_t c)
{
    if (!s->on)
        return;
    if (s->hn < (uint32_t)IC_DU_PROG_HEAD) {     /* the lengths before the stream: the unpacked one is the last word */
        s->h[s->hn++] = c;
        if (s->hn == (uint32_t)IC_DU_PROG_HEAD) {
            s->size = le32(s->h + IC_DU_PROG_HEAD - 4);
            s->on = s->size != 0u && s->size <= 0xA00000u;
        }
        return;
    }
    uint32_t pos = 0, n = 1;
    if (s->st == 0u) { s->flags = c; s->item = 0; s->st = 1; return; }
    if (s->st == 1u && !(s->flags >> s->item & 1u)) { s->lo = c; s->st = 2; return; }
    if (s->st == 2u) { pos = (uint32_t)s->lo | (uint32_t)(c & 0xF0u) << 4; n = (c & 0x0Fu) + 3u; }
    for (uint32_t k = 0; k < n && s->on; k++) {
        uint8_t o = s->st == 2u ? ring[(pos + k) & 0xFFFu] : c;
        ring[s->r] = o;
        s->r = (s->r + 1u) & 0xFFFu;
        scan_char(s, o);
        if (++s->out == s->size)
            s->on = 0;
    }
    s->st = ++s->item == 8u ? 0u : 1u;
}

static void scan_begin(struct scan *s)
{
    uint8_t *p = (uint8_t *)s;
    for (uint32_t i = 0; i < sizeof *s; i++) p[i] = 0;
    p = (uint8_t *)&ic__fu_info;
    for (uint32_t i = 0; i < sizeof ic__fu_info; i++) p[i] = 0;
    for (uint32_t i = 0; i < 4096u; i++) ring[i] = 0;
    s->r = 0xFEEu;
    s->on = 1;
}

static void scan_end(struct scan *s)
{
    if (!ic__fu_info.ver[4]) ic__fu_info.ver[0] = 0;
    ic__fu_info.ver[4] = 0;
    if (s->cs < 6u) ic__fu_info.cfw[0] = 0;
    ic__fu_info.cfw[sizeof ic__fu_info.cfw - 1u] = 0;
}

/* The DAT's stock version is newer than the last one that takes a mod by its own update (profile [dat_update] last_open),
 * or has no version number: the loader's guard (side_loader.c) takes it the same way. A mod of this project: never. */
int ic__fu_refuses_mods(void)
{
#ifdef IC_DU_LAST_OPEN
    const char *v = ic__fu_info.ver;
    return !ic__fu_info.cfw[0]
        && (!v[0] || (uint32_t)((v[0]-'0')*100 + (v[2]-'0')*10 + (v[3]-'0')) > (uint32_t)IC_DU_LAST_OPEN);
#else
    return 0;
#endif
}

/* The DAT's loader head must be the radio's own: compare the first 0x130 bytes of the DAT's main with the
 * first 0x130 bytes of the running flash. A loader written by --loader-setup changes only the last jump of
 * the first stage (at 0x130) and the added code at 0x1000, so the head stays the stock one. A DAT that was
 * not in the plain form differs in the head and is refused here, before its (stale) MD5 is trusted. */
#define LOADER_HEAD 0x130u
static int dat_verify_loader(struct dat *d)
{
    uint8_t buf[LOADER_HEAD];
    if (!rd(d->h, d->main_off, buf, LOADER_HEAD)) { ic__fu_err = 14; return 0; }
    for (uint32_t i = 0; i < LOADER_HEAD; i++)
        if (buf[i] != ((const volatile uint8_t *)FLASH)[i]) { ic__fu_err = ERR_LOADER; return 0; }
    return 1;
}

/* Check the DAT's own MD5 of main (the "firmware check"; the DAT's integrity, not a
 * signature): stream main through MD5 and compare with the 16 bytes stored right after main. Needs iobuf.
 * look: also find out what it is (ic__fu_info). The progress runs up to `full`. */
static int dat_verify_main(struct dat *d, int look, uint32_t full)
{
    struct md5 m;
    struct scan sc;
    if (look)
        scan_begin(&sc);
#ifdef IC_FU_FONTS_FLASH
    /* 705: the fonts (main[IC_FU_FONTS:main_len]) are SHARED by both sides and are NOT written: compare them with
     * the flash here, before anything is written, and refuse the DAT if they differ. */
    const volatile uint8_t *ff = (const volatile uint8_t *)(FLASH + (uint32_t)IC_FU_FONTS_FLASH);
    d->fonts_differ = 0;
#endif
    uint8_t *buf = (uint8_t *)iobuf, stored[16], got[16];
    md5_init(&m);
    if (ic_file_seek(d->h, d->main_off) < 0) { ic__fu_err = 5; return 0; }
    for (uint32_t off = 0; off < d->main_len; ) {
        if (ic__fu_cancel) return 0;
        ic__fu_prog = (off >> 12) * full / (d->main_len >> 12);
        uint32_t n = d->main_len - off < IOBUF ? d->main_len - off : IOBUF;
        if (ic_file_read(d->h, buf, n) != (int)n) { ic__fu_err = 6; return 0; }
        md5_update(&m, buf, n);
        for (uint32_t i = 0; i < n; i++) {
            uint8_t c = buf[i];
            if (look && off + i >= LOADER_LEN)
                scan_byte(&sc, c);
#ifdef IC_FU_FONTS_FLASH
            if (off + i >= (uint32_t)IC_FU_FONTS && c != ff[off + i - (uint32_t)IC_FU_FONTS])
                d->fonts_differ = 1;
#endif
        }
#ifdef IC_LOADER_SETUP
        if (off == 0u) {                             /* IOBUF is LOADER_LEN: this block is the DAT's loader */
            struct md5 l;
            uint32_t what = n == LOADER_LEN ? ic__lw_look(buf) : LW_OTHER;
            ic__fu_loader_ok = what == LW_STOCK || what == LW_DONE;
            md5_init(&l);
            md5_update(&l, buf, n);
            md5_final(&l, d->loader_md5);
        }
#endif
        off += n;
    }
    md5_final(&m, got);
    if (look)
        scan_end(&sc);
    if (!rd(d->h, d->main_off + d->main_len, stored, 16)) { ic__fu_err = 7; return 0; }
    for (uint32_t i = 0; i < 16u; i++)
        d->md5[i] = stored[i];
    ic__fu_dbg_got = (uint32_t)got[0] | got[1]<<8 | got[2]<<16 | (uint32_t)got[3]<<24;
    ic__fu_dbg_want = (uint32_t)stored[0] | stored[1]<<8 | stored[2]<<16 | (uint32_t)stored[3]<<24;
    for (uint32_t i = 0; i < 16u; i++)
        if (got[i] != stored[i]) { ic__fu_err = 8; return 0; }
    return 1;
}

/* ---------------------------------------------------------------- flash driver ---------------- */
/* Program up to one page: only bits that are 1 and must become 0 are sent (the erase made them 1).
 * Modeled on loader_write.c put(): the stock program function sends >= 2 words and reads one word past
 * its data, so the buffer is a little longer, filled with ones. Returns 0 if a wanted bit cannot be set. */
static int put_page(uint32_t at, const uint32_t *want, uint32_t n)
{
    uint32_t buf[PAGEW + 2u];
    for (uint32_t tries = 0; tries < 3u; tries++) {
        uint32_t left = 0;
        for (uint32_t i = 0; i < PAGEW + 2u; i++)
            buf[i] = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w = flash_word(at + 4u*i);
            if (~w & want[i])
                return 0;                    /* a needed 1-bit is 0: only an erase could mend it */
            buf[i] = want[i] | ~w;
            left |= w ^ want[i];
        }
        if (!left)
            return 1;
        BEAT();
        ((void (*)(void))IC_FU_ENTER)();
        ((void (*)(uint32_t, const uint32_t *, uint32_t))IC_FU_PROGRAM)(at, buf, n < 2u ? 8u : 4u*n);
        ((void (*)(void))IC_FU_LEAVE)();
        __asm__ volatile("dsb\n isb" ::: "memory");
    }
    for (uint32_t i = 0; i < n; i++)
        if (flash_word(at + 4u*i) != want[i])
            return 0;
    return 1;
}

#ifdef IC_FU_ERASE
/* Erase one 64 KiB sector at flash offset `at`. The stock sector-erase takes (start, end) and erases every
 * 64 KiB sector from start to end INCLUSIVE (it steps +0x10000 while addr <= end); the side switch's mark
 * writer calls it with start == end to clear one sector [V disassembly 2026-12-27]. We pass (at, at) for
 * exactly one sector -- passing end wrong would erase a run of sectors. enter/leave are done by put_page
 * around programming; the stock mark writer wraps enter..leave around erase+program, so we do the same. */
static void erase_block(uint32_t at)
{
    ((void (*)(void))IC_FU_ENTER)();
    ((void (*)(uint32_t, uint32_t))IC_FU_ERASE)(at, at);
    ((void (*)(void))IC_FU_LEAVE)();
    __asm__ volatile("dsb\n isb" ::: "memory");
}
#endif

/* Write a 64 KiB block of the DAT to flash offset `dst`, then read it back and compare.
 * Returns 0 on any mismatch. `src` holds `n` bytes (n <= BLOCK), padded with 0xFF to a word. */
static int write_block(uint32_t dst, const uint8_t *src, uint32_t n)
{
    uint32_t words = (n + 3u) / 4u;
#ifdef IC_FU_ERASE
    /* erase only if the block is not already all-ones (a fresh side is 0xFF and needs no erase) */
    for (uint32_t i = 0; i < BLOCK; i += 4u)
        if (flash_word(dst + i) != 0xFFFFFFFFu) { erase_block(dst); break; }
#endif
    const uint32_t *w = (const uint32_t *)src;
    for (uint32_t i = 0; i < words; i += PAGEW) {
        uint32_t k = words - i < PAGEW ? words - i : PAGEW;
        if (!put_page(dst + 4u*i, w + i, k))
            return 0;
    }
    for (uint32_t i = 0; i < words; i++)             /* read-back, byte(word) compare */
        if (flash_word(dst + 4u*i) != w[i])
            return 0;
    return 1;
}

#ifdef IC_FU_HAS_PART
/* ---------------------------------------------------------------- the DV DSP/FPGA part --------- */
static uint32_t *pbuf;                        /* one 64 KiB output block for the part (ic_alloc, 9700 only) */

static void part_block(uint32_t at, uint32_t n)
{
    BEAT();
    ((void (*)(uint32_t, uint32_t))IC_FU_CH1_ERASE)(at, at);
    ((void (*)(uint32_t, const uint32_t *, uint32_t))IC_FU_CH1_PROGRAM)(at, pbuf, n);
    ic__fu_block++;
}

/* Unpack the DV DSP/FPGA part (LZSS, own code) from the card on the fly, and sum its stored bytes. write 0: only looked
 * at, before anything is written: the MD5 behind it is right, the stream gives exactly the header's size and is used
 * whole. write 1: each 64 KiB block goes to the second SPI flash (SPIBSC ch1) from offset 0, erased then programmed; that
 * flash is not CPU-mapped, so there is no read-back here. Returns 0 on failure. The part is SHARED between the two sides. */
static int part_run(struct dat *d, int write)
{
    uint8_t *in = (uint8_t *)iobuf, *out = (uint8_t *)pbuf, stored[16], got[16];     /* an input chunk, an output block */
    struct md5 m;
    uint32_t r = 0xFEEu, in_have = 0, in_i = 0, in_pos = 0;      /* the window's place; the chunk's bytes, index; bytes read */
    uint32_t produced = 0, dst = 0, oc = 0;                      /* unpacked bytes, ch1 offset, bytes in `out` */
    for (uint32_t i = 0; i < 4096u; i++)
        ring[i] = 0;
    md5_init(&m);
    ic__fu_blocks = (d->part_size + BLOCK - 1u) / BLOCK;
    ic__fu_block = 0;
    ic__fu_err = 15;
    if (!rd(d->h, d->part_off + d->part_len, stored, 16) || ic_file_seek(d->h, d->part_off) < 0)
        return 0;
#define FU_GET(v) do {                                                                        \
        if (in_i >= in_have) {                                                                \
            uint32_t want = d->part_len - in_pos;                                             \
            if (want > IOBUF) want = IOBUF;                                                   \
            if (!want || ic_file_read(d->h, in, want) != (int)want) return 0;                 \
            if (!write) {                                                                     \
                if (ic__fu_cancel) return 0;                                                  \
                ic__fu_prog = d->full * 7u / 10u + (in_pos >> 12) * (d->full * 3u / 10u) / ((d->part_len >> 12) + 1u); \
            }                                                                                 \
            md5_update(&m, in, want);                                                         \
            in_have = want; in_i = 0; in_pos += want;                                         \
        }                                                                                     \
        (v) = in[in_i++];                                                                     \
    } while (0)
#define FU_EMIT(c) do {                                                                       \
        uint8_t _c = (uint8_t)(c);                                                            \
        ring[r] = _c; r = (r + 1u) & 0xFFFu;                                                  \
        out[oc++] = _c; produced++;                                                           \
        if (oc == BLOCK) {                                                                    \
            if (write) part_block(dst, oc);                                                   \
            dst += BLOCK; oc = 0;                                                             \
        }                                                                                     \
    } while (0)
    while (produced < d->part_size) {
        uint8_t flags;
        FU_GET(flags);
        for (uint32_t b = 0; b < 8u && produced < d->part_size; b++) {
            uint8_t lo, hi;
            FU_GET(lo);
            if (flags & (1u << b)) {
                FU_EMIT(lo);
            } else {
                FU_GET(hi);
                uint32_t pos = (uint32_t)lo | ((uint32_t)(hi & 0xF0u) << 4);
                uint32_t len = (uint32_t)(hi & 0x0Fu) + 3u;
                for (uint32_t k = 0; k < len && produced < d->part_size; k++)
                    FU_EMIT(ring[(pos + k) & 0xFFFu]);
            }
        }
    }
#undef FU_GET
#undef FU_EMIT
    md5_final(&m, got);
    ic__fu_err = 16;                          /* bytes left over: a stream that only looked right */
    if (in_pos != d->part_len || in_i != in_have)
        return 0;
    ic__fu_err = 17;
    for (uint32_t i = 0; i < 16u; i++)
        if (got[i] != stored[i])
            return 0;
    ic__fu_err = 0;
    if (write && oc) {                        /* the last partial block, padded to a word with 0xFF */
        while (oc & 3u)
            out[oc++] = 0xFF;
        part_block(dst, oc);
    }
    return 1;
}
#endif

/* ---------------------------------------------------------------- the side write -------------- */
/* Stream the DAT's main from the card, and write the side region [IC_FU_MAIN_FROM .. +SIDE_LEN)
 * to the inactive side, a 64 KiB block at a time, reading each block back. The loader (main[0:0x10000]) and,
 * on the 705, the shared fonts are not written. Returns 0 on any failure. */
static int write_side(struct dat *d, uint32_t dst_base)
{
    uint32_t done = 0, side_len = d->side_len, from = LOADER_LEN;
    uint8_t *buf = (uint8_t *)iobuf;
    struct md5 m;                                    /* of main once more, as it is read for the write */
    md5_init(&m);
    ic__fu_blocks = (side_len + BLOCK - 1u) / BLOCK;
    ic__fu_block = 0;
    if (ic_file_seek(d->h, d->main_off) < 0)         /* the loader's part too, for the sum */
        return 0;
    for (uint32_t off = 0; off < from; ) {
        uint32_t n = from - off < IOBUF ? from - off : IOBUF;
        if (ic_file_read(d->h, buf, n) != (int)n)
            return 0;
        md5_update(&m, buf, n);
        off += n;
    }
    while (done < side_len) {
        uint32_t n = side_len - done < BLOCK ? side_len - done : BLOCK;
        BEAT();
        if (*(const volatile uint8_t *)IC_RADIO_TX_STATE)
            return 0;                                /* sending began: the UI task is held, so end it by the restart */
        if (ic_file_read(d->h, buf, n) != (int)n)
            return 0;
        md5_update(&m, buf, n);
        if (n & 3u)                                  /* pad the last block to a word with 0xFF */
            for (uint32_t i = n; i & 3u; i++)
                buf[i] = 0xFF;
        ic__fu_step = 2;
        if (!write_block(dst_base + done, buf, n))
            return 0;
        done += n;
        ic__fu_block++;
    }
    /* the rest of main (the shared fonts, compared by dat_verify_main and not written), for the sum: the bytes just
     * written came from a file whose MD5 is right, not only from what the card gave this time */
    for (uint32_t off = from + side_len; off < d->main_len; ) {
        uint32_t n = d->main_len - off < IOBUF ? d->main_len - off : IOBUF;
        BEAT();
        if (ic_file_read(d->h, buf, n) != (int)n)
            return 0;
        md5_update(&m, buf, n);
        off += n;
    }
    uint8_t got[16];
    md5_final(&m, got);
    for (uint32_t i = 0; i < 16u; i++)
        if (got[i] != d->md5[i])
            return 0;
    return 1;
}

#ifdef IC_LOADER_SETUP
/* The DAT's loader into the flash's first 64 KB: read again, and the bytes that were checked, before the flash
 * is touched. From the erase on there is no loader until this is done: a block that does not read back right is written
 * again, for as long as it takes (a restart would start nothing). 0: nothing was touched. */
static int write_loader(struct dat *d)
{
    uint8_t *buf = (uint8_t *)iobuf, got[16];
    struct md5 m;
    if (!rd(d->h, d->main_off, buf, LOADER_LEN))
        return 0;
    md5_init(&m);
    md5_update(&m, buf, LOADER_LEN);
    md5_final(&m, got);
    for (uint32_t i = 0; i < 16u; i++)
        if (got[i] != d->loader_md5[i])
            return 0;
    uint32_t i = 0;
    while (i < LOADER_LEN / 4u && flash_word(4u * i) == iobuf[i])
        i++;
    if (i == LOADER_LEN / 4u)
        return 1;                                    /* it is there already: no erase */
    if (ic__fu_sending())                            /* as before each block of the side; not once it is erased */
        return 0;
    for (;;) {
        BEAT();
        ic__fu_loader_tries++;
        if (write_block(0, buf, LOADER_LEN))
            return 1;
        ic_sleep_ms(100);
    }
}
#endif

/* ---------------------------------------------------------------- backup --------------------- */
/* Save the running side (its capacity) and the loader to the card as a restore image, before the write.
 * Called on the worker thread (ic_file_* must not run in ui.tick); reads the flash as memory,
 * before any manual-SPI op. A failed backup does not stop the write. Returns 1 on success. */
static uint32_t backup_base;

static int backup_side(void)
{
    int h = ic_file_open("C:\\IC-705\\FWBACKUP.BIN", 1);
    if (h < 0) h = ic_file_open("C:\\IC-705\\FWBACKUP.BIN", 2);
    if (h < 0) return 0;
    uint8_t *buf = (uint8_t *)iobuf;
    int ok = 1;
    for (uint32_t off = 0; off < LOADER_LEN && ok; off += IOBUF) {        /* loader, then the running side */
        for (uint32_t i = 0; i < IOBUF; i++) buf[i] = ((const volatile uint8_t *)FLASH)[off + i];
        ok = ic_file_write(h, buf, IOBUF) == (int)IOBUF;
    }
    for (uint32_t off = 0; off < (uint32_t)IC_FU_SIDE_CAP && ok && !ic__fu_cancel; off += IOBUF) {
        ic__fu_prog = 400u + (off >> 12) * 600u / ((uint32_t)IC_FU_SIDE_CAP >> 12);
        for (uint32_t i = 0; i < IOBUF; i++) buf[i] = ((const volatile uint8_t *)FLASH)[backup_base + off + i];
        ok = ic_file_write(h, buf, IOBUF) == (int)IOBUF;
    }
    ic_file_close(h);
    return ok;
}

static uint32_t on_a_now, dst_now;
static uint8_t looked[16];                       /* main's sum in the DAT the user was asked about */
static volatile uint32_t job;
static uint32_t thread;                          /* the worker's id */
extern volatile uint32_t ic__fu_screen, ic__fu_asked;   /* fw_screen.c */
void ic__fu_heap(int in);                        /* runtime.c */
int ic__thread_busy(uint32_t id);
#ifdef IC_LOADER_SETUP
extern volatile uint32_t ic__lw_asked;           /* loader_write.c */
#endif

/* ---------------------------------------------------------------- write mode ------------------ */
/* The firmware's own restart (the watchdog, as after its update), interrupts off as where it calls it. The loader
 * then starts the side the mark names. Never returns. */
static void __attribute__((noreturn)) restart_now(void)
{
    ic__fu_restarts++;
    __asm__ volatile("dsb\n cpsid i" ::: "memory");
    ((void (*)(void))IC_FU_RESTART)();
    for (;;)
        ;
}

int ic__fu_sending(void) { return *(const volatile uint8_t *)IC_RADIO_TX_STATE != 0; }

#ifndef IC_FU_IN_AREA                            /* else in fw_gone.c */
static volatile uint32_t ic__fu_hold_only;       /* held for loader_write.c, which lets it go on again */
/* The site [fw_update] display_site, in the display task: its wait for work has returned and it has begun nothing
 * yet. In write mode it stays here until the restart. */
void ic__fu_display(void)
{
    if (ic__fu_mode != 2u && !ic__fu_hold_only)
        return;
    ic__fu_display_held = 1;
    while (ic__fu_mode == 2u)
        ic_sleep_ms(50);
    while (ic__fu_hold_only)
        ic_sleep_ms(5);
    ic__fu_display_held = 0;
}
#else
extern volatile uint32_t ic__fu_hold_only;       /* fw_gone.c */
void ic__fu_hold_display(void)
{
    ic__fu_display_held = 1;
    for (;;)
        ic_sleep_ms(50);
}
#endif

#ifdef IC_LOADER_SETUP
/* the UI task, in ui.tick: the display task away from the flash while that is programmed, and back */
int ic__fu_display_hold(int on)
{
    ic__fu_hold_only = (uint32_t)on;
    for (uint32_t i = 0; i < 200u && ic__fu_display_held != (uint32_t)on; i++) {
        if (on)
            ((void (*)(void))IC_FU_DISPLAY_KICK)();
        ic_sleep_ms(10);
    }
    return ic__fu_display_held == (uint32_t)on;
}
#endif

/* The UI task, in ui.tick: show the still screen, hold the display task, and watch the worker until the restart. */
void ic__fu_hold_ui(void)
{
    if (ic__fu_sending() || ic__fu_cancel) {                             /* nothing is held or written yet: just refuse */
        ic__fu_mode = 3;
        return;
    }
    ic__fu_still();
    ic_sleep_ms(200);                            /* the overlay is taken over at a frame's start */
    ic__fu_mode = 2;
    uint32_t beat = ic__fu_beat, since = now_ms();
    for (;;) {
        if (!ic__fu_display_held)
            ((void (*)(void))IC_FU_DISPLAY_KICK)();   /* it may be waiting: let it come by */
        ic_sleep_ms(50);
        if (beat != ic__fu_beat) {
            beat = ic__fu_beat;
            since = now_ms();
        } else if (now_ms() - since >= STALL_MS) {
            ic__fu_result = R_FAILED;
            restart_now();
        }
    }
}

/* The worker: ask for write mode and wait for it. 0: refused, sending or taken back (nothing is held). */
static int hold_begin(void)
{
    uint32_t t0 = now_ms();
    ic__fu_mode = 1;
    while (!ic__fu_display_held) {
        if (ic__fu_mode == 3u) {
            ic__fu_mode = 0;
            return 0;
        }
        if (now_ms() - t0 >= HOLD_MS) {
            ic__fu_result = R_FAILED;
            restart_now();
        }
        ic_sleep_ms(10);
    }
    BEAT();
    return 1;
}

/* the mark reads as wanted: the version mark for side B, anything else for side A */
static int mark_is(uint32_t b, const volatile uint8_t *mark)
{
    const volatile uint8_t *f = (const volatile uint8_t *)(FLASH + (uint32_t)IC_FU_SIDE_B + (uint32_t)IC_FU_SIDE_CAP);
    uint32_t same = 1;
    for (uint32_t i = 0; i < MARK_SIZE; i++)
        if (f[i] != mark[i])
            same = 0;
    return same == (b ? 1u : 0u);
}

/* ---------------------------------------------------------------- the jobs -------------------- */
static int is_dat(const char *n)
{
    uint32_t k = 0;
    while (n[k]) k++;
    return k > 4u && n[k-4u] == '.' && (n[k-3u] | 0x20) == 'd' && (n[k-2u] | 0x20) == 'a' && (n[k-1u] | 0x20) == 't';
}

static void set_path(const char *name)
{
    static const char root[] = "C:\\IC-705\\";     /* the SDK's name of the radio's own folder */
    uint32_t n = 0;
    for (; root[n]; n++) ic__fu_dat_path[n] = root[n];
    for (; *name && n < sizeof ic__fu_dat_path - 1u; name++) ic__fu_dat_path[n++] = *name;
    ic__fu_dat_path[n] = 0;
}

static int before(const struct fu_file *a, const struct fu_file *b)      /* the usable ones first, then by name */
{
    if ((a->kind != F_OK) != (b->kind != F_OK))
        return a->kind == F_OK;
    for (uint32_t i = 0; i < sizeof a->name; i++) {
        int x = a->name[i], y = b->name[i];
        x -= x >= 'a' && x <= 'z' ? 32 : 0;
        y -= y >= 'a' && y <= 'z' ? 32 : 0;
        if (x != y || !x)
            return x < y;
    }
    return 0;
}

/* the radio's folder on the card: every *.DAT, what it is, sorted */
static uint32_t do_list(void)
{
    struct fu_file f;
    uint32_t n = 0;
    int h = ic__dir_open(), got = 0;
    if (h < 0)
        return R_CARD;
    while (n < FU_FILES && !ic__fu_cancel && (got = ic__dir_next(h, f.name, sizeof f.name, &f.size)) > 0)
        if (is_dat(f.name))
            ic__fu_files[n++] = f;
    ic__dir_close(h);
    if (got < 0 && !n)
        return R_CARD;
    for (uint32_t i = 0; i < n; i++) {
        if (ic__fu_cancel)
            return R_CANCEL;
        set_path(ic__fu_files[i].name);
        int fh = ic_file_open(ic__fu_dat_path, 0);
        ic__fu_files[i].kind = fh < 0 ? F_BAD : dat_kind(fh, ic__fu_files[i].size);
        if (fh >= 0)
            ic_file_close(fh);
    }
    ic__fu_dat_path[0] = 0;
    for (uint32_t i = 1; i < n; i++) {
        uint32_t k = i;
        for (f = ic__fu_files[i]; k && before(&f, &ic__fu_files[k - 1u]); k--)
            ic__fu_files[k] = ic__fu_files[k - 1u];
        ic__fu_files[k] = f;
    }
    ic__fu_count = n;
    return R_LOOKED;
}

/* The name for the settings file, as the radio's own save makes it: the date and the first number not on the card. The
 * file itself is written by the firmware's own save (fw_screen.c), which needs the folder. */
static uint32_t do_name(void)
{
    static const char dir[] = "C:\\" IC_FU_FOLDER "\\Setting", tail[] = "\\Set00000000_00." IC_FU_SAVE_EXT;
    const uint32_t n = sizeof dir - 1u;
    char *p = ic__fu_save_path;
    for (uint32_t i = 0; i < sizeof dir; i++)
        p[i] = dir[i];
    ic__dir_make(p);                             /* there already: refused, no harm */
    for (uint32_t i = 0; i < sizeof tail; i++)
        p[n + i] = tail[i];
    struct ic_clock c;
    ic_clock(&c);
    p += n + 4u;
    for (uint32_t i = 8, v = c.year * 10000u + c.month * 100u + c.day; i--; v /= 10u)
        p[i] = (char)('0' + v % 10u);
    for (uint32_t i = 1; i < 100u; i++) {
        p[9] = (char)('0' + i / 10u);
        p[10] = (char)('0' + i % 10u);
        int h = ic_file_open(ic__fu_save_path, 0);
        if (h < 0)                               /* no such file (or no card: then the save says so) */
            return R_LOOKED;
        ic_file_close(h);
    }
    return R_FAILED;
}

/* check the DAT; J_WRITE: then write it, which ends in the restart. It comes back only with nothing written. */
static uint32_t do_dat(int write)
{
    struct dat d;
    if (!dat_open(&d, ic__fu_dat_path)) return ic__fu_err == ERR_FORM ? R_FORM : R_BADDAT;
    if (!dat_verify_loader(&d)) { ic_file_close(d.h); return ic__fu_err == ERR_LOADER ? R_FORM : R_BADDAT; }
    uint32_t full = write ? 400u : 1000u;
#ifdef IC_FU_HAS_PART
    d.full = full;
    int good = dat_verify_main(&d, !write, full * 7u / 10u) && part_run(&d, 0);
#else
    int good = dat_verify_main(&d, !write, full);
#endif
    uint32_t r = ic__fu_cancel ? R_CANCEL : !good ? R_BADDAT : R_LOOKED;
#ifdef IC_FU_FONTS_FLASH
    if (r == R_LOOKED && d.fonts_differ) r = R_FONTS;
#endif
    for (uint32_t i = 0; i < 16u && r == R_LOOKED; i++) {
        if (!write) looked[i] = d.md5[i];
        else if (looked[i] != d.md5[i]) r = R_BADDAT;    /* another card, another file of that name */
    }
#ifdef IC_LOADER_SETUP
    if (r == R_LOOKED && ic__fu_refuses_mods()) {
        uint32_t has = ic__lw_look((const void *)FLASH);
        ic__fu_loader_ok = 0;                    /* its loader stays out, whatever was chosen */
        if (has != LW_DONE && has != LW_OLDER) r = R_SIDE;
    }
#endif
    if (r != R_LOOKED || !write) { ic_file_close(d.h); return r; }
    ic__fu_saving = 1;
    ic__fu_backup = backup_side() ? 3u : 4u;     /* a failed backup does not stop the write */
    /* The firmware's file system keeps a file's last blocks, its folder entry and the FAT in RAM until it had no request
     * for 1 s. The restart would lose them (the settings just saved were a file of 0 bytes): leave it alone that long. */
    ic_sleep_ms(QUIET_MS);
    if (ic__fu_cancel || !hold_begin()) {
        ic_file_close(d.h);
        ic__fu_saving = 0;
        return ic__fu_cancel ? R_CANCEL : R_TX;
    }
    ic__fu_step = 1;
    int ok = write_side(&d, dst_now);            /* 0 = a write did not read back */
    uint32_t res = R_FAILED;
#ifdef IC_FU_HAS_PART
    if (ok) {                                    /* the shared DV DSP/FPGA part, after the side, before the mark */
        ic__fu_step = 6;
        if (!part_run(&d, 1)) { ok = 0; res = R_PART; }
    }
#endif
#ifdef IC_LOADER_SETUP
    if (ok && ic__fu_loader_new && ic__fu_loader_ok) {
        ic__fu_step = 7;
        ok = write_loader(&d);
    }
#endif
    ic_file_close(d.h);
    if (ok) {                                    /* flip the mark last: on A write the B mark, on B erase it */
#ifdef IC_SS_MARKER_AT
        const char *mk = (const char *)IC_SS_MARKER_AT;
#else
        static const char mk[16] = IC_SS_MARKER;
#endif
        ((marker_fn)IC_SS_WRITE_MARKER)(on_a_now, mk);
        res = mark_is(on_a_now, (const volatile uint8_t *)mk) ? R_WRITTEN : R_FAILED;
    }
    ic__fu_result = res;
    restart_now();                               /* the only way out of write mode */
}

/* the long I/O on a worker thread: it touches only the card and the flash, never the screen */
static void fu_worker(void *arg)
{
    (void)arg;
    uint32_t r = job == J_LIST ? do_list() : job == J_NAME ? do_name() : do_dat(job == J_WRITE);
    if (r != R_LOOKED || job == J_CHECK)
        ic__fu_result = r;
    __asm__ volatile("dmb" ::: "memory");
    ic__fu_done = r;
}

int ic__fu_ready(void)
{
    ic__fu_heap(1);                              /* what is taken here goes back when an app comes in */
    if (!iobuf)
        iobuf = (uint32_t *)ic_alloc(IOBUF);
    if (!ring)
        ring = (uint8_t *)ic_alloc(4096);
    if (!ic__fu_files)
        ic__fu_files = (struct fu_file *)ic_alloc(FU_FILES * sizeof(struct fu_file));
#ifdef IC_FU_HAS_PART
    if (!pbuf)
        pbuf = (uint32_t *)ic_alloc(BLOCK);
    if (!pbuf)
        return 0;
#endif
    return iobuf && ring && ic__fu_files;
}

/* the UI task: start a job. For J_CHECK and J_WRITE the file is ic__fu_files[file] (its path is made here). */
int ic__fu_start(uint32_t what, uint32_t file)
{
    ic__fu_step = ic__fu_block = ic__fu_prog = ic__fu_saving = ic__fu_cancel = ic__fu_done = 0;
    if (what == J_LIST)
        ic__fu_count = 0;
    else if (what != J_NAME)
        set_path(ic__fu_files[file].name);
    on_a_now = *(const volatile uint8_t *)IC_SS_SIDE_FLAG;
    dst_now = on_a_now ? (uint32_t)IC_FU_SIDE_B : (uint32_t)IC_FU_SIDE_A;
    backup_base = on_a_now ? (uint32_t)IC_FU_SIDE_A : (uint32_t)IC_FU_SIDE_B;
    ic__fu_to_b = on_a_now;                      /* writing to the side we are NOT on */
    job = what;
    return (int)(thread = ic_thread_start(fu_worker, 0, 8192));
}

#if !defined(IC_FU_IN_AREA) || defined(IC_FU_FROM_CARD)
/* its memory went back to the heap (loader.c fu_out): taken anew the next time it is opened */
void ic__fu_forget(void)
{
    iobuf = 0;
    ring = 0;
    ic__fu_files = 0;
#ifdef IC_FU_HAS_PART
    pbuf = 0;
#endif
}
#endif

/* the loader (in ui.tick), before an app is read in: chosen, a screen up, or the worker still in it? */
int ic__fu_in_use(void)
{
#ifdef IC_LOADER_SETUP
    if (ic__lw_asked)                            /* its screens are here too (loader_write.c) */
        return 1;
#endif
    return ic__fu_asked || ic__fu_screen || ic__fu_save_step || ic__thread_busy(thread);
}

#endif /* IC_FW_UPDATE */
