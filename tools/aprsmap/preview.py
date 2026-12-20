# SPDX-License-Identifier: MIT
"""PC preview of the map as the module draws it (mods/aprs/src/map_draw.c through
tests/host/map_host.c), to a PNG:

    python -m tools.aprsmap.preview MAP.BIN --at 35.6812,139.7671 --zoom 4 --names en -o out.png

The lines are the module's own drawing. The labels are placed here as the module will place
them (the first free place of right, left, above, below; bigger places first), but drawn with a
Windows font: on the radio they are the radio's own font (ic_text, ic_text_sjis), so sizes differ
a little. --names: en (English or romanised), ja (Japanese, kanji), none."""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from . import fmt as F

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "mods" / "aprs" / "src"
FONT = Path("C:/Windows/Fonts/meiryo.ttc")
SIZE = {F.MAP_C_CITY: 17, F.MAP_C_SUBURB: 14, F.MAP_C_STATION: 13, F.MAP_C_LOCAL: 12}
INK = {F.MAP_C_CITY: (255, 255, 255), F.MAP_C_SUBURB: (215, 215, 215), F.MAP_C_STATION: (160, 220, 255),
       F.MAP_C_LOCAL: (160, 160, 160)}


def build(dest: Path) -> Path:
    exe = dest / ("map_host.exe" if sys.platform == "win32" else "map_host")
    subprocess.run([sys.executable, "-m", "ziglang", "cc", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(SRC),
                    "-o", str(exe), str(ROOT / "tests" / "host" / "map_host.c"), str(SRC / "map_draw.c"),
                    str(SRC / "aprs_geo.c")], check=True)
    return exe


def draw(exe: Path, mapfile: Path, lat: float, lon: float, z: int, w: int = 480, h: int = 272):
    """(PIL image of the lines, labels [(x, y, cls, en, ja)], end fields)."""
    with tempfile.TemporaryDirectory() as d:
        ppm = Path(d) / "o.ppm"
        out = subprocess.run([str(exe), "draw", str(mapfile), str(round(lat * 1e7)), str(round(lon * 1e7)), str(z),
                              str(w), str(h), str(ppm)], capture_output=True, text=True, check=True).stdout
        img = Image.open(ppm).convert("RGB")
        img.load()
    labels, end = [], {}
    for line in out.splitlines():
        p = line.split()
        if p[0] == "label":
            en = b"" if p[4] == "-" else bytes.fromhex(p[4])
            ja = b"" if p[5] == "-" else bytes.fromhex(p[5])
            labels.append((int(p[1]), int(p[2]), int(p[3]), en.decode("ascii", "replace"), ja.decode("cp932", "replace")))
        elif p[0].startswith("end"):
            end = dict(kv.split("=") for kv in line.split("\t")[1:])
        elif p[0] == "error":
            raise RuntimeError(line)
    return img, labels, end


def place(labels, names: str, img: Image.Image, keep_out=()):
    """Greedy: bigger places first; each tries right, left, above, below its point; a label that
    would touch one already placed (or a box in keep_out) is left out (its point stays)."""
    d = ImageDraw.Draw(img)
    boxes = [tuple(b) for b in keep_out]
    order = sorted(labels, key=lambda l: l[2])
    placed = 0
    for x, y, cls, en, ja in order:
        d.rectangle((x - 1, y - 1, x + 1, y + 1), fill=INK[cls])
        text = en if names == "en" else ja if names == "ja" else ""
        if not text:
            continue
        font = ImageFont.truetype(str(FONT), SIZE[cls])
        l, t, r, b = d.textbbox((0, 0), text, font=font)
        tw, th = r - l, b - t
        for bx, by in ((x + 4, y - th // 2), (x - 4 - tw, y - th // 2), (x - tw // 2, y - th - 4), (x - tw // 2, y + 4)):
            box = (bx, by, bx + tw, by + th)
            if box[0] < 0 or box[1] < 0 or box[2] >= img.width or box[3] >= img.height:
                continue
            if any(box[0] < c[2] + 2 and c[0] < box[2] + 2 and box[1] < c[3] + 2 and c[1] < box[3] + 2 for c in boxes):
                continue
            boxes.append(box)
            d.text((bx - l, by - t), text, font=font, fill=INK[cls])
            placed += 1
            break
    return placed


def finish(img: Image.Image, end: dict, attr: str = "(c) OpenStreetMap contributors"):
    """The scale bar (bottom left) and the credit (bottom right), as the module will put them."""
    d = ImageDraw.Draw(img)
    px, m = int(end["scale_px"]), int(end["scale_m"])
    y = img.height - 10
    d.line((8, y, 8 + px, y), fill=(255, 255, 255), width=2)
    d.line((8, y - 4, 8, y), fill=(255, 255, 255), width=2)
    d.line((8 + px, y - 4, 8 + px, y), fill=(255, 255, 255), width=2)
    text = f"{m // 1000} km" if m >= 1000 else f"{m} m"
    f = ImageFont.truetype(str(FONT), 11)
    d.text((12, y - 17), text, font=f, fill=(255, 255, 255))
    l, t, r, b = d.textbbox((0, 0), attr, font=f)
    d.text((img.width - (r - l) - 4, img.height - (b - t) - 6), attr, font=f, fill=(200, 200, 200))
    return [(4, y - 18, 8 + px + 40, img.height - 1), (img.width - (r - l) - 6, img.height - (b - t) - 8, img.width - 1,
                                                          img.height - 1)]


def main(argv=None) -> None:
    ap = argparse.ArgumentParser(description="PC preview of MAP.BIN")
    ap.add_argument("map", type=Path)
    ap.add_argument("--at", required=True, help="LAT,LON of the centre")
    ap.add_argument("--zoom", type=int, default=4)
    ap.add_argument("--names", choices=("en", "ja", "none"), default="en")
    ap.add_argument("-o", "--out", type=Path, required=True)
    a = ap.parse_args(argv)
    lat, lon = (float(v) for v in a.at.split(","))
    with tempfile.TemporaryDirectory() as d:
        exe = build(Path(d))
        img, labels, end = draw(exe, a.map, lat, lon, a.zoom)
    keep = finish(img, end)
    n = place(labels, a.names, img, keep)
    img.save(a.out)
    print(f"{a.out}: {end}, labels {n}/{len(labels)}")


if __name__ == "__main__":
    main()
