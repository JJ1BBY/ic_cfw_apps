# SPDX-License-Identifier: MIT
"""Makes MJTILES.BIN, the tile pictures of the mahjong module (design A: tile design by the owner
and the coordinator). Drawn on the PC with PIL at 4x and scaled down; the
kanji and the half-width katakana come from Noto Sans JP (SIL OFL 1.1) installed on this PC. Only
bitmaps go in the file; the font is not shipped.

File: "MJT3", u8 nhand, u8 nriver, u8 hand w, u8 hand h, u8 river w, u8 river h, u8 mid w, u8 mid h,
u8 nmid, u8 nkana (89), u8 small kana h (9), u8 large kana h (15) (16 bytes),
16 palette entries (u32 ARGB little endian), then nhand hand tiles and nriver river tiles, 4 bits a
pixel (then nmid mid-size hand tiles for the half-screen mode), rows from the top, 2 pixels a byte (high nibble first), each row padded to a whole byte.
Tiles 0..33 by kind, 34..36 the red 5m / 5p / 5s. After the pictures: the half-width katakana
0xA1..0xDF, 63 glyphs, then 26 voiced kana in one cell (ｳﾞ ｶﾞ..ﾎﾞ in the order of VOICED, then
ﾊﾟ..ﾎﾟ): 89 glyphs of 6 x 9 (1 byte a row), then 89 of 10 x 15 (2 bytes a row)."""
from __future__ import annotations

import argparse
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

IVORY, BORDER = (0xF4, 0xF1, 0xE6), (0x96, 0x8F, 0x82)
RED, BLUE, GREEN, BLACK = (0xC8, 0x28, 0x28), (0x1E, 0x5A, 0xB4), (0x1E, 0x82, 0x3C), (0x19, 0x19, 0x19)


def mix(a, b, t):
    return tuple(round(x + (y - x) * t) for x, y in zip(a, b))


# 16 colours: the six of the design and the edges between ivory and each ink
PALETTE = [IVORY, BORDER, RED, BLUE, GREEN, BLACK,
           mix(IVORY, RED, .33), mix(IVORY, RED, .66), mix(IVORY, BLUE, .33), mix(IVORY, BLUE, .66),
           mix(IVORY, GREEN, .33), mix(IVORY, GREEN, .66), mix(IVORY, BLACK, .25), mix(IVORY, BLACK, .5),
           mix(IVORY, BLACK, .75), mix(BORDER, BLACK, .5)]
HW, HH, RW, RH = 29, 42, 14, 19
MW, MH = 21, 30          # the hand in the half-screen mode
S = 4
KAN = "一二三四五六七八九"
# Noto Sans JP (SIL Open Font License 1.1, mods/mahjong/fonts/OFL-NotoSansJP.txt), installed on the
# PC; only bitmaps made from it go in the file, never the font
FONT = r"C:\Windows\Fonts\NotoSansJP-VF.ttf"
TILE_WEIGHT = 700          # bold reads best at tile size
KANA_WEIGHT = 600


def font(px, weight=TILE_WEIGHT):
    f = ImageFont.truetype(FONT, px)
    f.set_variation_by_axes([weight])
    return f


def glyph(d, ch, box, colour, scale=1.0):
    """ch centred in box (x0, y0, x1, y1), its height about scale * box height."""
    x0, y0, x1, y1 = box
    h = (y1 - y0) * scale
    f = font(max(4, int(h)))
    l, t, r, b = d.textbbox((0, 0), ch, font=f)
    w, gh = r - l, b - t
    k = min((x1 - x0) / max(w, 1), h / max(gh, 1), 1.6)
    if abs(k - 1) > .05:
        f = font(max(4, int(h * k)))
        l, t, r, b = d.textbbox((0, 0), ch, font=f)
        w, gh = r - l, b - t
    d.text(((x0 + x1 - w) / 2 - l, (y0 + y1 - gh) / 2 - t), ch, font=f, fill=colour)


def face(w, h):
    im = Image.new("RGB", (w * S, h * S), IVORY)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w * S - 1, h * S - 1], outline=BORDER, width=S)
    m = 3 * S                                 # 1 px border + 2 px margin
    return im, d, (m, m, w * S - m, h * S - m)


def circle(d, inner, fx, fy, r, colour):
    x0, y0, x1, y1 = inner
    cx, cy = x0 + (x1 - x0) * fx, y0 + (y1 - y0) * fy
    lw = max(S, r * .28)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=colour, width=int(lw))
    c = r * .32
    d.ellipse([cx - c, cy - c, cx + c, cy + c], fill=colour)


PIN = {1: [(.5, .5)], 2: [(.5, .27), (.5, .73)], 3: [(.25, .2), (.5, .5), (.75, .8)],
       4: [(.3, .27), (.7, .27), (.3, .73), (.7, .73)],
       5: [(.27, .22), (.73, .22), (.5, .5), (.27, .78), (.73, .78)],
       6: [(x, y) for y in (.2, .5, .8) for x in (.3, .7)],
       7: [(.22, .13), (.5, .24), (.78, .35)] + [(x, y) for y in (.62, .86) for x in (.3, .7)],
       8: [(x, y) for y in (.14, .38, .62, .86) for x in (.3, .7)],
       9: [(x, y) for y in (.18, .5, .82) for x in (.17, .5, .83)]}
PIN_R = {1: .36, 2: .2, 3: .16, 4: .17, 5: .15, 6: .14, 7: .12, 8: .105, 9: .105}


def stick(d, inner, fx, fy, hgt, colour):
    x0, y0, x1, y1 = inner
    cx, cy = x0 + (x1 - x0) * fx, y0 + (y1 - y0) * fy
    hh = (y1 - y0) * hgt / 2
    ww = (x1 - x0) * .09
    d.rounded_rectangle([cx - ww, cy - hh, cx + ww, cy + hh], radius=ww, fill=colour)
    d.line([cx - ww, cy, cx + ww, cy], fill=IVORY, width=S)   # the joint in the middle


def sou(d, inner, n, red):
    d_ = d
    G = RED if red else GREEN
    rows3 = (.2, .5, .8)
    if n == 1:
        x0, y0, x1, y1 = inner
        cx, w = (x0 + x1) / 2, x1 - x0
        d.ellipse([cx - w * .28, y0 + (y1 - y0) * .08, cx + w * .28, y0 + (y1 - y0) * .08 + w * .56], fill=RED)
        stick(d, inner, .5, .72, .45, GREEN)
        return
    if n == 8:   # the owner's M-over-W shape (2026-12-14)
        x0, y0, x1, y1 = inner
        w = x1 - x0
        lw = max(2 * S, int(w * .13))
        for (a, b), (c, d) in [((.16, .08), (.16, .44)), ((.84, .08), (.84, .44)), ((.30, .44), (.47, .08)),
                               ((.70, .44), (.53, .08)), ((.16, .56), (.16, .92)), ((.84, .56), (.84, .92)),
                               ((.30, .56), (.47, .92)), ((.70, .56), (.53, .92))]:
            d_.line([x0 + w * a, y0 + (y1 - y0) * b, x0 + w * c, y0 + (y1 - y0) * d], fill=G, width=lw)
        return
    spots = {2: [(.5, .27, G), (.5, .73, G)],
             3: [(.5, .27, G), (.3, .73, G), (.7, .73, G)],
             4: [(x, y, G) for y in (.27, .73) for x in (.3, .7)],
             5: [(x, y, G) for y in (.27, .73) for x in (.22, .78)] + [(.5, .5, RED if not red else RED)],
             6: [(x, y, G) for y in (.27, .73) for x in (.22, .5, .78)],
             7: [(.5, .14, RED)] + [(x, y, G) for y in (.47, .82) for x in (.22, .5, .78)],
             8: [(x, y, G) for y in (.27, .73) for x in (.15, .38, .62, .85)],
             9: [(x, y, RED if x == .5 else G) for y in rows3 for x in (.22, .5, .78)]}[n]
    hgt = {2: .4, 3: .4, 4: .4, 5: .4, 6: .4, 7: .28, 8: .4, 9: .26}[n]
    for fx, fy, c in spots:
        stick(d, inner, fx, fy, hgt, c)


def hand_tile(k, red=False, w=HW, h=HH):
    im, d, inner = face(w, h)
    x0, y0, x1, y1 = inner
    hgt = y1 - y0
    if k < 9:
        n = k + 1
        glyph(d, KAN[k], (x0, y0, x1, y0 + hgt * .5), RED if red else BLACK, .84)
        glyph(d, "萬", (x0, y0 + hgt * .5, x1, y1), RED, .84)
    elif k < 18:
        n = k - 8
        for i, (fx, fy) in enumerate(PIN[n]):
            r = (x1 - x0) * PIN_R[n] if n != 1 else hgt * .36 * .62
            colour = RED if red or n == 1 or (n == 5 and i == 2) else BLUE
            circle(d, inner, fx, fy, r, colour)
    elif k < 27:
        sou(d, inner, k - 17, red)
    elif k < 31:
        glyph(d, "東南西北"[k - 27], inner, BLACK, .62)
    elif k == 31:
        w, h = x1 - x0, hgt
        d.rectangle([x0 + w * .18, y0 + h * .2, x1 - w * .18, y1 - h * .2], outline=BLUE, width=int(S * 1.5))
    elif k == 32:
        glyph(d, "發", inner, GREEN, .62)
    else:
        glyph(d, "中", inner, RED, .62)
    return im


def river_tile(k, red=False):
    im, d, inner = face(RW, RH)
    x0, y0, x1, y1 = inner
    if k < 9:
        glyph(d, KAN[k], (x0 - S, y0, x1 + S, y1), RED, .95)
    elif k < 27:
        colour = BLUE if k < 18 else GREEN
        if red:
            colour = RED
        n = k % 9 + 1
        glyph(d, str(n), (x0 - S, y0 - S, x1 - S, y1), colour, 1.0)
        if k < 18:
            d.rectangle([x1 - 3 * S + S, y1 - 3 * S + S, x1 + S - 1, y1 + S - 1], fill=colour)
        else:
            d.rectangle([x1 - 2 * S + S, y1 - 5 * S + S, x1 + S - 1, y1 + S - 1], fill=colour)
    elif k < 31:
        glyph(d, "東南西北"[k - 27], (x0 - S, y0, x1 + S, y1), BLACK, .85)
    elif k == 31:
        w, h = x1 - x0, y1 - y0
        d.rectangle([x0 + w * .1, y0 + h * .15, x1 - w * .1, y1 - h * .15], outline=BLUE, width=S)
    elif k == 32:
        glyph(d, "發", (x0 - S, y0, x1 + S, y1), GREEN, .85)
    else:
        glyph(d, "中", (x0 - S, y0, x1 + S, y1), RED, .85)
    return im


def quantise(im, w, h):
    small = im.resize((w, h), Image.LANCZOS)
    px = small.load()
    out = []
    for y in range(h):
        for x in range(w):
            c = px[x, y]
            out.append(min(range(16), key=lambda i: sum((a - b) ** 2 for a, b in zip(c, PALETTE[i]))))
    # the border stays the border colour
    for x in range(w):
        out[x] = out[(h - 1) * w + x] = 1
    for y in range(h):
        out[y * w] = out[y * w + w - 1] = 1
    return out


# hand tiles drawn mirror-symmetric (the owner, 2026-12-14): the left half is kept and mirrored
# about the centre column (x' = 2 * 14 - x on a 29 px tile); 3p and 7p are diagonal by design.
# Glyph tiles (kanji, winds, hatsu, chun) cannot be mirrored: their ink is centred instead.
SYMMETRIC = {k for k in range(9, 18) if k not in (11, 15)} | set(range(18, 27)) | {31, 35, 36}


def mirror(idx, w, h):
    c = w // 2
    out = list(idx)
    for y in range(h):
        for x in range(c):
            out[y * w + 2 * c - x] = idx[y * w + x]
    return out


def centre_ink(idx, w, h):
    """Shift the inside of the face so that the ink's left and right margins differ by at most 1."""
    cols = [x for x in range(1, w - 1) if any(idx[y * w + x] != 0 for y in range(1, h - 1))]
    if not cols:
        return idx
    left, right = cols[0], (w - 1) - cols[-1]
    shift = (right - left) // 2
    if not shift:
        return idx
    out = list(idx)
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            sx = x - shift
            out[y * w + x] = idx[y * w + sx] if 1 <= sx < w - 1 else 0
    return out


def ink_margins(idx, w, h):
    cols = [x for x in range(1, w - 1) if any(idx[y * w + x] != 0 for y in range(1, h - 1))]
    return cols[0], (w - 1) - cols[-1]


def pack(idx, w, h):
    b = bytearray()
    for y in range(h):
        row = idx[y * w:(y + 1) * w] + ([0] if w % 2 else [])
        for i in range(0, len(row), 2):
            b.append(row[i] << 4 | row[i + 1])
    return bytes(b)


def picture_set(w, h):
    s = [quantise(hand_tile(k, False, w, h), w, h) for k in range(34)] + \
        [quantise(hand_tile(k, True, w, h), w, h) for k in (4, 13, 22)]
    return [mirror(t, w, h) if i in SYMMETRIC else t if i in (11, 15) else centre_ink(t, w, h) for i, t in enumerate(s)]


def tiles(mid=False):
    hand = picture_set(HW, HH)
    river = [quantise(river_tile(k), RW, RH) for k in range(34)] + \
            [quantise(river_tile(k, True), RW, RH) for k in (4, 13, 22)]
    if mid:
        return hand, river, picture_set(MW, MH)
    return hand, river


# ---- half-width katakana (JIS X 0201 0xA1..0xDF = U+FF61..U+FF9F, 63 glyphs) ----
# two sets next to the SDK's 5x7 letters: 6 x 9 (scale 1, 7 apart: 5 x 8 was not readable on the
# emulator's screen) and 10 x 15 (scale 2, 12 apart like the letters); taller than the letters so
# that the voiced marks stay readable
KANA = "".join(chr(c) for c in range(0xFF61, 0xFFA0))
KSMALL, KLARGE = (6, 9), (10, 15)


def kana_glyph(ch, w, h, threshold):
    f = font(100, KANA_WEIGHT)
    im = Image.new("L", (60, 130), 0)
    ImageDraw.Draw(im).text((5, 0), ch, font=f, fill=255)
    # the half-width em box in this picture: x 5..55, y 14..110 (the ink of the set lies inside)
    g = im.crop((5, 14, 55, 110)).resize((w, h), Image.BOX if w < 8 else Image.LANCZOS)
    return [1 if g.getpixel((x, y)) > threshold else 0 for y in range(h) for x in range(w)]


# voiced kana in one cell (the owner, 2026-12-14): the base glyph with the mark of ﾞ / ﾟ moved to the
# cell's top right, and a 1-pixel clear edge cut around the mark so that it does not run into the base
VOICED = "ｳｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾊﾋﾌﾍﾎ"          # + ﾞ (21)
SEMI = "ﾊﾋﾌﾍﾎ"                            # + ﾟ (5)
COMPOSED = [(b, "ﾞ") for b in VOICED] + [(b, "ﾟ") for b in SEMI]


def compose(base, mark, w, h):
    pts = [(x, y) for y in range(h) for x in range(w) if mark[y * w + x]]
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    x1 = max(p[0] for p in pts)
    dx, dy = (w - 1) - x1, -y0
    moved = {(x + dx, y + dy) for x, y in pts}
    halo = {(x + a, y + b) for x, y in moved for a in (-1, 0, 1) for b in (-1, 0, 1)} - moved
    out = list(base)
    for x, y in halo:
        if 0 <= x < w and 0 <= y < h:
            out[y * w + x] = 0
    for x, y in moved:
        if 0 <= x < w and 0 <= y < h:
            out[y * w + x] = 1
    return out


def kana_sets():
    small = [kana_glyph(c, *KSMALL, 100) for c in KANA]
    large = [kana_glyph(c, *KLARGE, 100) for c in KANA]
    ix = {c: i for i, c in enumerate(KANA)}
    small += [compose(small[ix[b]], small[ix[m]], *KSMALL) for b, m in COMPOSED]
    large += [compose(large[ix[b]], large[ix[m]], *KLARGE) for b, m in COMPOSED]
    return small, large


def pack_bits(bits, w, h):
    out = bytearray()
    for y in range(h):
        v = 0
        for x in range(w):
            v |= bits[y * w + x] << (15 - x)
        out += bytes([v >> 8]) if w <= 8 else struct.pack(">H", v)
    return bytes(out)


def build() -> bytes:
    hand, river, middle = tiles(True)
    small, large = kana_sets()
    out = bytearray(b"MJT3" + struct.pack("<BBBBBBBBBBBB", len(hand), len(river), HW, HH, RW, RH, MW, MH, len(middle),
                                          len(small), KSMALL[1], KLARGE[1]))
    for c in PALETTE:
        out += struct.pack("<I", 0xFF000000 | c[0] << 16 | c[1] << 8 | c[2])
    for t in hand:
        out += pack(t, HW, HH)
    for t in river:
        out += pack(t, RW, RH)
    for t in middle:
        out += pack(t, MW, MH)
    for g in small:                       # 1 byte a row, bit 7 = the left pixel
        out += pack_bits(g, *KSMALL)
    for g in large:                       # 2 bytes a row (big endian), bit 15 = the left pixel
        out += pack_bits(g, *KLARGE)
    return bytes(out)


def sheet(path: Path, zoom=3):
    """A picture of every tile as the file holds them (to check by eye)."""
    hand, river = tiles()
    im = Image.new("RGB", (37 * (HW + 2) * zoom // 2 + 10, (HH + RH + 8) * 2 * zoom), (0, 0, 0))
    for i, t in enumerate(hand):
        x0, y0 = (i % 19) * (HW + 2), (i // 19) * (HH + 4)
        for j, v in enumerate(t):
            im.putpixel(((x0 + j % HW) * zoom // 1, (y0 + j // HW) * zoom), PALETTE[v]) if False else None
        tile = Image.new("RGB", (HW, HH))
        tile.putdata([PALETTE[v] for v in t])
        im.paste(tile.resize((HW * zoom, HH * zoom), Image.NEAREST), (x0 * zoom, y0 * zoom))
    for i, t in enumerate(river):
        x0, y0 = (i % 19) * (RW + 2), 2 * (HH + 4) + (i // 19) * (RH + 3)
        tile = Image.new("RGB", (RW, RH))
        tile.putdata([PALETTE[v] for v in t])
        im.paste(tile.resize((RW * zoom, RH * zoom), Image.NEAREST), (x0 * zoom, y0 * zoom))
    im.save(path)


OFL = Path(__file__).resolve().parents[2] / "mods" / "mahjong" / "fonts" / "OFL-NotoSansJP.txt"


# the owner, 2026-12-25: whoever transmits with it files the change application
SENDING = """
Your station licence (Japan): to write this firmware to a real radio and use an
application that can transmit, as this one can, your radio station needs the change
application (musenkyoku no henko shinsei) first. Each user files it for their own radio.

After your own riichi the drawn tile is discarded by itself, also at a table over the air
(then the radio transmits by itself, until the hand ends). It stops and asks when you can
win or make a closed kan. Touch [AUTO: ON] to turn it off for the hand and discard by
yourself (touch again: on). The next riichi has it on again.

The table over the air (DV, FM, FT4) sends only while the radio would transmit on the
frequency it receives on: not in split, duplex or a satellite mode. The table's screen
then says "CANNOT SEND: TX IS NOT ON THE RX FREQUENCY (SPLIT, DUP)".
IC-9700: turn dualwatch (on in a new radio) and the satellite mode off first; with either
on it does not send. The game never changes these settings.
"""
# The FM path's frequencies, from Japan's band plan only (the owner's
# information of 2026-12-20). The module never sets the frequency.
FREQ_JP = """
FM path (1200 bps AFSK) - frequencies: JAPAN'S BAND PLAN ONLY
  These are for Japan. In any other country follow that country's rules and band plan.
  Check the current band plan before you transmit. The module never sets the frequency:
  tune the radio yourself.
  FM 1200 bps AFSK is wider than 3 kHz: only in the segments for all emission types
  with no note in the band plan, not in narrow-band or no-data segments:
    28 MHz   29.00-29.30 MHz
    50 MHz   51.00-54.00 MHz (not 51.00 itself: the calling frequency)
    144 MHz  144.60-144.70 MHz (narrow; APRS uses 144.660 and 144.640)
    430 MHz  431.00-431.40 MHz (APRS uses 431.040 and 431.060)
    1200 MHz 1273-1290, 1293-1295.8, 1296.2-1299 MHz (1295.00 is the calling frequency)
  Between IC-705s, 431.00-431.40 MHz first (away from 431.040 and 431.060).
  Keep off 144.660 and 431.040: APRS runs there all the time.
"""


def readme() -> bytes:
    """MJREADME.TXT for the card, next to MJTILES.BIN: what the files are, and the font's license."""
    head = ("MAHJONG module files, in the card's folder IC-705, IC-7300 or IC-9700 (the radio's name)\r\n"
            "  MJTILES.BIN  tile pictures (design A) and half-width katakana, made by tools/mahjong/tiles.py\r\n"
            "  MJSAVE.BIN   the game in progress;  MJHISC.BIN  the top 10;  MAHJONG.SET  the rules\r\n"
            + SENDING.replace("\n", "\r\n") + FREQ_JP.replace("\n", "\r\n") + "\r\n"
            "The font license below is mods/mahjong/fonts/OFL-NotoSansJP.txt in the source.\r\n\r\n")
    return head.encode("ascii") + OFL.read_text(encoding="utf-8").replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii")


def kana_sheet(path: Path, zoom=4):
    small, large = kana_sets()
    im = Image.new("L", (89 * 12 * zoom // 2 + 20, 60 * zoom // 2), 0)
    for i, (a, b) in enumerate(zip(small, large)):
        for y in range(9):
            for x in range(6):
                if a[y * 6 + x]:
                    im.paste(255, ((i * 6 + x) * zoom // 2 * 1, y * zoom // 2, (i * 6 + x + 1) * zoom // 2, (y + 1) * zoom // 2))
        for y in range(15):
            for x in range(10):
                if b[y * 10 + x]:
                    im.paste(255, ((i * 12 + x) * zoom // 4 * 1 + 0, 6 * zoom + y * zoom // 4 * 1, (i * 12 + x + 1) * zoom // 4, 6 * zoom + (y + 1) * zoom // 4))
    im.save(path)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("out", type=Path)
    ap.add_argument("--sheet", type=Path)
    a = ap.parse_args()
    data = build()
    a.out.write_bytes(data)
    a.out.with_name("MJREADME.TXT").write_bytes(readme())   # mods/mahjong/data/ holds the committed pair
    print(f"{a.out}: {len(data)} bytes, and MJREADME.TXT")
    if a.sheet:
        sheet(a.sheet)
        kana_sheet(a.sheet.with_name(a.sheet.stem + "_kana.png"))
