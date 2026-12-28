"""The loader with "start the other side by holding POWER" (MIT, tools/ic705mod/LICENSE).

    python -m tools.ic705mod.sideloader --dat your.dat --out work/out/loader.dat --i-know-there-is-no-spare-loader

Takes a DAT (the stock one, or a mod.dat of the harness) and writes another whose first 64 KB, the loaders,
also hold core/src/side_loader.c. No other tool calls this: every normal build keeps the stock loaders byte
for byte. the design notes has the design, the measurements and the dangers: THE LOADERS HAVE
NO SPARE COPY, so a power cut while they are written, or a mistake in them, leaves a radio that starts nothing
until its flash chip is written from outside.

What changes in the user's own loaders, and nothing else (bits are only cleared, so it could be put in without
an erase):
  one bit        of the first stage's last jump, which then takes the word behind the one it took
  that word      erased flash (0xFF) before: the address of this project's stub
  PAYLOAD_AT..   the stub and the code, erased flash before
No byte of Icom's is in this file: the places are checked in the user's DAT by their addresses and lengths.
The output is derived from Icom's firmware: keep it in work/, never in Git, never give it to anyone.
"""
from __future__ import annotations

import argparse
import dataclasses
import hashlib
import re
import struct
import sys
import tempfile
from pathlib import Path

from . import build as B
from . import harness as H

SIZE = 0x10000                      # the loaders' block; the program follows
STAGE2, RAM, FLASH = 0x4000, 0x20004000, 0x18000000
PAYLOAD_AT = 0x1000                 # in the 15 KB of erased flash between the two stages
JUMP, JUMP_NEXT = 0xE51FF004, 0xE51FF000    # LDR PC, [PC, #-4] and [PC, #0]: the next word, the one after it
PROGRAM = 0x20005000                # where the second stage unpacks a side
VERSION_AT = 0xF00                  # in stage 2: the version mark; the program also uses RAM from +0xF20 on
SOURCE = H.ROOT / "core" / "src" / "side_loader.c"


@dataclasses.dataclass(frozen=True)
class Loader:
    """One radio's loader: from the design notes, ic7300-analysis.md, ic9700-analysis.md."""
    sha256: str                     # of the 64 KB this was made for
    jump: int                       # the first stage's last instruction (offset); its target word follows
    entry: int                      # that word: the second stage's start in RAM
    length: int                     # what the first stage copies of the second
    call: int                       # the BL to `choose`, both in RAM addresses
    choose: int
    side_a: int
    side_b: int
    mark: int                       # flash offset of the side mark
    head: int                       # bytes before a side's packed stream (its length is the last word of them)
    max_program: int
    key: tuple[int, int]            # POWER: port, bit (low = pressed)
    lamp: tuple[int, int] | None    # None: no lamp on a pin of this CPU
    cmncr: int = 0                  # more CMNCR bits for the switch's own transfers


LOADERS: dict[str, Loader] = {
    "ic705": Loader("8c55e7f49477985f994e79d83b111048ace533bfacce70a62ef80a6543d732db", 0x144, 0x20004840, 0x9BC, 0x20004944, 0x200045F4,
                    0x010000, 0x600000, 0xBF0000, 8, 0x9F0000, (8, 7), (10, 3)),
    "ic9700": Loader("9b44bb7c52755e430d87fb91201104eab1458fb3243de522ea31f55d780eb290", 0x130, 0x20004808, 0x890, 0x20004840, 0x200045B8,
                     0x010000, 0x800000, 0xFF0000, 8, 0x9F0000, (1, 5), (8, 8)),
    "ic7300": Loader("b2ceddd6d7ead39b7e20645dd1ef168482ba5fcf19b0ed53d47b70fe5628252a", 0x130, 0x200045D0, 0x650, 0x20004600, 0x20004374,
                     0x010000, 0x400000, 0x7F0000, 4, 0x9F0000, (1, 7), None,
                     0x20),         # CPHAR: with it, CMNCR is what the radio's own update uses (0x20024CD0)
}


# The newest stock version known to take a mod's DAT. It and the older ones may update the firmware, as a mod may; a
# newer one, such as the IC-9700's 1.60 or a version nobody here has seen, may not (side_loader.c guard()). A radio that
# is not here has no guard.
TAKES_A_MOD = {"ic7300": "1.43", "ic9700": "1.50"}
# What the radio shows when it stops an update: the owner's words (2026-12-26). The stock notice has five lines of up to 16
# wide letters. A line with a letter that the radio's font lacks is not drawn at all: the IC-7300's has 237 kanji and
# neither SAKU nor KEN of "taisaku" and "kenshutsu", so its text says "unknown firmware", which is all it stops.
TEXT = {
    "ic7300": ("書込み中止", "不明なファームウェアです。", "CFWが書き込めなくなります。", "電源を入れ直してください。", ""),
    "ic9700": ("書込み中止", "対策ファームウェアを", "検出しました。", "CFWが書き込めなくなります。", "電源を入れ直してください。"),
}
# The second line of the stock notices, by numbers made from its 32 bytes: the XOR of the first two words, line_sum()
LINE_XOR, LINE_SUM = 0xc0002f02, 0x151d2a3b
# The update's loop over the 64 KB blocks, in the same way: which bits count of the nine words around the call of the
# compare (from six before it to two behind it; a branch counts without where it goes), the XOR of the two words before
# the call, and line_sum() of the nine. No word of the stock firmware is kept here.
SHAPE = (0xFF000000, 0xFFFFFFFF, 0xFF000000, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFE000000, 0xFFFFFFFF, 0xFF000000)
SHAPE_XOR, SHAPE_SUM = 0x273b07, 0x10c2cfd1
MOD_MARK = re.compile(rb"CFW 1")


def text_bytes(model: str) -> bytes:
    if len(TEXT[model]) != 5 or any(len(t.encode("cp932")) > 32 for t in TEXT[model]):
        raise H.HarnessError("the notice has five lines of up to 16 wide letters")
    return b"".join(t.encode("cp932") + b"\0" for t in TEXT[model])


def line_sum(words) -> int:
    total = 0
    for w in words:
        total = ((total ^ w) * 0x01000193) & 0xFFFFFFFF
    return total


@dataclasses.dataclass(frozen=True)
class Shape:
    """Where a stock program updates its flash. The loop over the 64 KB blocks: `at` = the call of the compare of one
    block with the flash; r7 = the block's offset; `skip` = where it goes when nothing differs. The same error exit is
    there twice; `error` is the first, so the second's two words are free for "block 0: go on at `skip`". `update`: the
    function that does the whole update, the only caller of the loop. `line`: the notices' second line (0: none)."""
    at: int
    error: int
    skip: int
    update: int
    line: int


def version_of(program: bytes) -> str | None:
    """The version number as guard() reads it: behind the text "Ver" of the Version screen; the highest, None = none."""
    return max((m.group(1).decode() for m in re.finditer(rb"Ver\0([0-9]\.[0-9]{2})\0{4}", program) if m.start() % 4 == 0),
               default=None)


def _to(at: int, w: int) -> int:
    return at + 8 + 4 * ((w & 0xFFFFFF) - ((w & 0x800000) << 1))


def shape(program: bytes) -> Shape | None:
    """What guard() finds in this program, by the same steps; None = not found, the update would not be stopped."""
    W = struct.unpack(f"<{len(program) // 4}I", program[:len(program) // 4 * 4])
    push = lambda w: w & 0xFFFF4000 == 0xE92D4000
    ats = [i for i in range(32, len(W) - 8) if W[i - 2] ^ W[i - 1] == SHAPE_XOR
           and line_sum(w & m for w, m in zip(W[i - 6:i + 3], SHAPE)) == SHAPE_SUM]
    if len(ats) != 1:
        return None
    at = ats[0]
    error = next((i for i in range(at - 7, at - 33, -1) if W[i] == W[at - 5]), None)
    loop = next((i for i in range(at - 7, at - 257, -1) if push(W[i])), None)
    if error is None or loop is None:
        return None
    a = lambda i: PROGRAM + 4 * i
    callers = [i for i, w in enumerate(W[:-8]) if w >> 24 == 0xEB and _to(a(i), w) == a(loop)]
    updates = {next((i for i in range(c, max(c - 1025, -1), -1) if push(W[i])), None) for c in callers}
    if len(updates) != 1 or None in updates:
        return None
    lines = [i for i in range(32, len(W) - 8) if W[i] ^ W[i + 1] == LINE_XOR and line_sum(W[i:i + 8]) == LINE_SUM]
    return Shape(a(at), a(error), _to(a(at + 2), W[at + 2]), a(updates.pop()), a(lines[-1]) if lines else 0)


def guarded(program: bytes, model: str, allowed: bool | None = None) -> bytes:
    """The program as guard() leaves it in RAM (for the tests; the text's lines point into the loader). allowed: None = by
    its version."""
    if model not in TAKES_A_MOD or MOD_MARK.search(program) or not (g := shape(program)):
        return program
    out, where = bytearray(program), g.at - 0x18
    b = lambda cond, at, to: cond << 28 | 0x0A000000 | (to - at - 8) >> 2 & 0xFFFFFF
    struct.pack_into("<3I", out, where - PROGRAM, b(1, where, g.error), 0xE3570000, b(0, where + 8, g.skip))
    if allowed is None:
        allowed = (version_of(program) or "9.99") <= TAKES_A_MOD[model]
    if not allowed:
        struct.pack_into("<2I", out, g.update - PROGRAM, 0xE3E00012, 0xE12FFF1E)        # MVN R0, #18; BX LR
        text = FLASH + PAYLOAD_AT + compile_code(LOADERS[model]).index(text_bytes(model))
        lines = [text + sum(len(t.encode("cp932")) + 1 for t in TEXT[model][:k]) for k in range(5)]
        for i in range(4, len(program) - 35, 4) if g.line else ():
            if program[i:i + 4] == struct.pack("<I", g.line):
                struct.pack_into("<5I", out, i - 4, *lines)
    return bytes(out)


def _defines(ld: Loader, extra: dict | None = None) -> dict:
    d = dict(SL_P0_HZ=32_000_000, SL_MARK_AT=ld.mark, SL_KEY_PORT=ld.key[0], SL_KEY_BIT=ld.key[1],
             SL_SIDE_A=ld.side_a, SL_SIDE_B=ld.side_b,
             SL_HEAD=ld.head, SL_STAGE2=ld.entry,
             SL_CALL=ld.call, SL_CALL_WAS=B.bl_word(ld.call, ld.choose), SL_CALL_NEW=B.bl_word(ld.call, RAM + ld.length),
             SL_MAX_PROGRAM=ld.max_program, SL_CHOOSE=ld.choose, SL_CMNCR=ld.cmncr,
             SL_HOLD_MS=3000, SL_MAX_MS=20000, SL_UP_READS=2000, SL_FLASH_MS=5000)
    if ld.lamp is not None:
        d |= dict(SL_LAMP_PORT=ld.lamp[0], SL_LAMP_BIT=ld.lamp[1])
    model = next(k for k, v in LOADERS.items() if v is ld)
    if last := TAKES_A_MOD.get(model):
        d |= dict(SL_GUARD=1, SL_TAKES=int.from_bytes(last.encode(), "big"), SL_PROGRAM=PROGRAM, SL_LINE_XOR=LINE_XOR, SL_LINE_SUM=LINE_SUM,
                  SL_SHAPE_XOR=SHAPE_XOR, SL_SHAPE_SUM=SHAPE_SUM, SL_SHAPE=",".join(f"{m:#x}u" for m in SHAPE),
                  SL_TEXT=",".join(map(str, text_bytes(model))))
    return d | (extra or {})


def compile_code(ld: Loader, extra: dict | None = None) -> bytes:
    """core/src/side_loader.c for this loader: the stub and, behind it, the code it copies to RAM."""
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        ld_file, elf, out = t / "l.ld", t / "l.elf", t / "l.bin"
        ld_file.write_text(f"""SECTIONS {{
  . = {FLASH + PAYLOAD_AT:#x};
  .stubs : {{ *(.stub) *(.stub.copy) *(.stubdata) sl_sum = .; *(.flashdata) . = ALIGN(16); sl_load = .; }}
  .all {RAM + ld.length:#x} : AT(sl_load) {{ sl_start = .; *(.entry) *(.text*) *(.rodata*) *(.data*) . = ALIGN(16); }}
  sl_words = SIZEOF(.all) / 4;
  sl_sum_words = (sl_load - sl_sum) / 4 + sl_words;
  .bad : {{ *(.bss*) *(COMMON) }}
  /DISCARD/ : {{ *(.ARM*) *(.comment) *(.note*) }}
}}
""")
        H._run([B.GCC, "-mcpu=cortex-a9", "-mthumb", "-mfloat-abi=soft", "-Os", "-ffreestanding", "-fno-builtin",
                "-nostdlib", "-Wall", "-Wextra", "-Werror", "-fno-jump-tables", "-fno-stack-protector",
                *(f"-D{k}={v}" if isinstance(v, str) else f"-D{k}={v:#x}u" for k, v in _defines(ld, extra).items()),
                f"-Wl,-T,{ld_file}", "-Wl,-e,side_loader_stub", "-o", str(elf), str(SOURCE), "-lgcc"])
        sizes = {f[0]: int(f[1]) for f in (x.split() for x in H._run([B.GCC.replace("gcc", "size"), "-A", str(elf)])
                                           .splitlines()) if len(f) == 3 and f[1].isdigit()}
        if sizes.get(".bad"):
            raise H.HarnessError("side_loader.c must have no variables of its own")
        if ld.length + sizes[".all"] > VERSION_AT:
            raise H.HarnessError(f"the code ({sizes['.all']} bytes) does not fit before the loader's version mark")
        H._run([B.OBJCOPY, "-O", "binary", "-j", ".stubs", "-j", ".all", str(elf), str(out)])
        code = bytearray(out.read_bytes())
    if len(code) != sizes[".stubs"] + sizes[".all"]:
        raise H.HarnessError("side_loader.c: an unexpected layout")
    at = code.index(b"ICSL\x31\0\0\0")
    if code[at + 8:at + 12] != b"\xff" * 4:
        raise H.HarnessError("side_loader.c: no place for the sum")
    total = 0
    for (w,) in struct.iter_unpack("<I", code[at + 16:]):
        total = ((total << 1 | total >> 31) & 0xFFFFFFFF) ^ w
    struct.pack_into("<I", code, at + 8, total)
    return bytes(code)


def patch(loader: bytes, model: str, extra: dict | None = None) -> bytes:
    """The user's 64 KB of loaders with the code in; refuses anything it was not made for."""
    ld = LOADERS[model]
    if len(loader) != SIZE or hashlib.sha256(loader).hexdigest() != ld.sha256:
        raise H.HarnessError(f"the loaders in this DAT are not the {model} ones this was made for "
                             "(another version, or changed already)")
    call = struct.unpack_from("<I", loader, STAGE2 + ld.call - RAM)[0]
    if struct.unpack_from("<II", loader, ld.jump) != (JUMP, ld.entry) or call != B.bl_word(ld.call, ld.choose) \
            or loader[ld.jump + 8:STAGE2].strip(b"\xff"):
        raise H.HarnessError("the loader is not laid out as expected")
    code = compile_code(ld, extra)
    if PAYLOAD_AT + len(code) > STAGE2:
        raise H.HarnessError("the code does not fit between the two stages")
    out = bytearray(loader)
    out[PAYLOAD_AT:PAYLOAD_AT + len(code)] = code
    struct.pack_into("<I", out, ld.jump + 8, FLASH + PAYLOAD_AT)
    struct.pack_into("<I", out, ld.jump, JUMP_NEXT)
    if any(b & ~a & 0xFF for a, b in zip(loader, out)):
        raise H.HarnessError("a bit would have to be set: not possible without an erase")
    return bytes(out)


def loader_of(dat: bytes) -> tuple[str, bytes]:
    """(model, the first 64 KB of main) of a DAT."""
    from .stock import dat_model
    model = dat_model(dat).id
    if model not in LOADERS:
        raise H.HarnessError(f"no loader is known for the {model}")
    return model, _main(dat, model)[:SIZE]


def _main(dat: bytes, model: str) -> bytes:
    """main in the clear: a plain DAT for the IC-705 / IC-9700 (as the user prepared it),
    the update file as given for the IC-7300 (its header, then main)."""
    if model == "ic705":
        from tools.ic705plain import format as F
        return F.parse(dat).main
    if model == "ic9700":
        from tools.ic705plain import ic9700 as F
        return F.parse(dat).main
    main_len = struct.unpack_from("<I", dat, 0x10)[0]
    return dat[0x2C:0x2C + main_len]


def dat_with_side_loader(dat: bytes, extra: dict | None = None) -> bytes:
    """`dat` (a plain DAT, or the IC-7300 update file as given) with only its loaders changed;
    checked by reading it back."""
    import dataclasses as _dc
    model, old = loader_of(dat)
    main = _main(dat, model)
    new = patch(old, model, extra) + main[SIZE:]
    if model == "ic705":
        from tools.ic705plain import format as F
        d = F.parse(dat)
        out = F.serialize(_dc.replace(d, main=new))
    elif model == "ic9700":
        from tools.ic705plain import ic9700 as F
        d = F.parse(dat)
        out = F.serialize(_dc.replace(d, main=new))
    else:
        out = bytearray(dat)
        out[0x2C:0x2C + len(new)] = new
        out[0x2C + len(new):0x2C + len(new) + 16] = hashlib.md5(new).digest()
        out = bytes(out)
    if _main(out, model) != new:
        raise H.HarnessError("the DAT does not read back as written")
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="ic705mod.sideloader", description=__doc__.split("\n")[0])
    ap.add_argument("--dat", type=Path, required=True, help="your DAT: the stock one or a build's mod.dat")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--i-know-there-is-no-spare-loader", action="store_true", dest="known",
                    help="needed: a loader that is not written to its end leaves a radio that does not start")
    a = ap.parse_args(argv)
    try:
        if not a.known:
            raise H.HarnessError("the loaders have no spare copy; "
                                 "give --i-know-there-is-no-spare-loader to go on")
        out = dat_with_side_loader(a.dat.read_bytes())
        a.out.parent.mkdir(parents=True, exist_ok=True)
        a.out.write_bytes(out)
        print(f"{a.out}: SHA-256 {hashlib.sha256(out).hexdigest()}")
        return 0
    except (H.HarnessError, OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
