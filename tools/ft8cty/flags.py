"""Flags for the FT8 module's country column. MIT.

    python -m tools.ft8cty.flags FLAGDIR OUT.bin [--sheet SHEET.png] [--rsvg PATH]

FLAGDIR is flag-icons' flags/4x3 folder (lipis/flag-icons, MIT; the SVGs are
not kept in Git: work/flags/). Each flag of tools/ft8cty/flags.csv is drawn
by rsvg-convert (librsvg, used as a tool) at 8 times the size, made 16 x 11 by
averaging, and all flags together are reduced to one palette of 16 colours
(so that the overlay's colour table of 256 gets at most 16 more).

OUT.bin, little-endian:
  "FLG1", u16 flags, u8 width (16), u8 height (11)
  16 * u32 palette, 0xAARRGGBB (alpha 0xFF)
  per flag: 8 bytes of name (NUL-padded, e.g. "jp", "gb-eng"; tools/ft8cty/make.py
      matches them with flags.csv), then 88 bytes of pixels, two a byte,
      the left pixel in the low four bits, rows from the top
The order of the flags is the sorted order of their names; flag_index()
gives the index of a flag-icons name.
"""
from __future__ import annotations

import argparse
import csv
import io
import struct
import subprocess
from pathlib import Path

from PIL import Image

W, H, COLORS, SCALE = 16, 11, 16, 8
FIXED = [0x000000, 0xFFFFFF, 0xD52B1E, 0x8D153A,   # black, white, red, maroon
         0xFF9933, 0xFCD116, 0x009B3A, 0x00573F,   # saffron / orange, yellow, green, dark green
         0x0038A8, 0x012169, 0x74ACDF, 0x1E5AA8,   # blue, navy, sky blue, mid blue
         0xA0A0A0, 0x8B5A2B, 0xD8D8D8, 0xC09A3C]   # grey, brown, silver, gold (emblems)
CSV = Path(__file__).resolve().parent / "flags.csv"
RSVG = Path("C:/msys64/mingw64/bin/rsvg-convert.exe")


def table(path: Path = CSV) -> dict[str, str]:
    """primary prefix -> flag-icons name, or "" for no flag."""
    lines = [ln for ln in path.read_text(encoding="utf-8").splitlines() if ln and not ln.startswith("#")]
    rows = list(csv.reader(lines))[1:]
    return {r[0]: ("" if r[1] == "-" else r[1]) for r in rows}


def names(path: Path = CSV) -> list[str]:
    return sorted({f for f in table(path).values() if f})


def render(svg: Path, rsvg: Path = RSVG) -> Image.Image:
    # both -w and -h: the 4:3 flag is stretched to 16:11 (rsvg-convert keeps the ratio only when asked)
    png = subprocess.run([str(rsvg), "-w", str(W * SCALE), "-h", str(H * SCALE), str(svg)],
                         capture_output=True, check=True).stdout
    img = Image.open(io.BytesIO(png)).convert("RGBA")
    if img.size != (W * SCALE, H * SCALE):
        img = img.resize((W * SCALE, H * SCALE), Image.LANCZOS)
    bg = Image.new("RGBA", img.size, (0, 0, 0, 255))
    return Image.alpha_composite(bg, img).convert("RGB").resize((W, H), Image.BOX)


def build(flagdir: Path, rsvg: Path = RSVG) -> tuple[list[int], list[tuple[str, bytes]], list[Image.Image]]:
    """(palette, [(name, 88 bytes)], the small images in the palette's colours)."""
    ns = names()
    small = [render(flagdir / f"{n}.svg", rsvg) for n in ns]
    mosaic = Image.new("RGB", (W, H * len(small)))
    for i, im in enumerate(small):
        mosaic.paste(im, (0, H * i))
    # a fixed palette of the colours flags use (a median cut over all flags lost black, sky blue and
    # saffron, 2026-12-12); each pixel takes the nearest (green weighted, as the eye)
    palette = [0xFF000000 | c for c in FIXED]
    pal = [v for c in FIXED for v in (c >> 16, c >> 8 & 0xFF, c & 0xFF)]
    q = Image.new("P", mosaic.size)
    src = mosaic.load()
    qp = q.load()
    for y in range(mosaic.size[1]):
        for x in range(W):
            r, g, b = src[x, y]
            qp[x, y] = min(range(COLORS), key=lambda i: 2 * (r - pal[3 * i]) ** 2 + 4 * (g - pal[3 * i + 1]) ** 2
                           + 3 * (b - pal[3 * i + 2]) ** 2)
    px = qp
    flags, shown = [], []
    for i, n in enumerate(ns):
        data = bytearray()
        out = Image.new("RGB", (W, H))
        for y in range(H):
            for x in range(0, W, 2):
                a, b = px[x, H * i + y], px[x + 1, H * i + y]
                data.append(a | b << 4)
                for xx, c in ((x, a), (x + 1, b)):
                    out.putpixel((xx, y), (pal[3 * c], pal[3 * c + 1], pal[3 * c + 2]))
        flags.append((n, bytes(data)))
        shown.append(out)
    return palette, flags, shown


def pack(palette: list[int], flags: list[tuple[str, bytes]]) -> bytes:
    b = bytearray(b"FLG1" + struct.pack("<HBB", len(flags), W, H))
    b += struct.pack(f"<{COLORS}I", *palette)
    for n, data in flags:
        b += n.encode()[:8].ljust(8, b"\0") + data
    return bytes(b)


def sheet(flags: list[tuple[str, bytes]], shown: list[Image.Image], path: Path, originals: list[Image.Image] | None = None) -> None:
    """All flags on black: each at its real size with the 1-pixel frame the module draws, and 6 times
    larger with its name (to look at), as the band's rows would show them."""
    from PIL import ImageDraw
    cols, cw, ch = 8, 150, 80
    rows = (len(flags) + cols - 1) // cols
    img = Image.new("RGB", (cols * cw, rows * ch), (0, 0, 0))
    d = ImageDraw.Draw(img)
    for i, ((n, _), im) in enumerate(zip(flags, shown)):
        x, y = (i % cols) * cw + 6, (i // cols) * ch + 6
        d.rectangle((x - 1, y - 1, x + W, y + H), outline=(0x4A, 0x48, 0x4A))      # IC_COL_FRAME, as the module
        img.paste(im, (x, y))
        big = im.resize((W * 6, H * 6), Image.NEAREST)
        img.paste(big, (x + 26, y))
        d.text((x, y + 20), n, fill=(255, 255, 255))
    img.save(path)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("flagdir", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--sheet", type=Path)
    ap.add_argument("--rsvg", type=Path, default=RSVG)
    a = ap.parse_args()
    palette, flags, shown = build(a.flagdir, a.rsvg)
    a.out.write_bytes(pack(palette, flags))
    print(f"{len(flags)} flags, {len(pack(palette, flags))} bytes; palette " + " ".join(f"{c & 0xFFFFFF:06X}" for c in palette))
    if a.sheet:
        sheet(flags, shown, a.sheet)


if __name__ == "__main__":
    main()
