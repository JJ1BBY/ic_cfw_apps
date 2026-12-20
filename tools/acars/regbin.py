# SPDX-License-Identifier: MIT
"""Makes the card's C:\\IC-705\\ACARS\\REG.BIN for the ACARS RX List module: the table of
aircraft nationality marks and the flags they show (mods/acars/src/ac_reg.h has the format).

    python -m tools.acars.regbin MARKS.csv FLAGS.BIN OUT/REG.BIN

MARKS.csv: lines `mark,flag,digits` (# lines and the heading line are skipped): the mark
without its hyphen (A-Z 0-9, 1 to 5 characters), a flag-icons name ("jp") or "-" for no flag,
and digits (0, or: the mark fits only when exactly that many digits follow it).
FLAGS.BIN: what tools/ft8cty/flags.py makes from flag-icons (MIT) for FT8, "FLG1": the same
16 x 11 pictures in the same 16 colours. A name that is not in it gets no flag (printed).
The pictures are not kept in Git; nor is REG.BIN."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

W, H, PIC = 16, 11, 88


def read_flags(data: bytes) -> tuple[list[int], dict[str, bytes]]:
    """FT8's FLAGS.BIN: the palette and name -> 88 bytes of pixels."""
    if data[:4] != b"FLG1":
        raise ValueError("not a FLG1 file")
    n, w, h = struct.unpack_from("<HBB", data, 4)
    if (w, h) != (W, H):
        raise ValueError(f"flags of {w} x {h}, not {W} x {H}")
    pal = list(struct.unpack_from("<16I", data, 8))
    pics, at = {}, 8 + 64
    for _ in range(n):
        pics[data[at:at + 8].rstrip(b"\0").decode("ascii")] = data[at + 8:at + 8 + PIC]
        at += 8 + PIC
    return pal, pics


def read_marks(text: str) -> list[tuple[str, str, int]]:
    rows = []
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#") or line.startswith("mark,"):
            continue
        mark, flag, digits = (line.split(",") + ["0"])[:3]
        mark = mark.strip().upper().replace("-", "")
        if not (1 <= len(mark) <= 5 and mark.isascii() and mark.isalnum()):
            raise ValueError(f"mark {mark!r}")
        rows.append((mark, flag.strip(), int(digits or 0)))
    # the first entry that fits is taken: longer marks first, and of two the same, the one with digits
    return sorted(rows, key=lambda r: (-len(r[0]), r[2] == 0, r[0]))


def build(marks: list[tuple[str, str, int]], pal: list[int], pics: dict[str, bytes]) -> tuple[bytes, list[str]]:
    used = sorted({f for _, f, _ in marks if f != "-" and f in pics})
    missing = sorted({f for _, f, _ in marks if f != "-" and f not in pics})
    if len(marks) > 0xFFFF or len(used) > 255:
        raise ValueError("too many entries or flags")
    out = bytearray(b"ARG1" + struct.pack("<HH", len(marks), len(used)) + struct.pack("<16I", *pal))
    for mark, flag, digits in marks:
        out += mark.encode("ascii").ljust(5, b"\0") + bytes([digits, used.index(flag) if flag in used else 0xFF, 0])
    for f in used:
        out += pics[f]
    return bytes(out), missing


def lookup(reg_bin: bytes, addr: str) -> int:
    """Python's own version of ac_reg_flag (for the tests): the flag's number or -1."""
    n = struct.unpack_from("<H", reg_bin, 4)[0]
    r = ""
    for c in addr[:7].upper():
        if c.isascii() and c.isalnum():
            r += c
        elif c not in ".- ":
            return -1
    for k in range(n):
        e = reg_bin[72 + 8 * k:80 + 8 * k]
        mark = e[:5].rstrip(b"\0").decode("ascii")
        if not mark or not r.startswith(mark):
            continue
        rest = r[len(mark):]
        if e[5] and not (len(rest) == e[5] and rest.isdigit()):
            continue
        return -1 if e[6] == 0xFF else e[6]
    return -1


def main(argv: list[str]) -> int:
    if len(argv) != 4:
        print(__doc__)
        return 2
    marks = read_marks(Path(argv[1]).read_text(encoding="utf-8"))
    pal, pics = read_flags(Path(argv[2]).read_bytes())
    data, missing = build(marks, pal, pics)
    out = Path(argv[3])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(f"{out}: {len(data)} bytes, {len(marks)} marks, {struct.unpack_from('<H', data, 6)[0]} flags")
    if missing:
        print("no picture in FLAGS.BIN (shown without a flag):", " ".join(missing))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
