# SPDX-License-Identifier: GPL-2.0-only
"""Checks before a mod DAT may be exported, and the report (harness stage
H3). GPL-2.0-only. Uses the emulator only through
its service process (testrun.Emulator).

    python -m tools.ic705mod verify --out work/out/demo --dat firmware/705J140.dat

All checks must pass; then `verified.json` records the hashes of the checked
mod DAT, and export (H4) refuses anything else. `report.md` and
`verify.json` are written in either case.
"""

from __future__ import annotations

import datetime
import hashlib
import json
from dataclasses import dataclass
from pathlib import Path

from tools.ic705plain import format as F

from . import harness as H
from . import testrun

# Longest allowed run of a hook call, in instructions (design section 3:
# about 100 us; the Cortex-A9 runs at up to 400 MHz, counted as 1 instruction
# per cycle here).
MAX_INSNS_PER_CALL = 40_000
PROFILE_MS = 3000


@dataclass
class Check:
    name: str
    passed: bool
    detail: str = ""


def _program_changes(stock: bytes, mod: bytes, report: dict, pbase: int) -> str:
    """What differs between the stock program and the mod program besides the
    report's sites (one BL each, into the added code) and the added code after
    the program; "" if nothing."""
    from . import build as B
    start = int(report["payload"]["start"], 16) - pbase
    end = start + report["payload"]["bytes"]
    sites = sorted(int(v, 16) - pbase for v in report["sites"].values())
    # the words the version display puts: a pointer and three instructions
    shown = [int(v, 16) - pbase for v in report.get("version_display", [])]
    bad = []
    if len(mod) != end:
        bad.append(f"長さ {len(mod)}（報告書では {end}）")
    if any(not 0 <= s <= len(stock) - 4 for s in sites + shown) or start < len(stock):
        return "報告書のフックの番地か、足したコードの番地が純正のプログラムの範囲に合わない"
    at = 0
    for s in sorted(sites + shown) + [len(stock)]:
        if mod[at:s] != stock[at:s]:
            n = next(i for i in range(at, s) if mod[i:i + 1] != stock[i:i + 1])
            bad.append(f"{pbase + n:#x} が純正と違う")
        at = s + 4
    if any(mod[len(stock):start]):
        bad.append("純正のプログラムと足したコードの間が 0 でない")
    for s in sites:
        to = B.bl_target(int.from_bytes(mod[s:s + 4], "little"), pbase + s)
        if to is None or not pbase + start <= to < pbase + end:
            bad.append(f"{pbase + s:#x} が足したコードへの BL でない")
    return "; ".join(bad[:4])


def _static(out: Path, stock_dat: bytes, report: dict) -> tuple[list[Check], dict]:
    """The checks that need no emulator; and what the later ones use again
    (the profile and the mod program taken out of the build's plain DAT, mod.plain.dat)."""
    checks = []
    mod_dat = (out / report.get("mod_dat_file", "mod.plain.dat")).read_bytes()
    checks.append(Check("改造 DAT のハッシュが報告書と一致", hashlib.sha256(mod_dat).hexdigest() == report.get("mod_dat_sha256")))
    problems = F.check_plain(mod_dat, deep=True)
    checks.append(Check("外した形の DAT の構造と、プログラム・部品の展開（tools.ic705plain の検査）", not problems,
                        "; ".join(problems)))
    from .stock import Stock
    st = Stock(stock_dat)
    a, b = st.dat, F.parse(mod_dat)
    pa, pb = st.main_plain, b.main
    checks.append(Check("ヘッダーが純正と同じ", a.header == b.header))
    checks.append(Check("ローダーのブロック（main 0x0–0xFFFF）が純正と同じ", pa[:F.PROGRAM_OFFSET] == pb[:F.PROGRAM_OFFSET]))
    checks.append(Check("画像・フォントなど（プログラム領域の外）が純正と同じ", pa[F.PROGRAM_LIMIT:] == pb[F.PROGRAM_LIMIT:]))
    checks.append(Check("part_a・part_b が純正と同じ", a.part_a == b.part_a and a.part_b == b.part_b and a.gap == b.gap))
    program = st.program
    prof = None
    try:
        prof = H.detect_profile(program)
        checks.append(Check("ユーザーの DAT がプロファイルと一致", prof.id == report["profile"], prof.id))
    except H.HarnessError as e:
        checks.append(Check("ユーザーの DAT がプロファイルと一致", False, str(e)))
    mod_prog = F.program_extract(pb)
    checks.append(Check("改造プログラムが報告書と一致", hashlib.sha256(mod_prog).hexdigest() == report["mod_program_sha256"]))
    if prof is not None:
        # the DAT itself, not the report's numbers: the firmware's own code is as Icom's but for the hooks
        diff = _program_changes(program, mod_prog, report, prof.data["firmware"]["program_base"])
        checks.append(Check("純正のプログラムとの違いは、フックの呼び出し（BL）と、後ろに足したコードだけ", not diff, diff))
    from . import build as B
    stamp = pb[B.STAMP_AT:F.PROGRAM_LIMIT]
    checks.append(Check("作るたびに変わる番号がプログラム領域の末尾にある（純正の面から入れたとき必ず面が切り替わる）",
                        stamp[:8] == B.STAMP_TAG and stamp.hex() == report.get("stamp"), stamp.hex()))
    if prof is not None and H.update_guard_on(prof):
        site = prof.data["update_guard"]["site"]
        checks.append(Check("改造の面ではファームアップを止める（純正の面を上書きしない）", site in report["sites"],
                            report["sites"].get(site, "なし")))
    pay = report["payload"]
    checks.append(Check("足したコードが空き領域に収まる", pay["bytes"] <= pay["limit"], f"{pay['bytes']} / {pay['limit']} バイト"))
    forbidden = [m["id"] for m in report["modules"] + report.get("sd_modules", [])
                 if set(m["permissions"]) & H.FORBIDDEN_PERMISSIONS]
    checks.append(Check("送信の周波数の範囲を変えるモジュールがない（tx.range）", not forbidden, ", ".join(forbidden)))
    return checks, {"profile": prof, "mod_program": mod_prog}


# ---- SD builds (--split --sd): the module files on the card ----

def _icm_checks(out: Path, report: dict, ctx: dict | None = None) -> list[Check]:
    """Every module file as the loader will check it (sdk/src/loader.c), and
    the list it reads. Uses the signing key on this PC (work/keys). ctx (from
    _static): the profile and the mod program, for the words the loader
    compares with its own (the firmware, and the resident part in this DAT)."""
    import hmac
    import struct
    import zlib

    from . import split as S
    checks = []
    sdir = out / "MODS"
    sp = report["split"]
    mods = report.get("sd_modules", [])
    files = sorted(f.name for f in sdir.glob("*.ICM"))
    parts_on_card = sorted(f.name for f in sdir.glob("*.ICP"))
    parts_reported = sorted(p["file"] for m in mods for p in (m.get("parts") or []))
    checks.append(Check("カードの部品（ICP）が報告書のモジュールの部品と同じ", parts_on_card == parts_reported,
                        f"カード {parts_on_card}、報告書 {parts_reported}"))
    listed = [n for n in (sdir / "LIST.TXT").read_text(encoding="ascii").split() if n]
    checks.append(Check("LIST.TXT がカードの ICM を全部、1 回ずつ挙げる", sorted(listed) == files
                        and len(set(listed)) == len(listed), f"LIST.TXT {listed}、ファイル {files}"))
    checks.append(Check("ACTIVE.TXT は組み立てが書かない（ユーザーが書く）", not (sdir / "ACTIVE.TXT").exists()))
    # the updater's code on the card ([fw_update] from_card): the bytes in this very program, whose SHA-256 the loader has
    upd = sdir / "FWUPDATE.BIN"
    if "updater_file" in sp or upd.exists():
        data = upd.read_bytes() if upd.exists() else b""
        prog = (ctx or {}).get("mod_program") or b""
        checks.append(Check("FWUPDATE.BIN がこの DAT の更新アプリと同じ", len(data) == sp.get("updater_bytes")
                            and hashlib.sha256(data).hexdigest() == sp.get("updater_file")
                            and (not prog or data in prog and hashlib.sha256(data).digest() in prog), f"{len(data)} バイト"))
    import re
    bad83 = [n for n in files + ["LIST.TXT"] if not re.fullmatch(r"[A-Z0-9_]{1,8}\.[A-Z0-9]{1,3}", n)]
    checks.append(Check("ファイル名が 8.3", not bad83, ", ".join(bad83)))
    checks.append(Check(f"報告書のモジュールとカードの ICM が同じ（{S.MAX_MODS} 個まで）",
                        sorted(m["file"] for m in mods) == files and len(files) <= S.MAX_MODS, f"{len(files)} 個"))
    key = S.module_key()
    base = int(sp["module_base"], 16)
    # what the loader compares the header with: the firmware's words, and the ABI words
    # that are in the resident part of this very program (ic__loader_abi)
    prof, prog = (ctx or {}).get("profile"), (ctx or {}).get("mod_program")
    abi_at = int(report["symbols"].get("ic__loader_abi", "0"), 16)
    want_words = None
    if prof is not None and prog is not None and abi_at:
        o = abi_at - prof.data["firmware"]["program_base"]
        want_words = (*S.profile_id_words(prof), *struct.unpack_from("<2I", prog, o))
    for m in mods:
        data = (sdir / m["file"]).read_bytes()
        name = m["file"]
        checks.append(Check(f"{name}：ハッシュが報告書と一致", hashlib.sha256(data).hexdigest() == m["sha256"]))
        ok_head = len(data) >= S.HEAD and data[:4] == b"ICMD"
        if not ok_head:
            checks.append(Check(f"{name}：見出し", False, "ICMD でない、または短い"))
            continue
        fmt, = struct.unpack_from("<I", data, 4)
        if fmt == 4:
            checks += _icm4_checks(name, data, base, sp, key, prof)
            # its parts: each file as the loader checks it for this module
            owner, = struct.unpack_from("<I", data, 12)
            room, = struct.unpack_from("<I", data, 0x8C)
            far, = struct.unpack_from("<I", data, 0x7C)
            pts = m.get("parts") or []
            checks.append(Check(f"{name}：部品の置き場が報告書と同じ", room == m.get("parts_room", 0)
                                and (owner != 0) == bool(pts), f"{room} B、部品 {len(pts)}"))
            for pt in pts:
                pdata = (sdir / pt["file"]).read_bytes() if (sdir / pt["file"]).exists() else b""
                checks.append(Check(f"{pt['file']}：ハッシュが報告書と一致",
                                    hashlib.sha256(pdata).hexdigest() == pt["sha256"]))
                if pdata:
                    checks += _icm4_checks(pt["file"], pdata, base, sp, key, prof,
                                           part=(owner, room, far, struct.unpack_from("<I", data, 44)[0]))
            continue
        mbase, isize, bss, hlen, nent, pw = struct.unpack_from("<6I", data, 0x18)
        entry, crc, stop, order = struct.unpack_from("<4I", data, 0x30)
        image = data[S.HEAD:S.HEAD + isize]
        ent = data[S.HEAD + isize:]
        sig = data[S.SIG:S.SIG + 32]
        unsigned = data[:S.SIG] + bytes(32) + data[S.SIG + 32:]
        checks.append(Check(f"{name}：形式と大きさ", fmt == S.FORMAT and hlen == S.HEAD + isize and len(ent) == 8 * nent,
                            f"形式 {fmt}、像 {isize} B、エントリー {nent}"))
        checks.append(Check(f"{name}：CRC", zlib.crc32(data[0x60:0x80] + image + ent) & 0xFFFFFFFF == crc))
        checks.append(Check(f"{name}：署名（この PC の鍵）", hmac.compare_digest(
            hmac.new(key, unsigned, hashlib.sha256).digest(), sig)))
        checks.append(Check(f"{name}：常駐部と同じ番地に組まれ、モジュールの領域に収まる",
                            mbase == base and isize + bss <= sp["module_area"],
                            f"{mbase:#x}、{isize + bss} / {sp['module_area']} B"))
        checks.append(Check(f"{name}：送信の範囲の印がない（tx.range）", not pw & 0x80000000))
        # the rest of what the loader refuses a file for (loader.c read_module)
        words = struct.unpack_from("<4I", data, 8)
        inside = lambda fn: mbase <= fn & ~1 < mbase + isize       # noqa: E731
        ents = [struct.unpack_from("<II", ent, 8 * i) for i in range(len(ent) // 8)]
        bad = []
        if want_words is None:
            bad.append("常駐部の ABI の語が読めない")
        elif words != want_words:
            bad.append("ファームか常駐部の語が違う（別の組み立ての ICM）")
        if nent > S.MAX_HOOKS:
            bad.append(f"フック {nent} 個（{S.MAX_HOOKS} まで）")
        if any(h & 0xFFFF >= len(sp["hooks"]) or not inside(fn) for h, fn in ents):
            bad.append("フックの番号か関数の番地が範囲の外")
        if (entry and not inside(entry)) or (stop and not inside(stop)):
            bad.append("入口か停止の関数の番地が範囲の外")
        checks.append(Check(f"{name}：このファームとこの常駐部のためのもので、フックの関数が像の中", not bad, "; ".join(bad)))
    return checks


def _icm4_checks(name: str, data: bytes, base: int, sp: dict, key: bytes, prof, part=None) -> list[Check]:
    """A module file of format 4: what the loader (loader.c, IC_ICM4)
    refuses a file for, checked here on the PC. part = (its module's 0x0C, its room, whether the module
    has variables at the top of heap_a, the module's permission word): a part file."""
    import hmac
    import struct
    import zlib

    from . import harness as H
    from . import split as S
    checks = []
    if len(data) < S.HEAD4:
        return [Check(f"{name}：見出し", False, "短い")]
    bits, _, nimp, nrel, link, isize, bss, hoff, nent, pw = struct.unpack_from("<10I", data, 8)
    entry, crc, stop, order = struct.unpack_from("<4I", data, 0x30)
    far, far_link = struct.unpack_from("<2I", data, 0x7C)
    end = S.HEAD4 + isize + 8 * nent + 8 * nimp + 4 * nrel
    checks.append(Check(f"{name}：形式 4 と大きさ", hoff == S.HEAD4 + isize and len(data) == end and nent <= S.MAX_HOOKS,
                        f"像 {isize} B、フック {nent}、口 {nimp}、再配置 {nrel} 語"))
    if len(data) != end:
        return checks
    image = data[S.HEAD4:hoff]
    ent = [struct.unpack_from("<II", data, hoff + 8 * i) for i in range(nent)]
    at = hoff + 8 * nent
    imp = [struct.unpack_from("<II", data, at + 8 * i) for i in range(nimp)]
    rel = list(struct.unpack_from(f"<{nrel}I", data, at + 8 * nimp))
    checks.append(Check(f"{name}：CRC", zlib.crc32(data[0x60:]) & 0xFFFFFFFF == crc))
    unsigned = data[:S.SIG] + bytes(32) + data[S.SIG + 32:]
    checks.append(Check(f"{name}：署名（この PC の鍵）", hmac.compare_digest(
        hmac.new(key, unsigned, hashlib.sha256).digest(), data[S.SIG:S.SIG + 32])))
    model = H.model_of(prof) if prof is not None else None
    checks.append(Check(f"{name}：この機種のためのもの", model is not None and bool(bits & S.MODEL_BITS[model.id]),
                        f"機種のビット {bits:#x}"))
    if part:
        owner, room, mfar, mpw = part
        checks.append(Check(f"{name}：部品の置き場に収まる", isize + bss <= room, f"{isize + bss} / {room} B"))
        checks.append(Check(f"{name}：このモジュールの部品で、モジュールより多くを求めない",
                            bool(pw & S.PERM_PART) and not pw & S.PERM_LIB and _ == owner and owner != 0
                            and nent == 0 and far == 0 and (pw >> 8) & 0xFF == (mpw >> 8) & 0xFF
                            and not (pw & 1 and not mpw & 1),
                            f"印 {pw:#x}、持ち主 {_:#x} / {owner:#x}、フック {nent}"))
    else:
        checks.append(Check(f"{name}：モジュールの領域に収まる", isize + bss <= sp["module_area"],
                            f"{isize + bss} / {sp['module_area']} B"))
    checks.append(Check(f"{name}：送信の範囲の印がない（tx.range）", not pw & 0x80000000))
    bad = []
    inside = lambda fn: link <= fn & ~1 < link + isize       # noqa: E731
    hooks = {v: k for k, v in S.abi_hooks().items()}
    for h, fn in ent:
        if (hooks.get(h & 0xFFFF) not in sp["hooks"] and not h & S.HOOK_OPTIONAL) or not inside(fn):
            bad.append(f"フック {h} の番号か関数の番地")
    if (entry and not inside(entry)) or (stop and not inside(stop)):
        bad.append("入口か停止の関数の番地が範囲の外")
    if prof is not None:
        offered = {S.abi_exports()[n][0] for n in S.offered_exports(prof)}
        # an import of the module's library (LIB_IMPORT, bit 30) is joined to the library's file (.ICL), not
        # to the resident part: not a port of this radio
        missing = sorted({n & 0x7FFFFFFF for _, n in imp if not n & (S.IMPORT_OPTIONAL | S.LIB_IMPORT)} - offered)
        if missing:
            bad.append(f"この機種にない口 {missing}")
    if any(o + 4 > isize for o, _ in imp):
        bad.append("口の場所が像の外")
    k = 0
    while k < len(rel):
        off, kind = rel[k] >> 4, rel[k] & 15
        own = kind & S.REL_OWNER
        kind &= 7
        if off + 4 > isize or kind > 5 or (own and not part) or (kind & 1 and not (part[2] if own else far)):
            bad.append(f"再配置 {k} が範囲の外")
            break
        k += 2 if kind >= 4 else 1
    if k != len(rel):
        bad.append("再配置の表の終わりが MOVT の途中")
    checks.append(Check(f"{name}：この常駐部が読める（フック・口・再配置）", not bad, "; ".join(bad)))
    return checks


def _make_card(path: Path, files: dict[str, bytes]) -> Path:
    """A 4 GiB sparse FAT32 card image holding `files` (IC-705/MODS/...)."""
    from tools import emulator
    Fat32 = emulator.fat32().Fat32
    create_sparse, open_image = emulator.sdhi().create_sparse, emulator.sdhi().open_image
    path.unlink(missing_ok=True)
    create_sparse(path, 4 * 1024 ** 3)
    img = open_image(str(path))
    fs = Fat32.format(img)
    for name, data in files.items():
        fs.write_file(name, data)
    img.flush()
    img.close()
    return path


def _sd_runs(out: Path, report: dict, eeprom: Path, spi4: Path, emu,
             extra: dict[str, bytes] | None = None) -> tuple[list[Check], list]:
    """Power-on with the card: every module listed; then each module loaded
    from the card at power-on (ACTIVE.TXT) with its own tests and the hook
    time over the resident part and the module area."""
    checks, tests = [], []
    sdir = out / "MODS"
    mods = report.get("sd_modules", [])
    card_files = {f"IC-705/MODS/{f.name}": f.read_bytes() for f in sdir.iterdir() if f.is_file()}
    card_files.update(extra or {})                    # the user's own files (a module's data), on every card
    glob = testrun.global_symbols(out / "obj" / "mod.elf")
    flash = str(out / "flash_b.bin")
    start = int(report["payload"]["start"], 16)
    end = int(report["split"]["module_base"], 16) + report["split"]["module_area"]
    cards = out / "cards"
    cards.mkdir(exist_ok=True)
    (out / "tests").mkdir(exist_ok=True)              # screenshots and audio of the tests
    card = _make_card(cards / "all.img", card_files)
    st = emu(cmd="boot", flash=flash, eeprom=str(eeprom), spi4=str(spi4), steps=testrun.BOOT_STEPS, sd=str(card))
    log = testrun._log(emu, glob)
    listed = f"loader.listed={len(mods):08x}"
    checks.append(Check("カードを入れて起動：全部のモジュールが一覧に載る", listed in log and "loader.refused" not in log
                        and st.get("warnings") == "00000000", f"{listed} {'あり' if listed in log else 'なし'}、警告 {st.get('warnings')}"))
    import tomllib
    for m in mods:
        files = dict(card_files)
        files["IC-705/MODS/ACTIVE.TXT"] = (m["file"] + "\r\n").encode("ascii")
        card = _make_card(cards / (m["file"].split(".")[0] + ".img"), files)
        snap = out / f"boot_sd_{m['file'].split('.')[0]}.snap"
        st = emu(cmd="boot", flash=flash, eeprom=str(eeprom), spi4=str(spi4), steps=testrun.BOOT_STEPS, sd=str(card))
        log = testrun._log(emu, glob)
        loaded = "loader.loaded=" in log and "loader.refused" not in log
        checks.append(Check(f"{m['file']}：電源投入で SD から読み込まれる（ACTIVE.TXT）", loaded and st.get("warnings") == "00000000",
                            f"警告 {st.get('warnings')}"))
        if not loaded:
            continue
        emu(cmd="save", snapshot=str(snap))
        local = testrun.module_symbols(Path(m["map"]))
        manifest = tomllib.loads((Path(m["path"]) / "module.toml").read_text(encoding="utf-8"))
        for t in manifest.get("tests", []):
            r = testrun.Result(m["id"], t.get("name", "?"), True)
            try:
                emu(cmd="load", flash=flash, spi4=str(spi4), snapshot=str(snap), sd=str(card))
                for step in t.get("steps", []):
                    testrun._step(emu, step, m, local, glob, out, r)
            except testrun.TestError as e:
                r.passed, r.message = False, str(e)
            tests.append(r)
            checks.append(Check(f"試験（SD から）：{m['file']}「{r.name}」", r.passed, r.message))
        emu(cmd="load", flash=flash, spi4=str(spi4), snapshot=str(snap), sd=str(card))
        tm = emu(cmd="profile", ms=PROFILE_MS, start=start, end=end, entry=glob["ic__site_keyscan"])
        # measured: the module loaded at power-on and not started (its entry is not called),
        # no key or touch, PROFILE_MS; everything run in the added code between two key scans
        checks.append(Check(f"{m['file']}：読み込んだだけの待機中、キー走査 1 回の間に動く足したコードが上限内（常駐部とモジュール）",
                            tm["max_per_call"] <= MAX_INSNS_PER_CALL,
                            f"最大 {tm['max_per_call']} 命令（上限 {MAX_INSNS_PER_CALL}）、{tm['calls']} 回。"
                            "モジュールを始めた後の重さは、この検査では測っていない"))
    return checks, tests


def _extra_card_files(card_files: dict | None) -> dict[str, bytes]:
    """{path on the card: a file on this PC, or its bytes} read; nothing may
    take the place of a file of the build (IC-705/MODS/)."""
    extra = {}
    for dest, src in (card_files or {}).items():
        dest = dest.replace("\\", "/").strip("/")
        if dest.upper().startswith("IC-705/MODS/") or dest.upper() == "IC-705/MODS":
            raise H.HarnessError(f"card file {dest}: IC-705/MODS holds the build's own files")
        extra[dest] = src if isinstance(src, (bytes, bytearray)) else Path(src).read_bytes()
    return extra


def verify(out: Path, stock_dat: bytes, eeprom: Path, card_files: dict | None = None) -> dict:
    """card_files: {path on the card: file (or bytes)} put on every card of an
    SD build's checks next to the module files (data a module's tests need,
    e.g. IC-705/FT8/CTY.BIN)."""
    # the emulator's service runs from the emulator's own folder: hand it absolute paths
    out, eeprom = Path(out).resolve(), Path(eeprom).resolve()
    report = json.loads((out / "report.json").read_text(encoding="utf-8"))
    verified = out / "verified.json"
    verified.unlink(missing_ok=True)                  # whatever happens below: an old "verified" does not stay
    checks: list[Check] = []
    emu = None
    tests: list[testrun.Result] = []
    timing = {}
    extra: dict[str, bytes] = {}
    try:
        c, ctx = _static(out, stock_dat, report)
        checks += c
        extra = _extra_card_files(card_files)
        spi4 = out / "part_a.img"
        emu = testrun.Emulator()
        snap, st = testrun.ensure_boot(emu, out, eeprom, spi4)
        checks.append(Check("B 面から電源投入してメイン画面まで起動", st.get("side") == 0 and st.get("display"),
                            f"面の旗 {st.get('side')}、画面 {'あり' if st.get('display') else 'なし'}"))
        checks.append(Check("起動時の警告がない", st.get("warnings") == "00000000", f"警告の旗 {st.get('warnings')}"))
        sd = report.get("split", {}).get("sd")
        if sd:
            # the program holds the resident part only: the modules are checked as the
            # loader reads them from the card (the built-in tests do not apply)
            checks += _icm_checks(out, report, ctx)
            c, tests = _sd_runs(out, report, eeprom, spi4, emu, extra)
            checks += c
        else:
            tests = testrun.run_tests(out, eeprom, spi4, emu)
            for t in tests:
                checks.append(Check(f"試験：{t.module}「{t.name}」", t.passed, t.message))
        syms = {k: int(v, 16) for k, v in report["symbols"].items()}
        start = int(report["payload"]["start"], 16)
        emu(cmd="load", flash=str(out / "flash_b.bin"), spi4=str(spi4), snapshot=str(snap))
        timing = emu(cmd="profile", ms=PROFILE_MS, start=start, end=start + report["payload"]["bytes"],
                     entry=syms["ic__site_keyscan"])
        timing.pop("ok", None)
        # measured: after power-on (an SD build: without a card, so the resident part alone),
        # no key or touch; everything run in the added code between two key scans
        checks.append(Check("起動後の待機中、キー走査 1 回の間に動く足したコードが上限内" + ("（カードなし：常駐部だけ）" if sd else ""),
                            timing["max_per_call"] <= MAX_INSNS_PER_CALL,
                            f"最大 {timing['max_per_call']} 命令（上限 {MAX_INSNS_PER_CALL}）、"
                            f"{PROFILE_MS} ms で {timing['calls']} 回、合計 {timing['instructions']} 命令"))
    except H.HarnessError as e:
        checks.append(Check("エミュレーターでの確認", False, str(e)))
    except Exception as e:                            # a fault of the tools or of a file: a failed check, not a
        checks.append(Check("検査の途中で誤り（道具かファイルの不具合）", False, f"{type(e).__name__}: {e}"))   # half-written state
    finally:
        if emu is not None:
            emu.close()
    passed = all(c.passed for c in checks)
    result = {"passed": passed, "time": datetime.datetime.now().isoformat(timespec="seconds"),
              "checks": [c.__dict__ for c in checks], "timing": timing, "card_files": sorted(extra),
              "mod_dat_sha256": report.get("mod_dat_sha256"), "stock_dat_sha256": report.get("stock_dat_sha256")}
    (out / "verify.json").write_text(json.dumps(result, indent=2, ensure_ascii=False), encoding="utf-8")
    if passed:
        verified.write_text(json.dumps({"mod_dat_sha256": report["mod_dat_sha256"], "time": result["time"]}, indent=2),
                            encoding="utf-8")
    (out / "report.md").write_text(render_report(report, result), encoding="utf-8")
    return result


def render_report(report: dict, result: dict) -> str:
    L = [f"# 改造 DAT の報告書", "",
         f"- 作成：{result['time']}",
         f"- 結果：**{'すべての検査に合格' if result['passed'] else '不合格（書き出せない）'}**",
         f"- ファームの版（プロファイル）：{report['profile']}",
         f"- 純正 DAT の SHA-256：`{report.get('stock_dat_sha256')}`（ユーザーが用意したもの）",
         f"- 改造 DAT の SHA-256：`{report.get('mod_dat_sha256')}`",
         f"- SDK：{report['sdk']}、足したコード {report['payload']['bytes']} / {report['payload']['limit']} バイト"
         f"（{report['payload']['start']} から）", "",
         "## モジュール", "",
         "| id | 版 | ライセンス | 権限 | フック | 設定 | コード | RAM |",
         "| --- | --- | --- | --- | --- | --- | --- | --- |"]
    for m in report["modules"]:
        perms = ", ".join(m["permissions"]) or "なし"
        if "tx" in m["permissions"]:
            perms += "（**送信を伴う**）"
        if "raw" in m["permissions"]:
            perms += "（**SDK を通さない**）"
        L.append(f"| {m['id']} | {m['version']} | {m['license']} | {perms} | {', '.join(m['hooks'])} | "
                 f"{json.dumps(m['settings'], ensure_ascii=False)} | {m['sizes']['code_bytes']} B | {m['sizes']['ram_bytes']} B |")
    if report.get("sd_modules"):
        sp = report["split"]
        L += ["", f"SD 用の組み立て：常駐部 {sp['resident_bytes']} B、モジュールの領域 {sp['module_area']} B"
              f"（{sp['module_base']} から）。カードの `IC-705/MODS/` に置くファイル：", "",
              "| ファイル | id | 権限 | 設定 | コード | RAM | SHA-256 |", "| --- | --- | --- | --- | --- | --- | --- |"]
        for m in report["sd_modules"]:
            perms = ", ".join(m["permissions"]) or "なし"
            if "tx" in m["permissions"]:
                perms += "（**送信を伴う**）"
            L.append(f"| {m['file']} | {m['id']} | {perms} | {json.dumps(m.get('settings', {}), ensure_ascii=False)} | "
                     f"{m['sizes']['code_bytes']} B | {m['sizes']['ram_bytes']} B | `{m['sha256']}` |")
    if result.get("card_files"):
        L += ["", "検査のカードには、次のファイルも置いた（ユーザーが指定したもの）：" + "、".join(result["card_files"])]
    L += ["", "モジュールはファームの中で制限なく動きます（メモリーの保護はありません）。"
          "第三者のモジュールは、中身と権限を確かめてから使ってください。", "",
          "## 検査", "", "| 検査 | 結果 | 詳細 |", "| --- | --- | --- |"]
    for c in result["checks"]:
        L.append(f"| {c['name']} | {'合格' if c['passed'] else '**不合格**'} | {c['detail']} |")
    L += ["", "## 書き込みと、純正に戻す方法", "",
          "- このツールは実機に書き込みません。書き込みは、取扱説明書 16 章の「ファームウェアの更新操作」に従い、"
          "ユーザーが自分で microSD カードから行います。",
          "- 純正の更新処理は、動いていない側の面にだけ書き込みます。今の面の純正のファームはそのまま残ります。",
          "- **もう一方の面（純正）に戻すには**：電源が切れた状態から POWER を押し、そのまま押し続けます。"
          "電源を入れてから 15 秒ほど押し続けてから離します（11 秒より長く、35 秒より短く）。"
          "そのあと電源を入れ直すと、もう一方の面から起動します。実機ではまだ確かめていません。"
          "押した様子は SD カードの IC-705/SIDESW.TXT に 1 行残ります。"
          "MENU + EXIT + POWER は純正の「タッチ位置の補正」なので、使いません。",
          "- 純正 DAT を入れ直しても、動いていない側の面が同じ中身なら面は切り替わりません。上の操作を使ってください。",
          "- 改造が、キーの走査が始まる前に止まる（起動しない）場合は、上の操作も更新も使えません（節）。",
          "", "この報告書には Icom のファームの中身は含みません（ハッシュだけ）。改造 DAT は配布しないでください。", ""]
    return "\n".join(L)
