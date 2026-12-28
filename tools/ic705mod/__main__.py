# SPDX-License-Identifier: GPL-2.0-only
"""python -m tools.ic705mod build|check ... (see harness.py)."""

from __future__ import annotations

import argparse
import hashlib
import sys
import tomllib
from pathlib import Path


from . import harness as H


def _settings(pairs: list[str]) -> dict:
    """--set <module id>.<key>=<value>; the value is read as TOML (9, true, "x")."""
    out: dict = {}
    for p in pairs:
        target, _, value = p.partition("=")
        mid, _, key = target.rpartition(".")
        if not mid or not key:
            raise H.HarnessError(f"--set {p!r}: expected <module id>.<key>=<value>")
        try:
            out.setdefault(mid, {})[key] = tomllib.loads(f"v = {value}")["v"]
        except tomllib.TOMLDecodeError:
            raise H.HarnessError(f"--set {p!r}: the value is not valid TOML") from None
    return out


def known_program(P, buf: bytes) -> tuple[str | None, str | None]:
    """(the name of the firmware in this plain DAT, None) or (None, the problem). The LZSS streams have no check of
    their own: bytes that are NOT in the clear decompress to something too. The profiles have the SHA-256 of every
    program the builds are for."""
    program = P.program_extract(P.parse(buf).main)
    digest = hashlib.sha256(program).hexdigest()
    for p in H.all_profiles():
        if p.data["firmware"]["program_sha256"] == digest:
            return p.data["firmware"]["name"], None
    return None, (f"main: decompresses, but to no program this project knows ({len(program)} bytes, SHA-256 {digest[:16]}...). "
                  "Either main is not really in the clear, or this is another version of the firmware or a mod")


def main(argv=None) -> int:
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8")
        except (AttributeError, ValueError):
            pass
    ap = argparse.ArgumentParser(prog="ic705mod", description="IC-705 module harness (stage H1)")
    try:
        model_names = " | ".join(H.models())               # core/models.toml: the radios the harness knows
    except H.HarnessError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build", help="combine modules into the user's stock DAT")
    b.add_argument("--dat", type=Path, required=True, help="your stock Icom DAT (never distributed)")
    b.add_argument("--mod", type=Path, action="append", default=[], help="module directory (repeat)")
    b.add_argument("--set", action="append", default=[], help="<module id>.<key>=<value>")
    b.add_argument("--out", type=Path, default=Path("work/out/build"))
    b.add_argument("--split", action="store_true",
                   help="one module linked apart from a resident part (stage 1)")
    b.add_argument("--sd", action="store_true",
                   help="with --split: the program holds the resident part and its loader; the module goes to "
                        "<out>/MODS (copy that folder to the card's IC-705 folder, stage 2)")
    b.add_argument("--cfw", default=None, metavar="A | A.24",
                   help="the custom firmware's version: a release's letters (A), or test nn toward it (A.24); "
                        "shown as 'CFW 1.40A' / 'CFW 1.40A.24.<4 hex of the stamp>'")
    b.add_argument("--pin-log", action="store_true",
                   help="a diagnostic build: every port pin, the A/D results and the debounced POWER word "
                        "logged to IC-705/PINS.TXT at every start-up")
    b.add_argument("--keep-loader", action="store_true",
                   help="the radio's own update, run from this mod, does not write over a loader with the side switch "
                        "(tools/ic705mod/sideloader.py)")
    b.add_argument("--loader-setup", action="store_true",
                   help="a row LOADER SETUP in the module list puts the side switch into the radio's loader without "
                        "an erase (core/src/loader_write.c); with --fw-update it goes in by itself when the mod starts; "
                        "needs --split --sd --keep-loader and the stock DAT")
    b.add_argument("--fw-update", action="store_true",
                   help="a row FW UPDATE in the module list writes an SD DAT to the inactive A/B side from the CFW "
                        "itself (core/src/fw_update.c); needs --split --sd --keep-loader, on the IC-7300 and the IC-9700 "
                        "also --loader-setup")
    b.add_argument("--model", default=None, metavar=model_names,
                   help="the radio the build is for; must be the DAT's (core/models.toml). Default: the DAT's")
    b.add_argument("--fpu", default=None, metavar="vfpv3 | vfpv3-d16",
                   help="the floating-point build of modules with the permission fpu: vfpv3 (d0-d31, [build] neon; "
                        "the IC-705's default) or vfpv3-d16 (d0-d15, no NEON; safe on both radios, checked by "
                        "disassembly)")
    b.add_argument("--icm", type=int, default=None, metavar="3 | 4",
                   help="with --sd: the module file format. 4 = one file for every radio named in [module] models "
                        "(SDK by number, moved by the loader). Default: the profile's "
                        "(IC-705 3, IC-7300 4)")
    t = sub.add_parser("test", help="run the modules' tests in the emulator (needs a build)")
    t.add_argument("--out", type=Path, required=True, help="the build directory")
    t.add_argument("--eeprom", type=Path, default=Path("work/eeprom_after_init.bin"),
                   help="initialised EEPROM image (made by a first emulator boot)")
    v = sub.add_parser("verify", help="all checks before export; writes report.md and verified.json")
    v.add_argument("--out", type=Path, required=True)
    v.add_argument("--dat", type=Path, required=True, help="your stock Icom DAT")
    v.add_argument("--eeprom", type=Path, default=Path("work/eeprom_after_init.bin"))
    v.add_argument("--card-file", action="append", default=[], metavar="CARD_PATH=FILE",
                   help="an SD build: a file put on the cards of the checks next to the module files (repeat), "
                        "e.g. IC-705/FT8/CTY.BIN=work/out/cty/CTY.BIN")
    u = sub.add_parser("ui", help="local web UI (127.0.0.1 only)")
    u.add_argument("--dat", type=Path, required=True)
    u.add_argument("--eeprom", type=Path, default=Path("work/eeprom_after_init.bin"))
    u.add_argument("--out", type=Path, default=Path("work/out/ui"))
    u.add_argument("--port", type=int, default=8705)
    u.add_argument("--no-browser", action="store_true")
    u.add_argument("--sd", type=Path, default=None, help="SD card image to insert in the emulator (used as it is)")
    u.add_argument("--card-file", action="append", default=[], metavar="CARD_PATH=FILE",
                   help="a file for the emulator's card (repeat), e.g. IC-705/FT8/CTY.BIN=work/out/cty/CTY.BIN; "
                        "the card image is made anew at each start of the emulator (not with --sd)")
    cp = sub.add_parser("check-plain", help="IC-705, IC-9700: check a plain DAT you prepared (the regions in the clear)")
    cp.add_argument("dat", type=Path)
    fi = sub.add_parser("finish", help="IC-705, IC-9700: write the MD5 fields of an update file you turned back from "
                                       "mod.plain.dat by your own means")
    fi.add_argument("dat", type=Path, help="the update file you made from mod.plain.dat")
    fi.add_argument("out", type=Path, help="the finished update file (a new file)")
    rs = sub.add_parser("reseal", help="IC-705, IC-9700: rewrite the MD5 fields of a plain DAT you prepared "
                                       "by your own means, so the in-CFW FW UPDATE app accepts it (the MD5s in a "
                                       "plain DAT still describes the regions as they were stored)")
    rs.add_argument("dat", type=Path, help="your plain DAT")
    rs.add_argument("out", type=Path, help="the resealed plain DAT (a new file)")
    fl = sub.add_parser("flash", help="IC-705, IC-9700: the stock flash image (for the emulator; the IC-705's part_a.img too) and "
                                    "program.bin, from your plain DAT")
    fl.add_argument("dat", type=Path, help="your plain DAT")
    fl.add_argument("out", type=Path, help="folder for the files")
    c = sub.add_parser("check", help="check module manifests only")
    c.add_argument("mods", type=Path, nargs="+")
    c.add_argument("--model", default=None, metavar=model_names,
                   help="also check that the modules can be built for this radio (its missing functions, "
                        "its firmware-heap limit, and with vfpv3-d16 a trial build checked for d16-d31 and NEON)")
    c.add_argument("--fpu", default=None, metavar="vfpv3 | vfpv3-d16", help="with --model: the floating-point build")
    c.add_argument("--out", type=Path, default=Path("work/out/check"), help="with --model: the trial build's folder")
    a = ap.parse_args(argv)
    try:
        if a.cmd in ("flash", "check-plain", "finish", "reseal"):
            from tools import ic705plain
            buf = a.dat.read_bytes()
            try:
                P = ic705plain.tool_of(buf)                    # the IC-705's or the IC-9700's, by the file's layout
            except ValueError as e:
                raise H.HarnessError(f"{a.dat}: {e}") from None
        if a.cmd == "flash":
            problems = P.check_plain(buf)
            if problems:
                raise H.HarnessError("not a plain DAT: " + "; ".join(problems))
            d = P.parse(buf)
            a.out.mkdir(parents=True, exist_ok=True)
            stem = a.dat.name.split(".")[0]
            files = {f"{stem}.flash.bin": P.main_flash_image(d)}
            if hasattr(P, "part_image"):                       # the IC-705's second flash, for the emulator
                files["part_a.img"] = P.part_image(d, "part_a")
            files["program.bin"] = P.program_extract(d.main)   # the tool tests read it
            for name, data in files.items():
                (a.out / name).write_bytes(data)
            print(", ".join(str(a.out / name) for name in files))
            return 0
        if a.cmd in ("check-plain", "finish", "reseal"):
            if a.cmd == "reseal":
                problems = P.check_plain(buf)
                if problems:
                    raise H.HarnessError("not a plain DAT: " + "; ".join(problems))
                if a.out.exists():
                    raise H.HarnessError(f"{a.out} exists: give a new file name")
                done = P.serialize(P.parse(buf))
                if P.check_plain(done, deep=False):
                    raise H.HarnessError("the resealed file does not read back as a plain DAT")
                a.out.write_bytes(done)
                print(f"{a.out}: MD5 fields rewritten ({len(done)} bytes)")
                return 0
            if a.cmd == "check-plain":
                problems, known = P.check_plain(buf), None
                if not any(p.startswith("main") for p in problems):
                    known, problem = known_program(P, buf)
                    problems = [problem, *problems] if problem else problems
                if known:
                    print(f"main: the program is {known}")
                print("\n".join(problems) if problems else f"{a.dat}: reads as a plain DAT")
                return 1 if problems else 0
            if a.out.exists():
                raise H.HarnessError(f"{a.out} exists: give a new file name")
            done = P.finish(buf)
            if not P.check_plain(done, deep=False):
                raise H.HarnessError("the program region is still in the clear: turn the file back first")
            a.out.write_bytes(done)
            print(f"{a.out}: MD5 fields written ({len(done)} bytes)")
            return 0
        if a.cmd == "check":
            for m in a.mods:
                mod = H.Module.load(m)
                print(f"{mod.id} {mod.version}: ok ({', '.join(mod.hooks) or 'no hooks'})")
            if a.model:
                for r in H.check_for_model(a.mods, a.model, a.fpu, a.out):
                    fp = (f"fpu {r['fpu']}" + (f", {r['check']['vfp_instructions']} VFP instructions, "
                                                "no d16-d31, no NEON" if r["check"] else "")
                          + (", [build] neon left out" if r.get("neon_off") else "")) if r["fpu"] else "no fpu"
                    print(f"{r['id']}: can be built for {H.get_model(a.model).name} ({fp})")
            elif a.fpu:
                raise H.HarnessError("--fpu needs --model")
            return 0
        if a.cmd == "ui":
            from . import webui
            webui.serve(a.dat, a.eeprom, a.out, a.port, not a.no_browser, a.sd,
                        dict(webui.card_file_arg(x) for x in a.card_file))
            return 0
        if a.cmd == "verify":
            from . import verify
            from .stock import dat_model
            from .webui import card_file_arg
            if (radio := dat_model(a.dat.read_bytes())).id != "ic705":      # before the build's folder is touched
                raise H.HarnessError(f"verify checks the IC-705's builds only, not the {radio.name}'s")
            res = verify.verify(a.out, a.dat.read_bytes(), a.eeprom, dict(card_file_arg(x) for x in a.card_file))
            for c in res["checks"]:
                print(f"  {'PASS' if c['passed'] else 'FAIL'}  {c['name']}" + (f"  ({c['detail']})" if c["detail"] else ""))
            print(("all checks passed" if res["passed"] else "NOT passed") + f"; report: {a.out / 'report.md'}")
            return 0 if res["passed"] else 1
        if a.cmd == "test":
            from . import testrun
            results = testrun.run_tests(a.out, a.eeprom, a.out / "part_a.img")
            for r in results:
                print(f"  {'PASS' if r.passed else 'FAIL'}  {r.module}: {r.name}" + (f"  ({r.message})" if r.message else ""))
            return 0 if all(r.passed for r in results) else 1
        if a.sd and not a.split:
            raise H.HarnessError("--sd needs --split")
        settings = _settings(a.set)
        H.set_pin_log(a.pin_log)
        H.set_keep_loader(a.keep_loader)
        H.set_cfw(a.cfw)                                   # before the build: the version and the DAT's stamp
        ids = [H.Module.load(d).id for d in a.mod]
        for mid in settings:
            if mid not in ids:
                raise H.HarnessError(f"--set: {mid} is not one of the modules in the build ({', '.join(ids)})")
        try:
            stock = a.dat.read_bytes()
        except OSError:
            raise H.HarnessError(f"cannot read the DAT: {a.dat}") from None
        from .stock import program_of
        program = program_of(stock)
        H.set_loader_setup(stock if a.loader_setup else None)
        if a.loader_setup and not a.sd:
            raise H.HarnessError("--loader-setup is in the module list: it needs --split --sd")
        H.set_fw_update(a.fw_update)
        if a.fw_update and not a.sd:
            raise H.HarnessError("--fw-update is in the module list: it needs --split --sd")
        if a.fw_update and not a.keep_loader:
            raise H.HarnessError("--fw-update needs --keep-loader: without the loader protection the radio could lose the way back")
        if a.split:
            from . import split
            if len(a.mod) != 1 and not a.sd:
                raise H.HarnessError("--split takes exactly one --mod (several with --sd)")
            res = split.build_split(program, a.mod if a.sd else a.mod[0], settings, a.out, sd=a.sd,
                                    model=a.model, fpu=a.fpu, icm=a.icm)
        else:
            res = H.build(program, a.mod, settings, a.out, model=a.model, fpu=a.fpu)
        rep = H.write_outputs(res, stock, a.out)
        print(f"profile {rep['profile']}: {len(rep['modules'])} module(s), payload "
              f"{rep['payload']['bytes']} of {rep['payload']['limit']} bytes -> {a.out}")
        if "split" in rep:
            sp = rep["split"]
            print(f"  resident part {sp['resident_bytes']} B; module at {sp['module_base']}: "
                  f"{sp['module_bytes']} of {sp['module_area']} B")
        for m in rep["modules"]:
            print(f"  {m['id']} {m['version']} ({m['license']}): code {m['sizes']['code_bytes']} B, "
                  f"RAM {m['sizes']['ram_bytes']} B, permissions {m['permissions']}")
        return 0
    except H.HarnessError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
