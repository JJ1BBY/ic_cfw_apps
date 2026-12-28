"""Tests for tools/ic705mod (mod builder and module harness, stage H1).
Tests that need the stock program or the Arm toolchain are skipped when
those are missing."""

from __future__ import annotations

import contextlib
import io
import shutil
import struct
import tempfile
import tomllib
import unittest
from pathlib import Path

from tools.ic705mod import build as B
from tools.ic705mod import harness as H

ROOT = Path(__file__).resolve().parents[1]
PROGRAM = ROOT / "work" / "705J140" / "program.bin"
EXAMPLES = ROOT / "mods" / "examples"


def with_marker(p: "H.Profile") -> "H.Profile":
    """A profile as detect_profile gives it: with a made-up program holding a test side marker where the
    profile says (the IC-705's marker is copied from the user's program; tests have none)."""
    at = p.data.get("side_switch", {}).get("marker_in_program")
    if at is not None:
        prog = bytearray(at - B.PROGRAM_BASE + 16)
        prog[-16:] = b"TEST SIDE MARK00"
        p.program = bytes(prog)
    return p


def module_dir(toml: str, source: str = "void f(void) {}\n") -> Path:
    d = Path(tempfile.mkdtemp())
    (d / "module.toml").write_text(toml, encoding="utf-8")
    (d / "src").mkdir()
    (d / "src" / "m.c").write_text('#include <stdint.h>\n#include "ic705.h"\n' + source, encoding="utf-8")
    return d


BASE = """
[module]
id = "org.test.m"
name = "test"
version = "1.0.0"
license = "MIT"
sdk = ">=0.2, <0.3"
"""


class BranchTests(unittest.TestCase):
    def test_bl_round_trip(self):
        for at, target in ((0x2007F164, 0x2007F010), (0x2007F164, 0x20369AC0), (0x20005000, 0x20005008)):
            self.assertEqual(B.bl_target(B.bl_word(at, target), at), target)

    def test_bl_decodes(self):
        self.assertEqual(B.bl_target(0xEB000010, 0x20001000), 0x20001048)   # made-up: bl forward
        self.assertEqual(B.bl_target(0xEBFFFFF0, 0x20001000), 0x20000FC8)   # made-up: bl back
        self.assertIsNone(B.bl_target(0xEA000010, 0x20001000))              # b, not bl


class CfwVersionTests(unittest.TestCase):
    """The custom firmware's version."""
    def setUp(self):
        self.p = with_marker(H.Profile.load(H.PROFILES / "705-1.40-J.toml"))
        self.stamp = bytes.fromhex("49433730354d4f44fc08196b8fbaf463")

    def tearDown(self):
        H.set_cfw(None)

    def test_release_test_and_dev(self):
        H.set_cfw("A", self.stamp)
        self.assertEqual(H.cfw_version(self.p), "CFW 1.40A")
        H.set_cfw("A.24", self.stamp)
        self.assertEqual(H.cfw_version(self.p), "CFW 1.40A.24.fc08")
        self.assertIn('-DIC_CFW_VERSION="CFW 1.40A.24.fc08"', H.core_defines(self.p))
        H.set_cfw("AB.01", self.stamp)
        self.assertEqual(H.cfw_version(self.p), "CFW 1.40AB.01.fc08")
        H.set_cfw(None, self.stamp)
        self.assertEqual(H.cfw_version(self.p), "CFW 1.40 dev.fc08")

    def test_pin_log_is_off_unless_asked(self):
        H.set_pin_log(False)
        self.assertFalse(any("IC_PIN_LOG" in d for d in H.core_defines(self.p)))
        H.set_pin_log(True)
        try:
            d = " ".join(H.core_defines(self.p))
        finally:
            H.set_pin_log(False)
        self.assertIn("-DIC_PIN_LOG=1", d)
        self.assertIn("-DIC_PIN_LOG_WATCH=0x20380b4cu", d)
        self.assertIn("-DIC_PIN_LOG_MS=45000u", d)

    def test_only_addresses_of_the_replaced_words(self):
        """The profile names only the addresses of the words it replaces (no firmware bytes in it)."""
        vd = self.p.data["version_display"]
        for k in ("boot_literal", "info_value", "info_spare", "info_len"):
            self.assertIsInstance(vd[k], int, k)

    def test_bad_versions_are_refused(self):
        for bad in ("a", "A.1", "A.123", "ABC", "1.40A", "A24", ""):
            with self.assertRaises(H.HarnessError, msg=bad):
                H.set_cfw(bad)


class SideSwitchProfileTests(unittest.TestCase):
    def test_hold_is_measured_in_milliseconds(self):
        """The switch reads the firmware's ms counter (2026-12-09: a count of key scans did not
        work on a radio), and the hold window fits "hold it until the radio is up"."""
        path = H.PROFILES / "705-1.40-J.toml"
        p = with_marker(H.Profile.load(path))
        d = " ".join(H.core_defines(p))
        self.assertIn("-DIC_SS_MS_AT=0x2038090cu", d)
        self.assertIn("-DIC_SS_POWER_AT=0xfcfe3220u", d)     # P8_7 (2026-12-10, the radio's PINS.TXT)
        self.assertIn("-DIC_SS_POWER_BIT=7u", d)
        self.assertIn("-DIC_SS_HOLD_MS=2000u", d)
        self.assertIn("-DIC_SS_MAX_MS=30000u", d)
        self.assertNotIn("IC_SS_HOLD=", d)
        bad = with_marker(H.Profile.load(path))
        bad.data["side_switch"] = dict(bad.data["side_switch"], hold_ms=30000)
        with self.assertRaises(H.HarnessError):
            H.core_defines(bad)
        for k in ("IC_SS_MARKER_AT", "IC_SS_DONE_FLAG", "IC_SS_REARM_MS"):     # the IC-7300's only
            self.assertNotIn(k, d)

    def test_ic7300(self):
        """The IC-7300: P1_7, the mark read from the loader's own
        version mark (no firmware text in the profile), the SD update's flag, re-armed at each
        power-on (its "off" is a sleep with the resident part in RAM)."""
        path = H.PROFILES / "7300-1.43.toml"
        p = with_marker(H.Profile.load(path))
        d = " ".join(H.core_defines(p))
        for want in ("-DIC_SS_POWER_AT=0xfcfe3204u", "-DIC_SS_POWER_BIT=7u", "-DIC_SS_MS_AT=0x203903c4u",
                     "-DIC_SS_SIDE_FLAG=0x20390398u", "-DIC_SS_WRITE_MARKER=0x20024d60u",
                     "-DIC_SS_MARKER_AT=0x18004f00u", "-DIC_SS_DONE_FLAG=0x20390306u", "-DIC_SS_REARM_MS=1000u"):
            self.assertIn(want, d)
        self.assertNotIn("-DIC_SS_MARKER=", d)
        both = with_marker(H.Profile.load(path))
        both.data["side_switch"] = dict(both.data["side_switch"], marker_in_program=0x20006000)
        with self.assertRaises(H.HarnessError):
            H.core_defines(both)

    def test_ic705_marker_from_the_users_program(self):
        """The IC-705's side marker is not in the profile: 16 characters copied from the user's own
        program at the profile's marker_in_program."""
        p = H.Profile.load(H.PROFILES / "705-1.40-J.toml")
        ss = p.data["side_switch"]
        self.assertNotIn("marker", ss)
        with self.assertRaises(H.HarnessError):              # no program: nothing to copy from
            H.core_defines(p)
        at = ss["marker_in_program"] - B.PROGRAM_BASE
        prog = bytearray(at + 64)
        prog[at:at + 16] = b"TEST MARK 012345"
        p.program = bytes(prog)
        self.assertIn('-DIC_SS_MARKER="TEST MARK 012345"', " ".join(H.core_defines(p)))
        prog[at + 3] = 0                                     # not printable: refused
        p.program = bytes(prog)
        with self.assertRaises(H.HarnessError):
            H.core_defines(p)


    def test_ic9700(self):
        """The IC-9700: the IC-7300's form at P1_5."""
        p = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        d = " ".join(H.core_defines(p))
        for want in ("-DIC_SS_POWER_AT=0xfcfe3204u", "-DIC_SS_POWER_BIT=5u", "-DIC_SS_MS_AT=0x20410834u",
                     "-DIC_SS_SIDE_FLAG=0x204107f1u", "-DIC_SS_WRITE_MARKER=0x2005ba4cu",
                     "-DIC_SS_MARKER_AT=0x18004f00u", "-DIC_SS_DONE_FLAG=0x2041065fu", "-DIC_SS_REARM_MS=1000u"):
            self.assertIn(want, d)
        self.assertNotIn("-DIC_SS_MARKER=", d)
        self.assertEqual(p.data["side_switch"]["ms_counter"], p.data["radio"]["ms_counter"])

    def test_version_text_that_is_not_there(self):
        """[version_display] without the texts in the resident part (core/src/side_switch.c, built with
        [side_switch]) stops the build: it was left out without a word (2026-12-25)."""
        p = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        with self.assertRaisesRegex(H.HarnessError, "ic__cfw_boot, ic__cfw_info"):
            H.version_display_patch(p, b"", bytearray(), 0, {})


class ManifestTests(unittest.TestCase):
    def test_versions(self):
        self.assertTrue(H.version_ok((0, 1, 0), ">=0.1, <0.2"))
        self.assertFalse(H.version_ok((0, 2, 0), ">=0.1, <0.2"))
        self.assertTrue(H.version_ok((1, 2, 3), "==1.2.3"))

    def test_examples_load(self):
        m = H.Module.load(EXAMPLES / "key-logger")
        self.assertEqual(m.hooks, {"ui.tick": "on_tick", "key.event": "on_key"})
        self.assertEqual([s.key for s in m.settings], ["max_lines", "with_time"])

    def test_setting_range_checked(self):
        s = H.Setting("n", "int", 3, min=1, max=5)
        self.assertEqual(s.check(5), 5)
        with self.assertRaises(H.HarnessError):
            s.check(6)
        with self.assertRaises(H.HarnessError):
            H.Setting("e", "enum", "a", choices={"a": "A"}).check("b")

    def test_bad_id_rejected(self):
        with self.assertRaises(H.HarnessError):
            H.Module.load(module_dir(BASE.replace("org.test.m", "Bad Id")))

    def test_damaged_manifest_is_a_harness_error(self):
        """Not TOML, a setting without its type, a limit that is not a number:
        reported like any other fault of a module (the web UI lists them all)."""
        for toml in ("[module\nid = ", BASE + '[[settings]]\nkey = "n"\n',
                     BASE + '[[settings]]\nkey = "n"\ntype = "int"\ndefault = 1\nmin = "<b>"\n',
                     BASE + '[[settings]]\nkey = "b"\ntype = "bool"\ndefault = true\nmax = "<img>"\n',
                     BASE + '[[settings]]\nkey = "e"\ntype = "enum"\ndefault = "a"\nchoices = ["a"]\n',
                     BASE + '[[settings]]\nkey = "e"\ntype = "enum"\ndefault = "a\\"b"\nchoices = { "a\\"b" = "x" }\n',
                     BASE + "[settings]\nkey = 1\n"):
            with self.assertRaises(H.HarnessError, msg=toml):
                H.Module.load(module_dir(toml))

    def test_names_that_become_file_names_or_c_text_are_checked(self):
        with self.assertRaisesRegex(H.HarnessError, "short"):
            H.Module.load(module_dir(BASE.replace('license = "MIT"', 'license = "MIT"\nshort = "../../X"')))
        m = H.Module.load(module_dir(BASE + '[launcher]\nname = \'A",0,f},{"B\'\nentry = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "launcher"):
            H.launcher_spec(m)
        m = H.Module.load(module_dir(BASE + '[launcher]\nname = "FT8 / FT4"\nentry = "f"\n'))
        self.assertEqual(H.launcher_spec(m)["name"], "FT8 / FT4")

    def test_tx_range_is_always_rejected(self):
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        m = H.Module.load(module_dir(BASE + '[permissions]\nlist = ["tx.range"]\n'))
        with self.assertRaisesRegex(H.HarnessError, "forbidden"):
            H.check_combination([m], prof)

    def test_tx_modulation_is_allowed(self):
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        H.check_combination([H.Module.load(module_dir(BASE + '[permissions]\nlist = ["tx"]\n'))], prof)

    def test_unknown_hook_and_missing_permission(self):
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        m = H.Module.load(module_dir(BASE + '[hooks]\n"no.such" = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "unknown hook"):
            H.check_combination([m], prof)
        m = H.Module.load(module_dir(BASE + '[hooks]\n"key.event" = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "ui.input"):
            H.check_combination([m], prof)


class ModelTests(unittest.TestCase):
    """core/models.toml and the IC-7300 choices."""
    PROF = ROOT / "core" / "profiles" / "705-1.40-J.toml"

    def test_profile_model_and_default_fpu(self):
        prof = with_marker(H.Profile.load(self.PROF))
        self.assertEqual(H.model_of(prof).id, "ic705")
        self.assertEqual(H.target(prof), (H.model_of(prof), "vfpv3"))          # today's build stays the default
        self.assertEqual(H.target(prof, "ic705", "vfpv3-d16")[1], "vfpv3-d16")
        with self.assertRaisesRegex(H.HarnessError, "for the IC-705, not the IC-7300"):
            H.target(prof, "ic7300")
        with self.assertRaisesRegex(H.HarnessError, "not safe on the IC-7300"):
            H.check_fpu(H.get_model("ic7300"), "vfpv3")
        self.assertEqual(H.check_fpu(H.get_model("ic7300"), None), "vfpv3-d16")
        with self.assertRaisesRegex(H.HarnessError, "one of"):
            H.check_fpu(H.get_model("ic705"), "neon")
        # the profile's firmware-heap cap is the model's, never above
        self.assertEqual(H.fw_heap_limits(H.model_of(prof), prof)["cap"], prof.data["fw_heap"]["cap"])

    def test_missing_functions_refused_with_the_reason(self):
        ic7300, ic705 = H.get_model("ic7300"), H.get_model("ic705")
        gps = H.Module.load(EXAMPLES / "gps-nmea")
        H.check_model([gps], ic705)
        with self.assertRaisesRegex(H.HarnessError, r"IC-7300 has no GPS receiver \(permission gps.read, hook gps.nmea\)"):
            H.check_model([gps], ic7300)
        for perm, why in (("net", "wireless LAN"), ("dv.read", "D-STAR"), ("borrow.picture", "picture")):
            m = H.Module.load(module_dir(BASE + f'[permissions]\nlist = ["{perm}"]\n'))
            with self.assertRaisesRegex(H.HarnessError, why):
                H.check_model([m], ic7300)
            H.check_model([m], ic705)
        H.check_model([H.Module.load(EXAMPLES / "tick-counter")], ic7300)

    def test_optional_permissions(self):
        """[permissions] optional: a model without one does not refuse
        the module; transmitting and raw access cannot be optional."""
        ic7300, ic705 = H.get_model("ic7300"), H.get_model("ic705")
        m = H.Module.load(module_dir(BASE + '[permissions]\nlist = ["ui.draw"]\noptional = ["dv.read", "gps.read"]\n'
                                     '[hooks]\n"dv.slowdata" = "f"\n"gps.nmea" = "f"\n'))
        self.assertEqual(m.optional, {"dv.read", "gps.read"})
        self.assertIn("dv.read", m.permissions)
        self.assertEqual(m.optional_hooks(), {"dv.slowdata", "gps.nmea"})
        H.check_model([m], ic7300)
        H.check_model([m], ic705)
        H.check_combination([m], with_marker(H.Profile.load(H.PROFILES / "7300-1.43.toml")))   # the hooks the IC-7300 lacks: not joined
        for bad in ("tx", "raw"):
            with self.assertRaisesRegex(H.HarnessError, "optional cannot hold"):
                H.Module.load(module_dir(BASE + f'[permissions]\noptional = ["{bad}"]\n'))

    def test_firmware_heap_limit(self):
        import copy
        ic7300, ic705 = H.get_model("ic7300"), H.get_model("ic705")
        cap = ic7300.data["fw_heap_cap"]
        # 2026-12-20: the IC-7300's ic_fw_alloc gives the SDK's heap_a, nothing is
        # borrowed from its firmware, so a module needs no fw_heap_bytes there
        self.assertEqual(ic7300.data["fw_heap_from"], "heap_a")
        H.check_model([H.Module.load(module_dir(BASE + '[permissions]\nlist = ["heap.firmware"]\n'))], ic7300)
        # the rules for a resident part that lends the IC-7300's firmware heap, kept: checked on a copy
        ic7300 = copy.copy(ic7300)
        ic7300.data = {k: v for k, v in ic7300.data.items() if k != "fw_heap_from"}
        # measured: 101,768 free at the main screen, 52,952 used for a
        # moment at the most; the whole cap can be lent, and the firmware then keeps 1.5 times that moment
        self.assertLessEqual(cap + ic7300.data["fw_heap_reserve"], 101768)
        self.assertGreaterEqual(101768 - cap, 1.5 * 52952)
        self.assertGreaterEqual(ic7300.data["fw_heap_reserve"], 1.5 * 52952)
        undeclared = H.Module.load(module_dir(BASE + '[permissions]\nlist = ["heap.firmware"]\n'))
        H.check_model([undeclared], ic705)                       # the IC-705 does not ask (today's modules)
        with self.assertRaisesRegex(H.HarnessError, "fw_heap_bytes"):
            H.check_model([undeclared], ic7300)

        def mod(n, mid="org.test.m"):
            return H.Module.load(module_dir(BASE.replace("org.test.m", mid)
                                            + f'[permissions]\nlist = ["heap.firmware"]\n[resources]\nfw_heap_bytes = {n}\n'))
        H.check_model([mod(cap)], ic7300)
        with self.assertRaisesRegex(H.HarnessError, "above the IC-7300's limit"):
            H.check_model([mod(cap + 1)], ic7300)
        two = [mod(cap // 2 + 8, "org.test.a"), mod(cap // 2 + 8, "org.test.b")]
        H.check_model(two, ic7300, combined=False)               # SD module files: one at a time
        with self.assertRaisesRegex(H.HarnessError, "together borrow"):
            H.check_model(two, ic7300)
        with self.assertRaisesRegex(H.HarnessError, "limit of 131072"):
            H.check_model([mod(131073)], ic705, with_marker(H.Profile.load(self.PROF)))
        with self.assertRaisesRegex(H.HarnessError, "number of bytes"):
            H.check_model([mod('"lots"')], ic705)

    def test_neon_and_high_registers_recognised(self):
        neon = [("vld1.32", "{d0-d1}, [r0]"), ("vadd.i32", "q0, q0, q1"), ("vmovl.u8", "q8, d0"),
                ("vadd.f32", "d0, d1, d2"), ("vdup.32", "d0, r1"), ("vmov.8", "r0, d0[1]"), ("vorr", "d0, d1, d1"),
                ("vshr.s8", "d10, d10, #4"), ("vst3.8", "{d0-d2}, [r1]")]
        vfp = [("vadd.f32", "s0, s0, s2"), ("vadd.f64", "d0, d1, d2"), ("vldr", "d7, [pc, #8]"),
               ("vmov", "r0, r1, d7"), ("vmovle", "r0, r1, d7"), ("vmov.32", "d0[1], r2"), ("vcvt.f64.f32", "d0, s1"),
               ("vcvt.s32.f64", "s0, d1"), ("vpush", "{d8-d15}"), ("vmrs", "APSR_nzcv, fpscr"), ("vmov.f64", "d1, #36")]
        for mn, ops in neon:
            self.assertTrue(H.is_neon(mn, ops), f"{mn} {ops}")
        for mn, ops in vfp:
            self.assertFalse(H.is_neon(mn, ops), f"{mn} {ops}")
        for ops in ("d16, r0, r1", "{d8-d17}", "q8, q9, q10", "s0, d31"):
            self.assertTrue(H._HIGH_REG.search(ops), ops)
        for ops in ("d15, r0, r1", "{d8-d15}", "q7, q0, q1", "s31, d1"):
            self.assertFalse(H._HIGH_REG.search(ops), ops)


class ModelTableTests(unittest.TestCase):
    """A radio is a row of core/models.toml: the tools take a
    radio's differences from its row, and a row's item that is missing or wrong stops them."""

    def test_rows(self):
        ms = H.models()
        self.assertEqual({k: m.bit for k, m in ms.items()}, {"ic705": 1, "ic7300": 2, "ic9700": 4})
        self.assertEqual((ms["ic705"].icm, ms["ic7300"].icm), ([4, 3], [4]))
        self.assertEqual((ms["ic705"].dat, ms["ic7300"].dat), ("ic705plain", "ic7300dat"))
        self.assertEqual(ms["ic9700"].dat, "ic9700plain")
        from tools.ic705mod import split as S
        self.assertEqual(S.MODEL_BITS, {k: m.bit for k, m in ms.items()})

    def test_a_radio_not_analysed_stops_what_needs_its_values(self):
        """A row that leaves out what is not known yet: whatever needs it stops, never a default."""
        import copy
        new = copy.deepcopy(H.get_model("ic9700"))
        for item in ("fpu", "missing", "dat", "screen", "rx_ranges", "net"):
            new.data.pop(item)
            with self.assertRaisesRegex(H.HarnessError, rf"\[ic9700\]: {item} is not set"):
                new.need(item)
        for f in (lambda: new.fpu, lambda: new.missing, lambda: H.check_screen(new),
                  lambda: H.check_model([H.Module.load(EXAMPLES / "tick-counter")], new)):
            with self.assertRaisesRegex(H.HarnessError, "is not set"):
                f()
        H.check_models({"ic9700": new.data})                       # such a row itself is allowed

    def test_no_code_in_a_heap_that_cannot_hold_it(self):
        """Libraries and parts run in heap_a, or, where it cannot be executed (the IC-9700's SDRAM), in the
        block the profile's [code_heap] borrows: without one they are refused."""
        from unittest import mock
        ic9700, ic705 = H.get_model("ic9700"), H.get_model("ic705")
        prof = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        H.target(prof)
        for k, v in (("bytes", 49152 + 64), ("bytes", 1000), ("reserve", 1000)):
            wrong = H.Profile(prof.id, {**prof.data, "code_heap": {**prof.data["code_heap"], k: v}})
            with self.assertRaisesRegex(H.HarnessError, r"\[code_heap\]: bytes .* reserve at least 131072"):
                H.target(wrong)
        without = [p for p in H.all_profiles() if "code_heap" not in p.data]
        self.assertFalse(ic9700.data["heap_code"])
        lib = H.Module.load(module_dir(BASE + '[depends]\nlibraries = ["afsk"]\n'))
        part = H.Module.load(module_dir(BASE + '[[part]]\nfile = "P"\nexports = ["f"]\n'))
        for m, what in ((lib, "a library"), (part, "parts")):
            H.check_model([m], ic705)
            H.check_model([m], ic9700)
            with mock.patch.object(H, "all_profiles", lambda: without), \
                    self.assertRaisesRegex(H.HarnessError, f"{what}.* cannot hold code on the IC-9700"):
                H.check_model([m], ic9700)
        H.check_model([H.Module.load(EXAMPLES / "tick-counter")], ic9700)

    def test_bad_rows_refused(self):
        import copy
        import tomllib
        good = tomllib.loads(H.MODELS_FILE.read_text(encoding="utf-8"))
        H.check_models(good)

        def bad(change, text):
            d = copy.deepcopy(good)
            change(d)
            with self.assertRaisesRegex(H.HarnessError, text):
                H.check_models(d, "models.toml")
        bad(lambda d: d["ic9700"].pop("bit"), r"\[ic9700\] lacks bit")
        bad(lambda d: d["ic705"].pop("icm"), r"\[ic705\] lacks icm")
        bad(lambda d: d["ic9700"].update(bit=2), "bit 2 is the ic7300's already")
        bad(lambda d: d["ic9700"].update(bit=3), "one bit")
        bad(lambda d: d["ic9700"].update(icm=[5]), "module file formats")
        bad(lambda d: d["ic9700"].update(profiles="7300-"), "would take the same profile")
        bad(lambda d: d["ic9700"].update(profiles="9700"), "must be the start of its profiles' ids")
        bad(lambda d: d["ic9700"].update(fpu=["neon"]), "floating-point builds")
        bad(lambda d: d["ic9700"].update(screen=[480]), r"screen must be \[width, height\]")
        bad(lambda d: d["ic7300"].update(fw_heep_cap=1), r"\[ic7300\] has fw_heep_cap, which is not known")
        bad(lambda d: d["ic7300"]["missing"].update(wlan={"reason": "x", "hooks": []}), "'wlan' is not a permission")
        bad(lambda d: d["ic7300"]["missing"]["net"].pop("hooks"), "missing net lacks hooks")
        bad(lambda d: d.clear(), "no model")

    def test_one_screen_for_a_module_file(self):
        """ic705.h IC_SCREEN_W / _H is the screen of every radio the SDK is built for."""
        import copy
        self.assertEqual(H.sdk_screen(), (480, 272))
        for mid in ("ic705", "ic7300"):
            self.assertEqual(H.get_model(mid).screen, H.sdk_screen())
            H.check_screen(H.get_model(mid))
        other = copy.copy(H.get_model("ic7300"))
        other.data = {**other.data, "screen": [800, 480]}
        with self.assertRaisesRegex(H.HarnessError, "the IC-7300's screen is 800 x 480 .*the SDK's 480 x 272"):
            H.check_screen(other)
        H.check_screen(H.get_model("ic9700"))

    def test_dat_kinds(self):
        """A DAT is some radio's by what it holds; a file that is no known radio's is refused."""
        from tools.ic705mod import stock
        self.assertEqual(set(stock.DAT_KINDS), set(H.DAT_WRITERS))
        for m in H.models().values():
            if "dat" in m.data:
                self.assertIn(m.dat, stock.DAT_KINDS)
        for junk in (b"", b"hello", bytes(0x1000)):
            with self.assertRaisesRegex(H.HarnessError, r"not the firmware DAT of a radio the harness knows "
                                                        r"\(known: IC-705, IC-7300, IC-9700\)"):
                stock.program_of(junk)
            with self.assertRaisesRegex(H.HarnessError, "not the firmware DAT"):
                H.write_outputs(None, junk, Path(tempfile.mkdtemp()))

    def test_module_format_from_the_row(self):
        from tools.ic705mod import split as S
        p705, p7300 = (H.Profile.load(H.PROFILES / f) for f in ("705-1.40-J.toml", "7300-1.43.toml"))
        self.assertEqual((S.module_format(p705, None, True), S.module_format(p705, 3, True)), (4, 3))
        self.assertEqual(S.module_format(p7300, None, True), 4)
        with self.assertRaisesRegex(H.HarnessError, "--icm 3: the 7300-1.43 resident part reads format 4 only"):
            S.module_format(p7300, 3, True)
        with self.assertRaisesRegex(H.HarnessError, "--icm 5: the 705-1.40-J resident part reads format 3 or 4 only"):
            S.module_format(p705, 5, True)


class ProfileCheckTests(unittest.TestCase):
    """A profile's item that is missing, unknown or wrong stops the load with its name
    (H.check_profile)."""

    def setUp(self):
        import tomllib
        self.good = {f.name: tomllib.loads(f.read_text(encoding="utf-8")) for f in sorted(H.PROFILES.glob("*.toml"))}

    def bad(self, name, change, text):
        import copy
        d = copy.deepcopy(self.good[name])
        change(d)
        with self.assertRaisesRegex(H.HarnessError, text):
            H.check_profile(d, name)

    def test_the_profiles_pass(self):
        self.assertGreaterEqual(len(self.good), 2)
        for name, d in self.good.items():
            H.check_profile(d, name)
        self.assertEqual({p.id for p in H.all_profiles()}, {d["firmware"]["id"] for d in self.good.values()})

    def test_every_item_a_section_must_have(self):
        """Each must-have item of each section, taken out of each profile that has the section."""
        n = 0
        for name, d in self.good.items():
            for sec, (must, _) in H.PROFILE_SECTIONS.items():
                if sec not in d:
                    continue
                if sec == "net" and "kind" in d[sec]:            # the wired LAN's own items (without kind: the WLAN's)
                    must = [k for k in H.NET_LAN_ITEMS[0] if k != "kind"]
                for k in must:
                    self.bad(name, lambda x, sec=sec, k=k: x[sec].pop(k), rf"\[{sec}\] lacks {k}")
                    n += 1
            for s in d["sites"]:
                for k in H.SITE_ITEMS[0]:
                    self.bad(name, lambda x, s=s, k=k: x["sites"][s].pop(k), rf"\[sites.{s}\] lacks {k}")
                    n += 1
            for h in d["hooks"]:
                for k in H.HOOK_ITEMS[0]:
                    self.bad(name, lambda x, h=h, k=k: x["hooks"][h].pop(k), rf'\[hooks."{h}"\] lacks {k}')
                    n += 1
        self.assertGreater(n, 300)

    def test_sections_that_must_be_there(self):
        for name in self.good:
            for sec in H.PROFILE_ALWAYS:
                self.bad(name, lambda x, sec=sec: x.pop(sec), rf"no \[{sec}\]")
            self.bad(name, lambda x: x["hooks"].pop("ui.tick"), "ui.tick")

    def test_unknown_names_refused(self):
        name = "7300-1.43.toml"
        self.bad(name, lambda x: x["voice_tx"].update(sned=1), r"\[voice_tx\] has sned, which is not known")
        self.bad(name, lambda x: x.update(voice_txx={}), r"\[voice_txx\] is not a section the harness knows")
        self.bad(name, lambda x: x["sites"]["touch"].update(orignal=1), r"\[sites.touch\] has orignal")
        self.bad(name, lambda x: x["hooks"]["key.event"].update(only_nonzer=True), "has only_nonzer")
        self.bad(name, lambda x: x["hooks"]["key.event"].update(kind="after_reslt"), "kind 'after_reslt' is not one of")
        self.bad(name, lambda x: x["hooks"]["key.event"].update(site="keyscn"), "names the site 'keyscn'")
        self.bad(name, lambda x: x["hooks"]["key.event"].update(permissions=["ui.inptu"]), "unknown permissions")
        self.bad(name, lambda x: x["sites"]["touch"].update(context="thread"), "context 'thread' must be one of")
        self.bad(name, lambda x: x["sdk"].update(lacks=["wlan"]), r"\[sdk\] lacks: unknown permissions")
        self.bad(name, lambda x: x["touch_targets"][0].pop("when_at"), r"\[\[touch_targets\]\] 1 lacks when_at")

    def test_items_that_come_together(self):
        self.bad("7300-1.43.toml", lambda x: x["hooks"]["touch.event"].pop("after_call"), "kind after_r0_r1 needs after_call")
        self.bad("7300-1.43.toml", lambda x: x["hooks"]["display.flip"].pop("buffer"), "kind before_buffer needs buffer")
        self.bad("7300-1.43.toml", lambda x: x["radio"].pop("power_off"), "power, power_off come together")
        self.bad("7300-1.43.toml", lambda x: x["text"].pop("vg_clear"), "one of the two")
        self.bad("705-1.40-J.toml", lambda x: x["text"].pop("layers"), "bind, clear, context, layers, layer, heights_at, surfaces_at come together; it lacks layers")
        self.bad("705-1.40-J.toml", lambda x: x["text"].update(vg_clear=1), "one of the two")
        self.bad("705-1.40-J.toml", lambda x: x["launcher"].pop("popup"), "come together; it lacks popup")
        self.bad("9700-1.50.toml", lambda x: x["launcher"].pop("popup"), "come together; it lacks popup")
        self.bad("9700-1.50.toml", lambda x: x["gps"].pop("select"), r"\[gps\]: valid, select come together; it lacks select")
        self.bad("9700-1.50.toml", lambda x: x["gps"].update(valid=0x204114CF), r"\[gps\] valid must be \[address, mask")
        self.bad("9700-1.50.toml", lambda x: x["launcher"].update(popup=True), "popup is an address, or false")
        self.bad("705-1.40-J.toml", lambda x: x["borrow"]["picture"].pop("size"), r"\[borrow.picture\] lacks size")
        self.bad("705-1.40-J.toml", lambda x: x["update_guard"].update(site="nowhere"), "update_guard")

    def test_transmitting_needs_the_radios_own_judgement(self):
        """[voice_tx] builds the transmit requests: never without the stock "may transmit" judgement,
        the transmit state and the time-out's counter (the owner's rules for transmitting)."""
        with_tx = [n for n, d in self.good.items() if "voice_tx" in d]
        self.assertGreaterEqual(len(with_tx), 2)                # the IC-705 and the IC-7300
        for name in with_tx:
            self.bad(name, lambda x: x["radio"].pop("tx_check"), r"\[voice_tx\] \(transmitting\) needs \[radio\] tx_check")
            self.bad(name, lambda x: x["radio"].pop("tx_state"), r"needs \[radio\] tx_state")
        self.bad("7300-1.43.toml", lambda x: (x["radio"].pop("ms_counter"), x.pop("side_switch")), "needs .*ms_counter")
        import copy
        d = copy.deepcopy(self.good["7300-1.43.toml"])          # a radio without transmitting joined: nothing asked
        for k in ("tx_check", "tx_state"):
            d["radio"].pop(k)
        d.pop("voice_tx")
        H.check_profile(d, "x")

    def test_values_checked(self):
        name = "705-1.40-J.toml"
        self.bad(name, lambda x: x["firmware"].update(id="IC-705"), "must be <model>-<version>")
        self.bad(name, lambda x: x["firmware"].update(program_sha256="1234"), "64 hex digits")
        self.bad(name, lambda x: x["memory"].update(code_end=x["memory"]["code_start"]), "does not hold")
        self.bad(name, lambda x: x["memory"].update(heap_a=[1]), r"heap_a must be \[start, end\]")

    def test_a_file_is_checked_when_loaded(self):
        d = Path(tempfile.mkdtemp())
        text = (H.PROFILES / "7300-1.43.toml").read_text(encoding="utf-8")
        f = d / "x.toml"
        f.write_text(text.replace("rescan_busy = ", "rescan_bussy = "), encoding="utf-8")
        with self.assertRaisesRegex(H.HarnessError, r"x.toml \[voice_tx\] lacks rescan_busy"):
            H.Profile.load(f)
        f.write_text(text + "\n[[[", encoding="utf-8")
        with self.assertRaisesRegex(H.HarnessError, "x.toml: cannot be read as a profile"):
            H.Profile.load(f)
        with self.assertRaisesRegex(H.HarnessError, "cannot be read as a profile"):
            H.Profile.load(d / "none.toml")


@unittest.skipUnless(PROGRAM.exists() and shutil.which(B.GCC), "needs work/705J140/program.bin and arm-none-eabi-gcc")
class EarlyCopyTests(unittest.TestCase):
    """[memory] run and [sites.early]: the resident part carried past
    code_end in the image and copied to where it runs before the program sets its variables up.
    Tried on the IC-705's program with a profile that asks for it (the IC-9700 is built this way)."""
    RUN = [0x20700000, 0x20719C00]                 # any RAM above the image: only the copy is run here

    def profile(self, **mem):
        import copy
        prof = copy.deepcopy(H.Profile.load(H.PROFILES / "705-1.40-J.toml"))
        program = PROGRAM.read_bytes()
        prof.program = program                     # as detect_profile gives it
        at = next(a for a in range(0x20005060, 0x200050E0, 4)
                  if B.bl_target(struct.unpack_from("<I", program, a - 0x20005000)[0], a))
        prof.data["memory"].update({"code_end": 0x20370000, "run": self.RUN, **mem})      # too little room for it
        prof.data["sites"]["early"] = {"at": at, "context": "task",
                                       "original": B.bl_target(struct.unpack_from("<I", program, at - 0x20005000)[0], at)}
        return prof, program

    def build(self, prof, program, mod="tick-counter"):
        from unittest import mock
        from tools.ic705mod import split as S
        with mock.patch.object(H, "detect_profile", lambda _: prof):
            return S.build_split(program, [EXAMPLES / mod], {}, Path(tempfile.mkdtemp()), sd=True)

    def test_image(self):
        """What the image holds and which calls reach it. The copy itself is not run here."""
        prof, program = self.profile()
        H.check_profile(prof.data, "x")
        res = self.build(prof, program)
        e, mem, site = res.report["early_copy"], prof.data["memory"], prof.data["sites"]["early"]
        word = lambda a: struct.unpack_from("<I", res.program, a - 0x20005000)[0]
        src, to = int(e["from"], 16), int(e["to"], 16)
        self.assertEqual((to, src % 32, e["bytes"] % 8), (self.RUN[0], 0, 0))
        self.assertEqual(0x20005000 + len(res.program), src + e["bytes"])             # nothing after the copied bytes
        self.assertGreater(src + e["bytes"], mem["code_end"])                         # it does not fit below code_end
        # the stock call at the site now enters the copy routine, which holds where to go on, and the
        # addresses it copies from, to and up to, among its words
        self.assertEqual(B.bl_target(word(site["at"]), site["at"]), mem["code_start"])
        words = {word(a) for a in range(mem["code_start"], src, 4)}
        self.assertLessEqual({src, to, to + e["bytes"], site["original"]}, words)
        # the hooks' calls go to where the resident part runs, not to its copy in the image
        for s in (x for x in res.report["sites"] if x != "early"):
            at = prof.sites[s]["at"]
            t = B.bl_target(word(at), at)
            self.assertTrue(self.RUN[0] <= t < self.RUN[1], s)
        base = int(res.report["split"]["module_base"], 16)
        self.assertEqual(base + res.report["split"]["module_area"], self.RUN[1])
        self.assertGreaterEqual(base, to + res.report["split"]["resident_bytes"])
        # the program between is the stock one but for the sites
        same = sum(a != b for a, b in zip(program, res.program))
        self.assertLess(same, 200)

    def test_refused(self):
        prof, program = self.profile()
        for change, text in ((lambda d: d["sites"].pop("early"), "come together"),
                             (lambda d: d["memory"].pop("run"), "come together"),
                             (lambda d: d["memory"].update(run=[0x20360000, 0x20380000]), "above code_end"),
                             (lambda d: d["memory"].update(run=[0x20700010, 0x20710000]), "multiples of 0x100"),
                             (lambda d: d["hooks"]["ui.tick"].update(site="early"), "not a hook's")):
            import copy
            d = copy.deepcopy(prof.data)
            change(d)
            with self.assertRaisesRegex(H.HarnessError, text):
                H.check_profile(d, "x")
        prof.data["sites"]["early"]["original"] += 4
        with self.assertRaisesRegex(H.HarnessError, "site early .* is not the expected BL"):
            self.build(prof, program)
        small, program = self.profile(run=[0x20700000, 0x20704000])
        with self.assertRaises(H.HarnessError):                                        # the linker: the area is too small
            self.build(small, program)
        from unittest import mock
        with mock.patch.object(H, "detect_profile", lambda _: small), \
                self.assertRaisesRegex(H.HarnessError, "needs the split build"):
            H.build(program, [EXAMPLES / "tick-counter"], {}, Path(tempfile.mkdtemp()))


@unittest.skipUnless(PROGRAM.exists() and shutil.which(B.GCC), "needs work/705J140/program.bin and arm-none-eabi-gcc")
class FpuBuildTests(unittest.TestCase):
    """--fpu vfpv3-d16: the build is checked by disassembly."""
    FPU = BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["fpu"]\n'
    SRC = "volatile double x = 1.5;\nvoid f(void) { x = x * 3.25 + 1.0; }\n"

    def test_d16_build_passes_its_check(self):
        res = H.build(PROGRAM.read_bytes(), [module_dir(self.FPU, self.SRC)], None, Path(tempfile.mkdtemp()),
                      fpu="vfpv3-d16")
        self.assertEqual(res.report["model"], "ic705")
        self.assertEqual(res.report["fpu"]["build"], "vfpv3-d16")
        self.assertEqual(res.report["fpu"]["check"]["d16_d31_or_neon"], 0)
        self.assertGreater(res.report["fpu"]["check"]["vfp_instructions"], 0)

    def test_default_build_is_not_checked(self):
        res = H.build(PROGRAM.read_bytes(), [module_dir(self.FPU, self.SRC)], None, Path(tempfile.mkdtemp()))
        self.assertEqual(res.report["fpu"], {"build": "vfpv3", "neon_off": []})

    def test_neon_in_a_d16_build_is_refused(self):
        d = module_dir(self.FPU, self.SRC)
        (d / "src" / "n.S").write_text(".syntax unified\n.fpu neon\n.text\n.global g\n.type g, %function\n"
                                       "g: vadd.i32 q0, q0, q1\n bx lr\n", encoding="ascii")
        (d / "src" / "m.c").write_text("void g(void);\nvoid f(void) { g(); }\n", encoding="ascii")
        with self.assertRaisesRegex(H.HarnessError, "vfpv3-d16 but uses d16-d31 or NEON.*vadd.i32"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()), fpu="vfpv3-d16")

    def test_check_for_ic7300(self):
        r = H.check_for_model([module_dir(self.FPU, self.SRC)], "ic7300", out=Path(tempfile.mkdtemp()))
        self.assertEqual(r[0]["fpu"], "vfpv3-d16")
        self.assertEqual(r[0]["check"]["d16_d31_or_neon"], 0)


@unittest.skipUnless(PROGRAM.exists() and shutil.which(B.GCC), "needs work/705J140/program.bin and arm-none-eabi-gcc")
class BuildTests(unittest.TestCase):
    def test_two_modules_share_the_keyscan_site(self):
        prog = PROGRAM.read_bytes()
        res = H.build(prog, [EXAMPLES / "tick-counter", EXAMPLES / "key-logger"],
                      {"org.ic705cleanroom.key-logger": {"max_lines": 8}}, Path(tempfile.mkdtemp()))
        site = struct.unpack_from("<I", res.program, 0x2007F164 - B.PROGRAM_BASE)[0]
        self.assertEqual(B.bl_target(site, 0x2007F164), res.symbols["ic__site_keyscan"])
        self.assertEqual(res.symbols["ic__site_keyscan"], B.FREE_START)
        # everything outside the site words (this one, the core's: the update guard when it is on,
        # the text's display.flip) and the appended payload is unchanged
        # and the version display's 4 words
        self.assertEqual(res.report["version_display"], ["0x20164708", "0x20180e24", "0x20180e54", "0x20180e5c"])
        at = 0
        for s in sorted(int(v, 16) - B.PROGRAM_BASE
                        for v in [*res.report["sites"].values(), *res.report["version_display"]]) + [len(prog)]:
            self.assertEqual(res.program[at:s], prog[at:s])
            at = s + 4
        self.assertEqual([m["id"] for m in res.report["modules"]],
                         ["org.ic705cleanroom.tick-counter", "org.ic705cleanroom.key-logger"])
        self.assertEqual(res.report["modules"][1]["settings"], {"max_lines": 8, "with_time": True})

    def test_update_guard_is_off_until_a_way_back_works(self):
        """2026-12-09: the POWER hold did not switch sides on a radio, so builds leave the updater alone"""
        prog = PROGRAM.read_bytes()
        res = H.build(prog, [EXAMPLES / "tick-counter"], None, Path(tempfile.mkdtemp()))
        self.assertNotIn("update_write", res.report["sites"])
        self.assertEqual(res.program[0x20071DD8 - B.PROGRAM_BASE:0x20071DDC - B.PROGRAM_BASE],
                         prog[0x20071DD8 - B.PROGRAM_BASE:0x20071DDC - B.PROGRAM_BASE])

    def test_update_guard_never_calls_the_writer(self):
        """core/src/update_guard.c: the updater's writer call goes to a stub that returns -19"""
        from unittest import mock
        prog = PROGRAM.read_bytes()
        with mock.patch.object(H, "update_guard_on", return_value=True):
            res = H.build(prog, [EXAMPLES / "tick-counter"], None, Path(tempfile.mkdtemp()))
        at = 0x20071DD8
        self.assertEqual(B.bl_target(struct.unpack_from("<I", prog, at - B.PROGRAM_BASE)[0], at), 0x2006DB48)
        stub = res.symbols["ic__site_update_write"]
        self.assertEqual(B.bl_target(struct.unpack_from("<I", res.program, at - B.PROGRAM_BASE)[0], at), stub)
        self.assertIn("update_write", res.report["sites"])
        code = res.program[stub - B.PROGRAM_BASE:stub - B.PROGRAM_BASE + 32]
        self.assertNotIn(struct.pack("<I", 0x2006DB48), code)          # no way on to the writer
        self.assertIn(struct.pack("<I", 0xE3E00012), code)             # mvn r0, #18: the writer's own -19
        self.assertIn("ic__ug_refuse", res.symbols)

    def test_audio_rx_site(self):
        prog = PROGRAM.read_bytes()
        res = H.build(prog, [EXAMPLES / "rx-level"], None, Path(tempfile.mkdtemp()))
        site = struct.unpack_from("<I", res.program, 0x200FFD34 - B.PROGRAM_BASE)[0]
        self.assertEqual(B.bl_target(site, 0x200FFD34), res.symbols["ic__site_audio_rx"])
        self.assertIn("m_org_ic705cleanroom_rx_level__on_audio", res.symbols)

    def test_split_build_fills_the_hook_table(self):
        """Stage 1: the module linked apart, at a fixed address
        after the resident part; the table holds its hook functions (Thumb)."""
        from tools.ic705mod import split as S
        prog = PROGRAM.read_bytes()
        res = S.build_split(prog, EXAMPLES / "rx-level", None, Path(tempfile.mkdtemp()))
        sp = res.report["split"]
        base = int(sp["module_base"], 16)
        self.assertEqual(base % S.SLOT_ALIGN, 0)
        self.assertGreaterEqual(base, B.FREE_START + sp["resident_bytes"])
        # every site of the profile is replaced and points into the resident part
        for site, at in res.report["sites"].items():
            at = int(at, 16)
            word = struct.unpack_from("<I", res.program, at - B.PROGRAM_BASE)[0]
            self.assertEqual(B.bl_target(word, at), res.symbols[f"ic__site_{site}"])
        table = res.symbols["ic__hook_slots"]
        i = sp["hooks"].index("audio.rx")
        slot = struct.unpack_from("<I", res.program, table + 4 * i - B.PROGRAM_BASE)[0]
        self.assertEqual(slot & ~1, res.symbols["m_org_ic705cleanroom_rx_level__on_audio"])
        self.assertEqual(slot & 1, 1)                       # Thumb
        self.assertGreaterEqual(slot & ~1, base)
        j = sp["hooks"].index("display.flip")              # a hook the module does not use: empty
        self.assertEqual(struct.unpack_from("<I", res.program, table + 4 * j - B.PROGRAM_BASE)[0], 0)

    def test_sd_build_writes_a_module_file(self):
        """Stage 2: the program holds the resident part and its
        loader with an empty table; the module file carries what the loader checks."""
        from tools.ic705mod import split as S
        import zlib
        out = Path(tempfile.mkdtemp())
        res = S.build_split(PROGRAM.read_bytes(), EXAMPLES / "rx-level", None, out, sd=True, icm=3)
        sp = res.report["split"]
        self.assertTrue(sp["sd"])
        self.assertIn("ic__loader_tick", res.symbols)
        table = res.symbols["ic__hook_slots"]
        for i in range(len(sp["hooks"])):                    # empty until the loader fills it
            self.assertEqual(struct.unpack_from("<I", res.program, table + 4 * i - B.PROGRAM_BASE)[0], 0)
        self.assertFalse((out / "MODS" / "ACTIVE.TXT").exists())   # the user's to write
        name = (out / "MODS" / "LIST.TXT").read_text().strip()
        icm = (out / "MODS" / name).read_bytes()
        (magic, fmt, p0, p1, a0, a1, base, image, bss, hooks_off, nhooks, perms, entry, crc,
         stop, order) = struct.unpack_from("<4sI2I2I10I", icm)
        self.assertEqual((magic, fmt), (b"ICMD", 3))
        self.assertEqual(base, int(sp["module_base"], 16))
        self.assertEqual(hooks_off, S.HEAD + image)
        self.assertEqual(len(icm), S.HEAD + image + 8 * nhooks)
        self.assertEqual(crc, zlib.crc32(icm[0x60:]) & 0xFFFFFFFF)
        self.assertEqual((entry, stop, order), (0, 0, 100))     # no [launcher]: listed by its short name
        self.assertEqual(icm[0x60:0x78].rstrip(bytes(1)), name[:-4].encode())
        self.assertEqual(struct.unpack_from("<I", icm, 0x78)[0], 0xFFFFFFFF)
        self.assertEqual(perms & 0x80000000, 0)               # tx.range never
        import hmac, hashlib                                  # stage 3: signed with the user's key
        unsigned = icm[:S.SIG] + bytes(32) + icm[S.SIG + 32:]
        self.assertEqual(icm[S.SIG:S.SIG + 32], hmac.new(S.module_key(), unsigned, hashlib.sha256).digest())
        hook, fn = struct.unpack_from("<II", icm, hooks_off)
        self.assertEqual(sp["hooks"][hook], "audio.rx")
        self.assertEqual(fn & ~1, res.symbols["m_org_ic705cleanroom_rx_level__on_audio"])

    def test_sd_build_writes_a_format4_file(self):
        """The IC-705's default since 2026-12-18: format 4, the module
        moved by its relocation list, the SDK by number, no firmware or resident build named."""
        from tools.ic705mod import split as S
        import zlib
        out = Path(tempfile.mkdtemp())
        res = S.build_split(PROGRAM.read_bytes(), EXAMPLES / "rx-level", None, out, sd=True)
        sp = res.report["split"]
        self.assertEqual(sp["icm_format"], 4)
        name = (out / "MODS" / "LIST.TXT").read_text().strip()
        icm = (out / "MODS" / name).read_bytes()
        magic, fmt, bits, _, nimp, nrel, link, image, bss, hooks_off, nhooks = struct.unpack_from("<4sI9I", icm)
        text = (EXAMPLES / "rx-level" / "module.toml").read_text(encoding="utf-8")
        models = tomllib.loads(text)["module"].get("models", ["ic705"])       # the radios the sample names
        self.assertIn("ic705", models)
        self.assertEqual((magic, fmt, bits), (b"ICMD", 4, sum(S.MODEL_BITS[x] for x in models)))
        self.assertEqual(link, int(sp["module_base"], 16))
        self.assertEqual(hooks_off, S.HEAD4 + image)
        self.assertEqual(len(icm), S.HEAD4 + image + 8 * nhooks + 8 * nimp + 4 * nrel)
        self.assertEqual(struct.unpack_from("<I", icm, 0x34)[0], zlib.crc32(icm[0x60:]) & 0xFFFFFFFF)
        hook, fn = struct.unpack_from("<II", icm, hooks_off)
        self.assertEqual(hook, S.abi_hooks()["audio.rx"])
        self.assertEqual(fn & ~1, res.symbols["m_org_ic705cleanroom_rx_level__on_audio"])
        # no `models` in the module.toml: for the radio it is built for only
        d = Path(tempfile.mkdtemp()) / "rx-level"
        shutil.copytree(EXAMPLES / "rx-level", d)
        (d / "module.toml").write_text("".join(x for x in text.splitlines(True) if not x.startswith("models")), encoding="utf-8")
        self.assertNotIn("models", tomllib.loads((d / "module.toml").read_text(encoding="utf-8"))["module"])
        out = Path(tempfile.mkdtemp())
        S.build_split(PROGRAM.read_bytes(), d, None, out, sd=True)
        icm = (out / "MODS" / (out / "MODS" / "LIST.TXT").read_text().strip()).read_bytes()
        self.assertEqual(struct.unpack_from("<4s2I", icm), (b"ICMD", 4, S.MODEL_BITS["ic705"]))

    def test_optional_entries_in_a_format4_file(self):
        """One module file for the IC-705 and the IC-7300 with [permissions] optional: its hook and
        the functions only the optional permission allows are marked for the loader."""
        from tools.ic705mod import split as S
        src = ('void on_dv(const uint8_t *d, uint32_t n) { (void)d; (void)n; }\n'
               'void on_tick(void) { struct ic_gps_fix f; if (ic_has("gps.read")) ic_gps_fix(&f); }\n')
        d = module_dir(BASE.replace('sdk = ">=0.2, <0.3"', 'sdk = ">=0.2, <0.3"\nmodels = ["ic705", "ic7300"]\nshort = "OPT"')
                       + '[permissions]\nlist = ["log"]\noptional = ["dv.read", "gps.read"]\n'
                       '[hooks]\n"dv.slowdata" = "on_dv"\n"ui.tick" = "on_tick"\n', src)
        out = Path(tempfile.mkdtemp())
        S.build_split(PROGRAM.read_bytes(), d, None, out, sd=True, fpu="vfpv3-d16")
        icm = (out / "MODS" / "OPT.ICM").read_bytes()
        _, fmt, bits, _, nimp, nrel, link, image, bss, hooks_off, nhooks = struct.unpack_from("<4sI9I", icm)
        self.assertEqual((fmt, bits), (4, S.MODEL_BITS["ic705"] | S.MODEL_BITS["ic7300"]))
        ents = {h & 0xFFFF: h for h, _ in struct.iter_unpack("<II", icm[hooks_off:hooks_off + 8 * nhooks])}
        hk = S.abi_hooks()
        self.assertTrue(ents[hk["dv.slowdata"]] & S.HOOK_OPTIONAL)
        self.assertFalse(ents[hk["ui.tick"]] & S.HOOK_OPTIONAL)
        imps = {n & 0x1FFFFFFF: n for _, n in struct.iter_unpack("<II", icm[hooks_off + 8 * nhooks:][:8 * nimp])}
        exp = S.abi_exports()
        self.assertTrue(imps[exp["ic_gps_fix"][0]] & S.IMPORT_OPTIONAL)
        self.assertFalse(imps[exp["ic_has"][0]] & S.IMPORT_OPTIONAL)

    def test_sd_build_limits_and_no_stale_list(self):
        """More modules than the loader lists is an error at build time; a build
        that fails part way leaves no LIST.TXT of an earlier build behind."""
        from tools.ic705mod import split as S
        prog = PROGRAM.read_bytes()
        out = Path(tempfile.mkdtemp())
        with self.assertRaisesRegex(H.HarnessError, "at most"):
            S.build_split(prog, [EXAMPLES / "rx-level"] * (S.MAX_MODS + 1), None, out, sd=True)
        res = S.build_split(prog, [EXAMPLES / "rx-level", EXAMPLES / "settings-demo"],
                            {"org.ic705cleanroom.settings-demo": {"count": 3}}, out, sd=True)
        self.assertEqual((out / "MODS" / "LIST.TXT").read_bytes(), b"LEVEL.ICM\r\nSETDEMO.ICM\r\n")
        mods = res.report["sd_modules"]                      # every module's settings are in the report
        self.assertEqual([m["settings"].get("count") for m in mods], [None, 3])
        self.assertTrue(all(len(m["source_sha256"]) == 64 for m in mods))
        with self.assertRaises(H.HarnessError):               # the second module cannot be built
            S.build_split(prog, [EXAMPLES / "rx-level", Path(tempfile.mkdtemp())], None, out, sd=True)
        self.assertFalse((out / "MODS" / "LIST.TXT").exists())

    def test_parts_are_tied_to_the_build_of_their_module(self):
        """The word 0x0C of a module and its parts: the same for the same sources, another for a module built apart
        (its functions elsewhere), so the loader refuses to mix them; never 0."""
        from tools.ic705mod import split as S
        prog = PROGRAM.read_bytes()

        def marks(d):
            out = Path(tempfile.mkdtemp())
            S.build_split(prog, [d], None, out, sd=True)
            return {n: struct.unpack_from("<I", (out / "MODS" / n).read_bytes(), 12)[0]
                    for n in ("PARTDEMO.ICM", "PDEMOA.ICP", "PDEMOB.ICP")}
        first = marks(EXAMPLES / "part-demo")
        self.assertEqual(len(set(first.values())), 1, first)
        self.assertNotIn(0, first.values())
        d = Path(tempfile.mkdtemp()) / "part-demo"            # the same sources in another folder: the same files
        shutil.copytree(EXAMPLES / "part-demo", d)
        self.assertEqual(marks(d), first)
        c = d / "src" / "main.c"                              # one variable more (used: else the linker drops it)
        text = c.read_text(encoding="utf-8")
        self.assertEqual((text.count("volatile uint32_t demo_counter = 5;"), text.count("    if (!started) {")), (1, 1))
        c.write_text(text.replace("volatile uint32_t demo_counter = 5;", "volatile uint32_t pd_more = 7, demo_counter = 5;")
                     .replace("    if (!started) {", "    pd_more++;\n    if (!started) {"), encoding="utf-8")
        other = marks(d)
        self.assertEqual(len(set(other.values())), 1, other)
        self.assertNotEqual(set(other.values()), set(first.values()))

    def test_verify_checks_the_program_and_the_module_files_themselves(self):
        """verify: the mod program differs from the stock one only at the hook
        sites (a BL into the added code) and after its end; a module file must
        be for the resident part that is in the program (the loader's checks)."""
        import json
        from tools.ic705mod import split as S
        from tools.ic705mod import verify as V
        prog = PROGRAM.read_bytes()
        out = Path(tempfile.mkdtemp())
        res = S.build_split(prog, [EXAMPLES / "rx-level"], None, out, sd=True, icm=3)   # format 3's ABI words
        rep = json.loads(json.dumps(res.report))
        self.assertEqual(V._program_changes(prog, res.program, rep, B.PROGRAM_BASE), "")
        bad = bytearray(res.program)
        bad[0x1000] ^= 1                                      # a byte of the firmware's own code
        self.assertIn(hex(B.PROGRAM_BASE + 0x1000), V._program_changes(prog, bytes(bad), rep, B.PROGRAM_BASE))
        site = int(rep["sites"]["keyscan"], 16) - B.PROGRAM_BASE
        bad = bytearray(res.program)
        bad[site:site + 4] = prog[site:site + 4]              # the site still calls the firmware's function
        self.assertIn("BL", V._program_changes(prog, bytes(bad), rep, B.PROGRAM_BASE))
        self.assertTrue(V._program_changes(prog, res.program + b"\0", rep, B.PROGRAM_BASE))
        ctx = {"profile": H.detect_profile(prog), "mod_program": res.program}
        checks = V._icm_checks(out, rep, ctx)
        self.assertTrue(all(c.passed for c in checks), [c.name for c in checks if not c.passed])
        # the same file against another resident part (its ABI words differ): refused, as the loader would
        other = bytearray(res.program)
        at = res.symbols["ic__loader_abi"] - B.PROGRAM_BASE
        other[at] ^= 1
        failed = [c.name for c in V._icm_checks(out, rep, {**ctx, "mod_program": bytes(other)}) if not c.passed]
        self.assertEqual(len(failed), 1, failed)
        # a module file on the card that the report does not know
        (out / "MODS" / "EXTRA.ICM").write_bytes(b"x")
        self.assertFalse(all(c.passed for c in V._icm_checks(out, rep, ctx)))

    def test_verify_checks_format4_files(self):
        """verify on module files of format 4 (the IC-705's default): all pass as built; a changed
        byte (CRC, signature), a file for another radio, an import this resident lacks: refused."""
        import hashlib, hmac, json, zlib
        from tools.ic705mod import split as S
        from tools.ic705mod import verify as V
        prog = PROGRAM.read_bytes()
        out = Path(tempfile.mkdtemp())
        res = S.build_split(prog, [EXAMPLES / "settings-demo"], None, out, sd=True)
        rep = json.loads(json.dumps(res.report))
        ctx = {"profile": H.detect_profile(prog), "mod_program": res.program}
        checks = V._icm_checks(out, rep, ctx)
        self.assertTrue(all(c.passed for c in checks), [(c.name, c.detail) for c in checks if not c.passed])
        f = out / "MODS" / rep["sd_modules"][0]["file"]
        good = f.read_bytes()

        def failed_with(data: bytes) -> list[str]:
            d = bytearray(data)
            d[0x34:0x38] = struct.pack("<I", zlib.crc32(bytes(d[0x60:])) & 0xFFFFFFFF)
            d[S.SIG:S.SIG + 32] = bytes(32)
            d[S.SIG:S.SIG + 32] = hmac.new(S.module_key(), bytes(d), hashlib.sha256).digest()
            f.write_bytes(bytes(d))
            rep["sd_modules"][0]["sha256"] = hashlib.sha256(bytes(d)).hexdigest()
            return [c.name for c in V._icm_checks(out, rep, ctx) if not c.passed]
        other = bytearray(good)
        struct.pack_into("<I", other, 8, S.MODEL_BITS["ic7300"])
        self.assertEqual(len(failed_with(bytes(other))), 1)
        nimp = struct.unpack_from("<I", good, 0x10)[0]
        isize, nent = struct.unpack_from("<I", good, 0x1C)[0], struct.unpack_from("<I", good, 0x28)[0]
        self.assertGreater(nimp, 0)
        lacking = bytearray(good)
        struct.pack_into("<I", lacking, S.HEAD4 + isize + 8 * nent + 4, 0x7FFF)
        self.assertEqual(len(failed_with(bytes(lacking))), 1)
        f.write_bytes(good[:-1] + bytes([good[-1] ^ 1]))
        rep["sd_modules"][0]["sha256"] = hashlib.sha256(f.read_bytes()).hexdigest()
        bad = [c.name for c in V._icm_checks(out, rep, ctx) if not c.passed]
        self.assertTrue(any("CRC" in n for n in bad) and any("署名" in n for n in bad), bad)

    def _verify_with_fakes(self, sd_runs):
        """verify() around stand-ins for the checks that need the firmware and the
        emulator: what it does with their results, the card files and a fault."""
        import json
        from tools.ic705mod import verify as V
        out = Path(tempfile.mkdtemp())
        (out / "report.json").write_text(json.dumps({
            "profile": "p", "sdk": "0.1", "modules": [], "mod_dat_sha256": "abc", "split": {"sd": True},
            "symbols": {"ic__site_keyscan": "0x10"}, "payload": {"start": "0x0", "bytes": 4, "limit": 8}}),
            encoding="utf-8")
        (out / "verified.json").write_text("{}", encoding="utf-8")       # of an earlier run

        class FakeEmu:
            def __call__(self, **a):
                return {"instructions": 1, "calls": 1, "max_per_call": 1}

            def close(self):
                pass
        saved = V._static, V._icm_checks, V._sd_runs, V.testrun.Emulator, V.testrun.ensure_boot
        V._static = lambda o, d, r: ([V.Check("static", True)], {})
        V._icm_checks = lambda o, r, c=None: []
        V._sd_runs = sd_runs
        V.testrun.Emulator = FakeEmu
        V.testrun.ensure_boot = lambda *a, **k: (out / "boot.snap", {"side": 0, "display": 1, "warnings": "00000000"})
        try:
            return out, V
        finally:
            self.addCleanup(lambda: [setattr(V, "_static", saved[0]), setattr(V, "_icm_checks", saved[1]),
                                     setattr(V, "_sd_runs", saved[2]), setattr(V.testrun, "Emulator", saved[3]),
                                     setattr(V.testrun, "ensure_boot", saved[4])])

    def test_verify_puts_the_given_files_on_its_cards(self):
        import json
        seen = []
        out, V = self._verify_with_fakes(lambda o, r, e, s, emu, extra=None: (seen.append(extra) or ([], [])))
        cty = out / "CTY.BIN"
        cty.write_bytes(b"cty")
        res = V.verify(out, b"", out / "e", {"IC-705\\FT8\\CTY.BIN": cty, "IC-705/X.TXT": b"x"})
        self.assertTrue(res["passed"], res["checks"])
        self.assertEqual(seen, [{"IC-705/FT8/CTY.BIN": b"cty", "IC-705/X.TXT": b"x"}])
        self.assertEqual(res["card_files"], ["IC-705/FT8/CTY.BIN", "IC-705/X.TXT"])
        self.assertIn("mod_dat_sha256", json.loads((out / "verified.json").read_text(encoding="utf-8")))
        self.assertIn("IC-705/FT8/CTY.BIN", (out / "report.md").read_text(encoding="utf-8"))
        # a file of the build's own folder cannot be replaced: a failed check, nothing verified
        res = V.verify(out, b"", out / "e", {"IC-705/MODS/FT8.ICM": b"other"})
        self.assertFalse(res["passed"])
        self.assertFalse((out / "verified.json").exists())
        self.assertEqual(len(seen), 1)

    def test_verify_fault_leaves_no_old_verified_json(self):
        import json

        def boom(*a, **k):
            raise RuntimeError("boom")
        out, V = self._verify_with_fakes(boom)
        res = V.verify(out, b"", out / "e")
        self.assertFalse(res["passed"])
        self.assertFalse((out / "verified.json").exists())
        failed = [c for c in json.loads((out / "verify.json").read_text(encoding="utf-8"))["checks"] if not c["passed"]]
        self.assertEqual(len(failed), 1)
        self.assertIn("RuntimeError: boom", failed[0]["detail"])
        self.assertIn("RuntimeError: boom", (out / "report.md").read_text(encoding="utf-8"))

    def test_worker_thread_links_rtos_entry_points(self):
        res = H.build(PROGRAM.read_bytes(), [EXAMPLES / "worker"], None, Path(tempfile.mkdtemp()))
        self.assertIn("ic_thread_start", res.symbols)
        self.assertIn("ic_sleep_ms", res.symbols)

    def test_vfp_in_interrupt_hook_is_rejected(self):
        d = module_dir(BASE + '[hooks]\n"audio.rx" = "f"\n[permissions]\nlist = ["audio.read", "fpu"]\n',
                       "float g; void f(const int16_t *s) { g = g * 1.5f + s[0]; }\n")
        with self.assertRaisesRegex(H.HarnessError, "VFP"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_third_party_sources_must_be_under_third_party(self):
        d = module_dir(BASE + '[build]\nsources = ["tools/x.c"]\n')
        with self.assertRaisesRegex(H.HarnessError, "third_party"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_shared_sources_of_another_module(self):
        """[build] sources may name one file of another module's src/ (no glob): it is compiled
        as the module's own source (its settings header, -Wall -Werror); other places are refused."""
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "on_tick"\n[build]\nsources = ["mods/examples/tick-counter/src/counter.c"]\n')
        res = H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        self.assertIn("counter", res.symbols)
        for bad, msg in (("mods/examples/tick-counter/src/*.c", "third_party"),
                         ("mods/ft8/module.toml", "third_party"),
                         ("mods/examples/tick-counter/src/none.c", "matches nothing"),
                         ("mods/../tools/x.c", "third_party")):
            d = module_dir(BASE + f'[build]\nsources = ["{bad}"]\n')
            with self.assertRaisesRegex(H.HarnessError, msg, msg=bad):
                H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_ft8_module_builds(self):
        res = H.build(PROGRAM.read_bytes(), [ROOT / "mods" / "ft8"], None, Path(tempfile.mkdtemp()))
        self.assertLess(res.report["payload"]["bytes"], res.report["payload"]["limit"])

    def test_audio_tx_needs_tx_permission(self):
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        m = H.Module.load(module_dir(BASE + '[hooks]\n"audio.tx" = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "tx"):
            H.check_combination([m], prof)

    def test_ft8_with_tx_test_links_voice_tx(self):
        res = H.build(PROGRAM.read_bytes(), [ROOT / "mods" / "ft8"], {"org.ic705cleanroom.ft8": {"tx_test": True}},
                      Path(tempfile.mkdtemp()))
        self.assertIn("ic_tx_request", res.symbols)
        self.assertIn("ic__site_audio_tx", res.symbols)

    def test_cw_keyer_needs_tx_permission(self):
        """ic_cw_send / ic_cw_stop are refused (SDK 0.2: the SDK's alone, ic__cw_put / ic__cw_stop);
        the readings need only "radio.read"."""
        for call in ("ic_cw_send(\"TEST\")", "ic_cw_stop()"):
            d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["radio.read"]\n',
                           f"void f(void) {{ {call}; }}\n")
            with self.assertRaisesRegex(H.HarnessError, call.split("(")[0]):
                H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["radio.read"]\n',
                       "int x; void f(void) { x = ic_cw_busy() + (int)ic_cw_wpm() + ic_cw_breakin() + ic_tx_state(); }\n")
        res = H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        self.assertIn("ic_cw_wpm", res.symbols)
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', "int x; void f(void) { x = ic_cw_busy(); }\n")
        with self.assertRaisesRegex(H.HarnessError, "ic_cw_busy"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_cw_keyer_example_sends_only_when_asked(self):
        """mods/examples/cw-keyer: send is off by default, and then ic_tx_request is not linked."""
        res = H.build(PROGRAM.read_bytes(), [EXAMPLES / "cw-keyer"], None, Path(tempfile.mkdtemp()))
        self.assertNotIn("ic_tx_request", res.symbols)
        res = H.build(PROGRAM.read_bytes(), [EXAMPLES / "cw-keyer"], {"org.ic705cleanroom.cw-keyer": {"send": True}},
                      Path(tempfile.mkdtemp()))
        self.assertIn("ic_tx_request", res.symbols)            # SDK 0.2: the keyer through the request
        # nothing in it is for a test, and it changes no frequency (the transmit rules, R8)
        self.assertEqual([x for x in res.symbols if x.startswith("cwk_")], [])
        self.assertNotIn("ic_radio_tune", res.symbols)

    def test_sd_functions_need_sd_permission(self):
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', 'void f(void) { ic_file_close(1); }\n')
        with self.assertRaisesRegex(H.HarnessError, "ic_file_close"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_net_functions_need_net_permission(self):
        """ic_net_* / ic_tcp_* only with "net", built in and as an SD module."""
        from tools.ic705mod import split as S
        for call in ("ic_tcp_open(1, 2, 3)", "ic_tcp_recv(0, 0, 0)", "ic_net_resolve(\"a\", 0)", "ic_net_state()"):
            d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["thread"]\n',
                           f"int x; void f(void) {{ x = {call}; }}\n")
            with self.assertRaisesRegex(H.HarnessError, call.split("(")[0]):
                H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', "int x; void f(void) { x = ic_tcp_close(0); }\n")
        with self.assertRaisesRegex(H.HarnessError, "ic_tcp_close"):
            S.build_split(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()), sd=True)
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["net"]\n',
                       "int x; void f(void) { x = ic_net_state() + ic_tcp_close(0); }\n")
        res = H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        self.assertIn("ic_tcp_close", res.symbols)

    def test_tx_only_through_the_request(self):
        """SDK 0.2: the radio's voice TX start/stop and the keyer's send/stop
        are the SDK's alone; a "tx" module sends with ic_tx_request."""
        for call in ("ic_voice_tx_start(0)", "ic_voice_tx_stop()", "ic__cw_put(\"A\")", "ic__vtx_start(0)"):
            d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["tx"]\n',
                           f"void {call.split('(')[0]}(); void f(void) {{ {call}; }}\n")
            with self.assertRaisesRegex(H.HarnessError, call.split("(")[0]):
                H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', "int x; void f(void) { x = ic_tx_request(0); }\n")
        with self.assertRaisesRegex(H.HarnessError, "ic_tx_request"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[permissions]\nlist = ["tx"]\n',
                       "int x; void f(void) { struct ic_tx_req r = { IC_TX_CW, 0, 0, 1000, 0, \"E\" };"
                       " x = ic_tx_request(&r); ic_tx_end(x); x = ic_tx_state_of(x); ic_tx_channel_busy(1); }\n")
        res = H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))
        for sym in ("ic_tx_request", "ic__tx_tick", "ic__tx_on_air", "ic__tx_stop_radio"):
            self.assertIn(sym, res.symbols)

    def test_dispatch_refusals(self):
        """F1-F3: the generated dispatchers put another key back (key.filter),
        restore every preset byte but DATA (preset.record), call audio.tx only while the SDK's request
        is on the air, and list where ic_touch_inject may press."""
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        mods = [H.Module.load(module_dir(BASE + '[hooks]\n"key.filter" = "k"\n"preset.record" = "p"\n'
                                         '"audio.tx" = "a"\n[permissions]\nlist = ["ui.input", "radio.preset", "tx"]\n',
                                         "unsigned k(unsigned x) { return x; } void p(void *r) {} void a(void *s) {}\n"))]
        exports = {mods[0].id: {"key.filter": "m_k", "preset.record": "m_p", "audio.tx": "m_a"}}
        asm, c, sites = H._dispatch_source(prof, mods, exports)
        self.assertIn("n = ic__key_keep(n, m_k(n));", c)
        self.assertIn("uint8_t keep[41];", c)
        self.assertIn("!(i == 1 && (b[i] == 0 || b[i] == 1))", c)
        self.assertIn('ic_log_u32("sdk.preset.record_refused", bad)', c)
        self.assertIn("if (!ic__tx_audio_on()) return;", c)
        self.assertIn("const uint32_t ic__touch_targets[] = {392u, 215u, 470u, 255u, 0x203807eau, 0xfffeu};", c)
        self.assertNotIn("ic__bss_ready", asm)                  # built in: the variables stay in the image
        asm2, _, _ = H._dispatch_source(prof, mods, exports, far_bss=True)
        self.assertIn("bl ic__bss_zero", asm2)

    def test_variables_out_make_a_module_fit(self):
        """[resources] variables = "heap" (SD builds): a module whose zeroed variables would overflow
        the module area is built with them at the top of heap_a (the measuring link is not held to
        the area); without it the build stops."""
        from tools.ic705mod import split as S
        src = "volatile unsigned char big[60000]; int x; void f(void) { x = big[x & 1023]; }\n"
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', src)
        with self.assertRaisesRegex(H.HarnessError, "overflow|do not fit"):
            S.build_split(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()), sd=True)
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n[resources]\nvariables = "heap"\n', src)
        res = S.build_split(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()), sd=True)
        m = res.report["sd_modules"][0]["sizes"]
        self.assertEqual(m["heap_variables"], 60008)                # 60,000 and x, 8-aligned
        self.assertLess(m["area_bytes"], 2000)

    def test_frequency_needs_radio_read_permission(self):
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', 'unsigned x; void f(void) { x = ic_frequency_hz(); }\n')
        with self.assertRaisesRegex(H.HarnessError, "ic_frequency_hz"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_key_filter_site_wraps_scan_result(self):
        res = H.build(PROGRAM.read_bytes(), [EXAMPLES / "key-grab"], None, Path(tempfile.mkdtemp()))
        self.assertIn("ic__dispatch_key_filter", res.symbols)
        self.assertIn("ic__grab_guard", res.symbols)
        self.assertIn("ic__site_touch", res.symbols)
        self.assertIn("ic__touch_after", res.symbols)

    def test_audio_rx_needs_permission(self):
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        m = H.Module.load(module_dir(BASE + '[hooks]\n"audio.rx" = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "audio.read"):
            H.check_combination([m], prof)

    def test_dv_slowdata_needs_permission(self):
        """hook "dv.slowdata" only with "dv.read"; its site is the one call of
        0x20218E08 and takes the original call's r0, r1."""
        prof = with_marker(H.Profile.load(ROOT / "core" / "profiles" / "705-1.40-J.toml"))
        m = H.Module.load(module_dir(BASE + '[hooks]\n"dv.slowdata" = "f"\n'))
        with self.assertRaisesRegex(H.HarnessError, "dv.read"):
            H.check_combination([m], prof)
        self.assertEqual((prof.sites["dv_slowdata"]["at"], prof.sites["dv_slowdata"]["original"]),
                         (0x2020475C, 0x20218E08))
        self.assertEqual(prof.hooks["dv.slowdata"]["kind"], "before_r0_r1")

    def test_undeclared_sdk_call_is_rejected(self):
        d = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', 'void f(void) { ic_log("x"); }\n')
        with self.assertRaisesRegex(H.HarnessError, "ic_log"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))

    def test_same_function_names_in_two_modules(self):
        a = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', "int x; void f(void) { x++; }\n")
        b = module_dir(BASE.replace("org.test.m", "org.test.n") + '[hooks]\n"ui.tick" = "f"\n',
                       "int x; void f(void) { x += 2; }\n")
        res = H.build(PROGRAM.read_bytes(), [a, b], None, Path(tempfile.mkdtemp()))
        self.assertIn("m_org_test_m__f", res.symbols)
        self.assertIn("m_org_test_n__f", res.symbols)

    def test_a_modules_own_names_are_local_in_its_object(self):
        """Only the hook functions stay global; the names are given to objcopy as
        options (its reading of a CR LF name file failed now and then, silently)."""
        a = module_dir(BASE + '[hooks]\n"ui.tick" = "f"\n', "int x; int y = 3; void g(void) { y++; } void f(void) { x++; g(); }\n")
        out = Path(tempfile.mkdtemp())
        m = H.Module.load(a)
        obj, exports = H._module_object(m, {}, out)
        nm = H._run([B.NM, str(obj)]).split("\n")
        kinds = {line.split()[-1]: line.split()[-2] for line in nm if line.strip()}
        self.assertEqual(exports, {"ui.tick": "m_org_test_m__f"})
        self.assertEqual(kinds["m_org_test_m__f"], "T")
        self.assertEqual({k for k, v in kinds.items() if v.isupper() and v != "U"}, {"m_org_test_m__f"})
        self.assertEqual((kinds["x"], kinds["y"], kinds["g"]), ("b", "d", "t"))
        self.assertFalse((obj.parent / "keep.txt").exists())
        nohook = module_dir(BASE.replace("org.test.m", "org.test.q"), "int x; void f(void) { x++; }\n")
        obj, exports = H._module_object(H.Module.load(nohook), {}, out)       # nothing to keep: all local
        self.assertEqual(exports, {})
        self.assertEqual(H._run([B.NM, "--defined-only", "-g", str(obj)]).strip(), "")

    def test_two_modules_with_the_same_variable_after_tkinter(self):
        """The case that showed the fault: a process with tkinter imported (as every
        user of emu_unicorn.service and modtest has) and the emulator's environment."""
        import os
        import subprocess
        import sys
        code = ("import tkinter, tempfile\nfrom pathlib import Path\nimport tests.test_ic705mod as T\n"
                "from tools.ic705mod import harness as H\n"
                "mods = [T.module_dir(T.BASE.replace('org.test.m', i) + '[hooks]\\n\"ui.tick\" = \"f\"\\n',"
                " 'int x; void f(void) { x += 2; }\\n') for i in ('org.test.m', 'org.test.n')]\n"
                "for k in range(3):\n"
                "    res = H.build(T.PROGRAM.read_bytes(), mods, None, Path(tempfile.mkdtemp()))\n"
                "print('built', sorted(s for s in res.symbols if s.endswith('__f')))\n")
        env = {k: v for k, v in os.environ.items() if k != "PYTHONPATH"}
        env.update(LIBUNICORN_PATH=str(ROOT / "work" / "unicorn" / "patched"), IC705_EMU="1")
        r = subprocess.run([sys.executable, "-c", "import sys; sys.path.insert(0, '.')\n" + code], cwd=ROOT, env=env,
                           capture_output=True, text=True)
        if "No module named" in r.stderr and "tkinter" in r.stderr:
            self.skipTest("no tkinter in this Python")
        self.assertIn("built ['m_org_test_m__f', 'm_org_test_n__f']", r.stdout, r.stderr[-800:])

    def test_split_builds_check_the_declared_resources(self):
        """tools/ic705mod/split.py: a module over its declared [resources] is
        refused, like in the combined build (harness.build)."""
        from tools.ic705mod import split as S
        prog = PROGRAM.read_bytes()
        hook = '[hooks]\n"ui.tick" = "f"\n'
        src = "unsigned big[64]; void f(void) { big[big[0] & 63]++; }\n"
        small_code = module_dir(BASE + hook + "[resources]\ncode_bytes = 8\nram_bytes = 4096\n", src)
        small_ram = module_dir(BASE + hook + "[resources]\ncode_bytes = 4096\nram_bytes = 16\n", src)
        fits = module_dir(BASE + hook + "[resources]\ncode_bytes = 4096\nram_bytes = 4096\n", src)
        for sd in (False, True):
            with self.assertRaisesRegex(H.HarnessError, r"org\.test\.m: code_bytes \d+ exceeds the declared 8$"):
                S.build_split(prog, small_code, None, Path(tempfile.mkdtemp()), sd=sd)
            with self.assertRaisesRegex(H.HarnessError, r"org\.test\.m: ram_bytes \d+ exceeds the declared 16$"):
                S.build_split(prog, small_ram, None, Path(tempfile.mkdtemp()), sd=sd)
            sizes = S.build_split(prog, fits, None, Path(tempfile.mkdtemp()), sd=sd).report["modules"][0]["sizes"]
            self.assertGreater(sizes["code_bytes"], 8)
            self.assertGreaterEqual(sizes["ram_bytes"], 256)
        # an SD build checks every module, not only the first
        with self.assertRaisesRegex(H.HarnessError, r"org\.test\.m: code_bytes \d+ exceeds the declared 8$"):
            S.build_split(prog, [EXAMPLES / "tick-counter", small_code], None, Path(tempfile.mkdtemp()), sd=True)

    def test_combined_build_still_checks_the_declared_resources(self):
        hook = '[hooks]\n"ui.tick" = "f"\n'
        d = module_dir(BASE + hook + "[resources]\ncode_bytes = 8\nram_bytes = 4096\n",
                       "unsigned big[64]; void f(void) { big[big[0] & 63]++; }\n")
        with self.assertRaisesRegex(H.HarnessError, r"org\.test\.m: code_bytes \d+ exceeds the declared 8$"):
            H.build(PROGRAM.read_bytes(), [d], None, Path(tempfile.mkdtemp()))


class TestRunTests(unittest.TestCase):
    def test_map_symbols_per_module(self):
        from tools.ic705mod import testrun
        text = "\n".join([
            r" .bss.counter   0x2036a594        0x4 work\out\obj\m_org_a_b\module_final.o",
            " .bss.a_very_long_variable_name_here",
            "                0x2036a598        0x4 work/out/obj/m_org_c_d/module_final.o",
            r" .data.ic__log  0x20369d80      0x808 C:\Temp\cc1.o",
        ])
        f = Path(tempfile.mkdtemp()) / "mod.map"
        f.write_text(text, encoding="utf-8")
        syms = testrun.module_symbols(f)
        self.assertEqual(syms["m_org_a_b"], {"counter": 0x2036A594})
        self.assertEqual(syms["m_org_c_d"], {"a_very_long_variable_name_here": 0x2036A598})
        self.assertNotIn("ic__log", str(syms))

    def test_audio_and_wait_steps_send_commands(self):
        """The audio steps write the samples and send the emulator commands;
        wait_change runs until the variable changes (a fake emulator)."""
        from tools.ic705mod import testrun

        class FakeEmu:
            def __init__(self):
                self.cmds, self.value = [], 0

            def __call__(self, **a):
                self.cmds.append(a)
                if a["cmd"] == "read":
                    return {"hex": self.value.to_bytes(4, "little").hex()}
                if a["cmd"] == "run":
                    self.value += 1 if len(self.cmds) > 6 else 0
                return {}

        out = Path(tempfile.mkdtemp())
        (out / "tests").mkdir()
        emu, mod, r = FakeEmu(), {"id": "m", "tag": "m_x", "path": str(out)}, testrun.Result("m", "t", True)
        local = {"m_x": {"slot_seq": 0x1000}}
        testrun._step(emu, {"wait_change": "slot_seq", "timeout_ms": 1000}, mod, local, {}, out, r)
        self.assertGreater(sum(1 for c in emu.cmds if c["cmd"] == "run"), 1)
        emu.cmds.clear()
        testrun._step(emu, {"tx_capture": True}, mod, local, {}, out, r)
        self.assertEqual(emu.cmds, [{"cmd": "tx_capture"}])
        emu.value = 0
        with self.assertRaises(testrun.TestError):
            testrun._step(FakeEmu(), {"wait_change": "slot_seq", "timeout_ms": 100}, mod, local, {}, out, r)
        # the inputs the emulator service has besides keys and touch
        emu.cmds.clear()
        testrun._step(emu, {"dial": "MAIN", "steps": -3}, mod, local, {}, out, r)
        testrun._step(emu, {"gps": {"fix": False}}, mod, local, {}, out, r)
        self.assertEqual(emu.cmds, [{"cmd": "dial", "name": "MAIN", "steps": -3}, {"cmd": "gps", "fix": False}])

    def test_a_wrong_step_fails_the_test(self):
        """A step with a missing field, an unknown operator or a missing file is
        a failed test (TestError), not a crash of the whole run; a screen
        expectation that expects nothing does not pass."""
        from tools.ic705mod import testrun

        class FakeEmu:
            def __call__(self, **a):
                return {"hex": "00000000", "nonblack": 5}

        out = Path(tempfile.mkdtemp())
        mod, r = {"id": "m", "tag": "m_x", "path": str(out)}, testrun.Result("m", "t", True)
        local = {"m_x": {"v": 0x1000}}
        for step in ({"expect_ram": {"symbol": "v"}},                           # no value
                     {"expect_ram": {"symbol": "v", "op": "~", "value": 0}},    # unknown operator
                     {"touch": [1]}, {"audio_wav": "no/such.wav"}, {"dial": "MAIN"},
                     {"expect_screen": {"region": [0, 0, 480, 272]}},           # expects nothing
                     {"expect_ram": {"symbol": "v", "op": "==", "value": 1}},
                     {"no_such_step": 1}):
            with self.assertRaises(testrun.TestError, msg=str(step)):
                testrun._step(FakeEmu(), step, mod, local, {}, out, r)
        testrun._step(FakeEmu(), {"expect_screen": {"region": [0, 0, 480, 272], "not_blank": True}}, mod, local, {}, out, r)
        testrun._step(FakeEmu(), {"expect_ram": {"symbol": "v", "op": "==", "value": 0}}, mod, local, {}, out, r)

    def test_emulator_process_that_hangs_or_ends(self):
        """No answer in time: the process is stopped and the command fails; a
        process that ended fails every command; close() leaves none behind."""
        import sys
        from tools.ic705mod import testrun
        hang = testrun.Emulator([sys.executable, "-c", "import sys, time\nfor l in sys.stdin: time.sleep(600)"])
        hang.TIMEOUT_S = 1.0
        with self.assertRaisesRegex(testrun.TestError, "did not answer"):
            hang(cmd="run", ms=50)
        hang.close()
        self.assertIsNotNone(hang.p.poll())
        gone = testrun.Emulator([sys.executable, "-c", "pass"])
        gone.p.wait(timeout=30)
        for _ in range(2):
            with self.assertRaisesRegex(testrun.TestError, "ended"):
                gone(cmd="run", ms=50)
        gone.close()
        stuck = testrun.Emulator([sys.executable, "-c", "import time\ntime.sleep(600)"])   # never reads its input
        stuck.TIMEOUT_S = 1.0
        with self.assertRaises(testrun.TestError):
            stuck(cmd="status")
        stuck.close()
        self.assertIsNotNone(stuck.p.poll())
        ok = testrun.Emulator([sys.executable, "-c", "import sys\nprint('log line')\n"
                               "for l in sys.stdin:\n print('{\"ok\": true, \"n\": 1}', flush=True)\n"
                               " if 'quit' in l: break"])
        self.assertEqual(ok(cmd="status")["n"], 1)                  # stray lines of the service are skipped
        ok.close()
        self.assertIsNotNone(ok.p.poll())

    def test_boot_with_a_card_never_uses_a_snapshot(self):
        """A snapshot keeps the card it was made with: with a card image the
        build is booted from power-on every time."""
        from tools.ic705mod import testrun
        import hashlib

        class FakeEmu:
            def __init__(self):
                self.cmds = []

            def __call__(self, **a):
                self.cmds.append(a)
                return {"side": 0}

        out = Path(tempfile.mkdtemp())
        (out / "flash_b.bin").write_bytes(b"flash")
        for name in ("boot", "boot_sd"):                           # snapshots of earlier runs
            (out / f"{name}.snap").write_bytes(b"x")
            (out / f"{name}.snap.sha256").write_text(hashlib.sha256(b"flash").hexdigest())
        emu = FakeEmu()
        testrun.ensure_boot(emu, out, out / "e", out / "s", out / "card.img")
        self.assertEqual([c["cmd"] for c in emu.cmds], ["boot"])
        self.assertEqual(emu.cmds[0]["sd"], str((out / "card.img").resolve()))
        emu = FakeEmu()
        testrun.ensure_boot(emu, out, out / "e", out / "s")
        self.assertEqual([c["cmd"] for c in emu.cmds], ["load"])   # without a card: the snapshot, as before
        self.assertNotIn("sd", emu.cmds[0])

    def test_tests_of_an_sd_build_are_refused(self):
        """An SD build's program holds no module: its tests run in verify (with the card)."""
        import json
        from tools.ic705mod import testrun
        out = Path(tempfile.mkdtemp())
        (out / "report.json").write_text(json.dumps({"split": {"sd": True}, "modules": []}), encoding="utf-8")
        with self.assertRaisesRegex(testrun.TestError, "SD build"):
            testrun.run_tests(out, out / "e", out / "s", emu=object())


class WebUiTests(unittest.TestCase):
    def test_token_required_and_localhost_only(self):
        import json as _json
        import threading
        import urllib.error
        import urllib.request
        from http.server import ThreadingHTTPServer
        from tools.ic705mod import webui

        class Stub:
            def state(self):
                return {"ok": 1}

        srv = webui.make_server(Stub(), "tok", 0)             # the server as serve() makes it
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{srv.server_address[1]}"
        try:
            with self.assertRaises(urllib.error.HTTPError) as e:
                urllib.request.urlopen(base + "/api/state")
            self.assertEqual(e.exception.code, 403)
            for path in ("/api/state?t=wrong", "/api/state?t=", "/?t=tok2", "/api/modules", "/api/screen.png",
                         "/api/report.md"):
                with self.assertRaises(urllib.error.HTTPError) as e:
                    urllib.request.urlopen(base + path)
                self.assertEqual(e.exception.code, 403, path)
            with self.assertRaises(urllib.error.HTTPError) as e:  # a POST without the token
                urllib.request.urlopen(urllib.request.Request(base + "/api/build", data=b"{}"))
            self.assertEqual(e.exception.code, 403)
            req = urllib.request.Request(base + "/api/state", headers={"X-Token": "tok"})
            self.assertEqual(_json.loads(urllib.request.urlopen(req).read()), {"ok": 1})
            self.assertEqual(_json.loads(urllib.request.urlopen(base + "/api/state?t=tok").read()), {"ok": 1})
            self.assertEqual(srv.server_address[0], "127.0.0.1")
        finally:
            srv.shutdown()
            srv.server_close()

    def test_wrong_requests_are_answered_and_inputs_are_limited(self):
        """A body that is not an object, a wrong Content-Length, values of the
        wrong type: answered with 400 and a text (the connection was dropped
        without an answer before). A key held or a touch longer than
        MAX_HOLD_MS is refused: it would keep the emulator, and every request
        waiting for it, busy for that long. An error inside the app is a 500
        with its text. No path names a file: nothing outside the page is served."""
        import json as _json
        import threading
        import urllib.error
        import urllib.request
        from tools.ic705mod import webui

        class Stub:
            out = Path(tempfile.mkdtemp())

            def __init__(self):
                self.calls, self.selected, self.settings = [], [], {}

            def emu_cmd(self, **a):
                self.calls.append(a)
                return {}

            def emu_hold(self, down, up, ms):
                self.calls.append((down, up, ms))

            def verify(self):
                raise RuntimeError("boom")

            def trust(self, mid, version, src):
                self.calls.append("trust")

            def modules(self):
                raise OSError("disk")

            emu = object()                                    # "running", for emu_audio
            emu_audio = webui.App.emu_audio
            set_settings = webui.App.set_settings             # (its modules() fails: only the shape is checked here)

        app = Stub()
        srv = webui.make_server(app, "tok", 0)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{srv.server_address[1]}"

        def call(path, raw=None, headers=None):
            req = urllib.request.Request(base + path, data=raw, headers={"X-Token": "tok", **(headers or {})})
            try:
                with urllib.request.urlopen(req, timeout=20) as f:
                    return f.status, _json.loads(f.read() or b"{}")
            except urllib.error.HTTPError as e:
                return e.code, _json.loads(e.read() or b"{}")

        def post(path, body, headers=None):
            return call(path, _json.dumps(body).encode(), headers)

        scratch = Path(tempfile.mkdtemp(dir=ROOT / "tests"))       # WAV files inside an allowed directory
        self.addCleanup(shutil.rmtree, scratch, True)
        import wave
        with wave.open(str(scratch / "tone.wav"), "wb") as w:
            w.setnchannels(1), w.setsampwidth(2), w.setframerate(12000)
            w.writeframes(struct.pack("<1200h", *([1000, -1000] * 600)))
        (scratch / "bad.wav").write_bytes(b"not a wav")
        good_wav, bad_wav = (f"tests/{scratch.name}/{n}" for n in ("tone.wav", "bad.wav"))
        try:
            for path, body in (("/api/select", []), ("/api/select", {"ids": 5}), ("/api/select", {"ids": [1]}),
                               ("/api/settings", {"settings": {"a": 1}}), ("/api/settings", {"settings": [1]}),
                               ("/api/trust", {}), ("/api/emu/key", {}), ("/api/emu/key", {"name": "MENU", "ms": None}),
                               ("/api/emu/key", {"name": "MENU", "ms": 1e12}), ("/api/emu/key", {"name": "MENU", "ms": -1}),
                               ("/api/emu/key", {"name": "MENU", "ms": "150"}),
                               ("/api/emu/touch", {"x": 1}), ("/api/emu/touch", {"x": 480, "y": 0}),
                               ("/api/emu/touch", {"x": 0, "y": 272}), ("/api/emu/touch", {"x": 1, "y": 2, "ms": 1e9}),
                               ("/api/emu/dial", {"name": "MAIN"}), ("/api/emu/dial", {"name": "X", "steps": 1}),
                               ("/api/emu/dial", {"name": "MAIN", "steps": 100000}),
                               ("/api/emu/gps", {}), ("/api/emu/gps", {"lat": 91, "lon": 0}),
                               ("/api/emu/gps", {"lat": 35.0, "lon": 181}), ("/api/emu/gps", {"lat": "35", "lon": 138}),
                               ("/api/emu/gps", {"fix": "no"}), ("/api/emu/gps", {"fix": True, "lat": 35.0}),
                               # receive audio: only a .wav under work/, tests/ or mods/ of the repository
                               ("/api/emu/audio", {}), ("/api/emu/audio", {"path": "README.md"}),
                               ("/api/emu/audio", {"path": "work/../firmware/705J140.dat"}),
                               ("/api/emu/audio", {"path": "work/../../x.wav"}),
                               ("/api/emu/audio", {"path": "C:/Windows/Media/tada.wav"}),
                               ("/api/emu/audio", {"path": "/etc/x.wav"}), ("/api/emu/audio", {"path": "tools/x.wav"}),
                               ("/api/emu/audio", {"path": "tests/no_such_file.wav"}),
                               ("/api/emu/audio", {"path": bad_wav}), ("/api/emu/audio", {"path": 5}),
                               ("/api/emu/audio", {"path": good_wav, "lead_ms": -1})):
                code, r = post(path, body)
                self.assertEqual(code, 400, (path, body))
                self.assertTrue(r.get("error"), (path, body))
            self.assertEqual(app.calls, [])                       # none of them reached the emulator
            self.assertEqual(call("/api/select", b"{")[0], 400)
            self.assertEqual(call("/api/select", b"{}", {"Content-Length": "abc"})[0], 400)
            self.assertEqual(call("/api/select", b"{}", {"Content-Length": str(1 << 30)})[0], 400)
            self.assertEqual(post("/api/emu/key", {"name": "MENU", "ms": 1000}), (200, {"ok": True}))
            self.assertEqual(post("/api/emu/touch", {"x": 479, "y": 271}), (200, {"ok": True}))
            self.assertEqual(post("/api/emu/dial", {"name": "MULTI", "steps": -1}), (200, {"ok": True}))
            self.assertEqual(app.calls, [({"cmd": "key_down", "name": "MENU"}, {"cmd": "key_up"}, 1000),
                                         ({"cmd": "touch_down", "x": 479, "y": 271}, {"cmd": "touch_up"}, 100),
                                         {"cmd": "dial", "name": "MULTI", "steps": -1}])
            self.assertEqual(post("/api/select", {"ids": ["a.b", "a.b", "c.d"]})[0], 200)
            self.assertEqual(app.selected, ["a.b", "c.d"])
            code, r = post("/api/verify", {})
            self.assertEqual((code, r), (500, {"error": "RuntimeError: boom"}))
            code, r = call("/api/modules")
            self.assertEqual((code, r), (500, {"error": "OSError: disk"}))
            for path in ("/../webui.py", "/api/..%2f..%2fREADME.md", "/web/index.html", "/api/report.md/../../x",
                         "/tools/ic705mod/webui.py"):
                self.assertEqual(call(path)[0], 404, path)
            self.assertEqual(post("/api/nope", {})[0], 404)
            app.calls.clear()
            self.assertEqual(post("/api/emu/gps", {"lat": 35.9724, "lon": 138.3588})[0], 200)
            self.assertEqual(post("/api/emu/gps", {"fix": False})[0], 200)
            self.assertEqual(post("/api/emu/gps", {"lat": 1, "lon": 2, "pc_time": True})[0], 200)
            import datetime
            utc = app.calls.pop()["utc"]                              # this PC's clock, UTC
            self.assertLess(abs((datetime.datetime(*utc, tzinfo=datetime.timezone.utc)
                                 - datetime.datetime.now(datetime.timezone.utc)).total_seconds()), 5)
            code, r = post("/api/emu/audio", {"path": good_wav, "lead_ms": 500})
            self.assertEqual((code, r["seconds"]), (200, 0.1))       # 1200 samples at 12 kHz
            s32 = Stub.out / "tests" / "ui_rx.s32"
            self.assertEqual(app.calls, [{"cmd": "gps", "fix": True, "lat": 35.9724, "lon": 138.3588},
                                         {"cmd": "gps", "fix": False},
                                         {"cmd": "audio", "file": str(s32), "lead_ms": 500}])
            self.assertEqual(s32.stat().st_size, 4800 * 4)           # 48 kHz, int32
        finally:
            srv.shutdown()
            srv.server_close()

    def test_card_file_argument(self):
        from tools.ic705mod import webui
        f = Path(tempfile.mkdtemp()) / "CTY.BIN"
        f.write_bytes(b"x")
        self.assertEqual(webui.card_file_arg(f"IC-705\\FT8\\CTY.BIN={f}"), ("IC-705/FT8/CTY.BIN", f))
        for bad in (f"../x={f}", f"IC-705/../../x={f}", f"C:/x={f}", f"={f}", "IC-705/X.BIN", "IC-705/X.BIN=",
                    f"IC-705/X.BIN={f.parent / 'none'}", f"IC-705//X.BIN={f}"):
            with self.assertRaises(H.HarnessError, msg=bad):
                webui.card_file_arg(bad)


DAT = ROOT / "work" / "firmware" / "705J140.plain.dat"      # the plain DAT the user prepared (README)


@unittest.skipUnless(DAT.exists(), "needs work/firmware/705J140.plain.dat")
class WebAppTests(unittest.TestCase):
    """The web UI's jobs (webui.App) with a fake emulator process."""

    def setUp(self):
        from tools.ic705mod import testrun, webui
        self.webui, self.testrun = webui, testrun
        self.tmp = Path(tempfile.mkdtemp())
        self.saved = (webui.STATE_DIR, webui.ROOT, testrun.Emulator, webui.IDLE_PAUSE_S)
        webui.STATE_DIR = self.tmp / "state"                  # not the user's work/harness (trust.json)
        self.out = self.tmp / "out"
        self.app = webui.App(DAT, self.tmp / "eeprom.bin", self.out)

    def tearDown(self):
        self.app.stop_emulator()
        self.webui.STATE_DIR, self.webui.ROOT, self.testrun.Emulator, self.webui.IDLE_PAUSE_S = self.saved

    def wait_job(self):
        import time
        for _ in range(600):
            if not self.app.job["running"]:
                return
            time.sleep(0.05)
        self.fail("the job did not end")

    def fake_emulator(self, fail_on=None):
        """Replaces the emulator process: fails the command `fail_on`."""
        TestError, made = self.testrun.TestError, []

        class Fake:
            class p:
                killed = False

                @classmethod
                def kill(cls):
                    cls.killed = True

            def __init__(self):
                self.cmds, self.closed = [], False
                made.append(self)

            def __call__(self, **a):
                self.cmds.append(a["cmd"])
                if a["cmd"] == fail_on:
                    raise TestError(f"{fail_on} failed")
                if a["cmd"] == "screen":
                    Path(a["png"]).write_bytes(b"PNG")
                if a["cmd"] == "run":
                    self.ran.append(a["ms"])
                    __import__("time").sleep(0.005)
                if a["cmd"] == "key_down" and a["name"] == "NOSUCH":
                    raise TestError("unknown key")
                return {"side": 0}

            ran = []

            def close(self):
                self.closed = True
        self.testrun.Emulator = Fake
        return made

    def a_build(self):
        import json
        (self.out / "obj").mkdir(parents=True)
        (self.out / "flash_b.bin").write_bytes(b"flash")
        (self.out / "report.json").write_text(json.dumps({"modules": []}), encoding="utf-8")

    def test_a_build_asked_while_a_job_runs_changes_nothing(self):
        """It was refused ("busy") only after the build directory had been removed
        and the emulator stopped."""
        self.a_build()
        self.app.selected = ["org.ic705cleanroom.key-logger"]
        self.fake_emulator()
        self.app.emu = running = self.testrun.Emulator()                # a running emulator (the fake one)
        self.assertTrue(self.app.lock.acquire(blocking=False))          # as while a verify runs
        try:
            with self.assertRaisesRegex(H.HarnessError, "busy"):
                self.app.build()
            with self.assertRaisesRegex(H.HarnessError, "busy"):
                self.app.verify()
        finally:
            self.app.lock.release()
        self.assertTrue((self.out / "report.json").exists())
        self.assertTrue((self.out / "flash_b.bin").exists())
        self.assertIs(self.app.emu, running)
        self.assertFalse(running.closed)
        self.app.emu = None

    def test_a_directory_with_other_files_is_not_emptied(self):
        self.out.mkdir()
        (self.out / "notes.txt").write_text("mine")
        self.app.selected = ["org.ic705cleanroom.key-logger"]
        with self.assertRaisesRegex(H.HarnessError, "other files"):
            self.app.build()
        self.assertEqual((self.out / "notes.txt").read_text(), "mine")

    def test_settings_are_checked_when_they_are_set(self):
        """Not at the build: a wrong value (an empty number box sent null) is
        refused at once and the settings in use stay."""
        mid = "org.ic705cleanroom.key-logger"
        self.app.set_settings({mid: {"max_lines": 8, "with_time": False}})
        for bad in ({mid: {"max_lines": None}}, {mid: {"max_lines": 101}}, {mid: {"max_lines": "8"}},
                    {mid: {"max_lines": True}}, {mid: {"with_time": 1}}, {mid: {"no_such": 1}},
                    {"org.none.x": {"a": 1}}, {mid: 5}, [1]):
            with self.assertRaises(H.HarnessError, msg=str(bad)):
                self.app.set_settings(bad)
        self.assertEqual(self.app.settings, {mid: {"max_lines": 8, "with_time": False}})

    def test_verify_and_emulator_need_a_build(self):
        with self.assertRaisesRegex(H.HarnessError, "build first"):
            self.app.verify()
        with self.assertRaisesRegex(H.HarnessError, "build first"):
            self.app.start_emulator()
        self.assertFalse(self.app.job["running"])

    def test_one_unreadable_module_does_not_hide_the_others(self):
        root = self.tmp / "root"
        good = module_dir(BASE)
        (root / "mods" / "bad").mkdir(parents=True)
        (root / "mods" / "bad" / "module.toml").write_text("[module\nid = ", encoding="utf-8")
        shutil.copytree(good, root / "mods" / "good")
        self.webui.ROOT = root
        mods = self.app.modules()
        self.assertEqual(len(mods), 2)
        self.assertIn("bad manifest", [m for m in mods if "error" in m][0]["error"])
        self.assertEqual([m["id"] for m in mods if "id" in m], ["org.test.m"])
        self.assertFalse([m for m in mods if "id" in m][0]["trusted"])   # not one of the project's examples

    def test_a_start_that_fails_leaves_no_emulator_process(self):
        self.a_build()
        made = self.fake_emulator(fail_on="load")
        (self.out / "boot.snap").write_bytes(b"s")
        import hashlib
        (self.out / "boot.snap.sha256").write_text(hashlib.sha256(b"flash").hexdigest())
        self.app.start_emulator()
        self.wait_job()
        self.assertEqual(self.app.job["ok"], False)
        self.assertIn("load failed", "\n".join(self.app.job["log"]))
        self.assertTrue(made[0].closed)
        self.assertIsNone(self.app.emu)
        self.assertFalse(self.app.state()["emulator"])

    def test_an_emulator_that_stops_is_not_shown_as_running(self):
        import time
        self.a_build()
        made = self.fake_emulator(fail_on="run")
        self.app.start_emulator()
        self.wait_job()
        self.assertEqual(self.app.job["ok"], True)
        for _ in range(200):
            if self.app.emu is None:
                break
            time.sleep(0.05)
        self.assertFalse(self.app.state()["emulator"])
        self.assertTrue(made[0].closed)
        self.assertIn("emulator stopped: run failed", "\n".join(self.app.job["log"]))
        with self.assertRaisesRegex(H.HarnessError, "not running"):
            self.app.emu_cmd(cmd="key", name="MENU", ms=150)

    def test_running_emulator_serves_whole_frames_and_waits_when_no_page_asks(self):
        import time
        self.a_build()
        made = self.fake_emulator()
        self.app.start_emulator()
        self.wait_job()
        for _ in range(200):
            if self.app.screen:
                break
            time.sleep(0.05)
        self.assertEqual(self.app.screen_bytes(), b"PNG")
        self.assertTrue(self.app.state()["emulator"])
        self.webui.IDLE_PAUSE_S = 0.3                         # the page is closed: nothing asks any more
        time.sleep(1.0)
        n = len(made[0].cmds)
        time.sleep(0.6)
        self.assertEqual(len(made[0].cmds), n)                # the emulator is not run
        self.app.state()                                      # a page asks again
        time.sleep(0.5)
        self.assertGreater(len(made[0].cmds), n)
        self.app.stop_emulator()
        self.assertTrue(made[0].closed)
        self.assertFalse(self.app.state()["emulator"])

    def running(self):
        self.a_build()
        made = self.fake_emulator()
        made_cls = self.testrun.Emulator
        made_cls.ran = []
        self.app.start_emulator()
        self.wait_job()
        self.assertTrue(self.app.state()["emulator"])
        return made

    def test_a_held_key_is_down_while_the_screen_goes_on(self):
        """The hold is: down, the loop's slices with a screen each, up after the
        emulated time; never one long command that stops the picture."""
        fake = self.running()[0]
        frames = self.app.frames
        self.app.emu_hold({"cmd": "key_down", "name": "QUICK"}, {"cmd": "key_up"}, 420)
        cmds = fake.cmds
        d, u = cmds.index("key_down"), cmds.index("key_up")
        between = cmds[d + 1:u]
        self.assertEqual(between.count("run"), 9)                 # 8 x 50 ms and 20 ms
        self.assertGreaterEqual(between.count("screen"), 8)       # a frame after every slice
        self.assertGreaterEqual(self.app.frames - frames, 8)
        self.assertNotIn("key", cmds)                             # not the service's whole-hold command
        self.assertIsNone(self.app.hold)
        self.assertLessEqual(max(fake.ran), 50)
        with self.assertRaisesRegex(H.HarnessError, "unknown key"):
            self.app.emu_hold({"cmd": "key_down", "name": "NOSUCH"}, {"cmd": "key_up"}, 100)
        self.assertIsNone(self.app.hold)                          # nothing is held after a refused press

    def test_a_second_press_or_a_stop_lets_a_held_key_go(self):
        import threading
        import time
        fake = self.running()[0]
        first = threading.Thread(target=self.app.emu_hold,
                                 args=({"cmd": "key_down", "name": "MENU"}, {"cmd": "key_up"}, 10000))
        first.start()
        for _ in range(200):
            if self.app.hold:
                break
            time.sleep(0.01)
        self.app.emu_hold({"cmd": "touch_down", "x": 1, "y": 2}, {"cmd": "touch_up"}, 100)
        first.join(timeout=10)
        self.assertFalse(first.is_alive())                        # the first request ended with its key up
        marks = [c for c in fake.cmds if c in ("key_down", "key_up", "touch_down", "touch_up")]
        self.assertEqual(marks, ["key_down", "key_up", "touch_down", "touch_up"])
        held = threading.Thread(target=self.app.emu_hold,
                                args=({"cmd": "key_down", "name": "EXIT"}, {"cmd": "key_up"}, 10000))
        held.start()
        for _ in range(200):
            if self.app.hold:
                break
            time.sleep(0.01)
        self.app.stop_emulator()
        held.join(timeout=10)
        self.assertFalse(held.is_alive())
        self.assertIsNone(self.app.hold)
        self.assertEqual([c for c in fake.cmds if c in ("key_down", "key_up")][-2:], ["key_down", "key_up"])
        self.assertTrue(fake.closed)
        with self.assertRaisesRegex(H.HarnessError, "not running"):
            self.app.emu_hold({"cmd": "key_down", "name": "MENU"}, {"cmd": "key_up"}, 100)

    def test_sd_build_gets_a_card_with_its_module_files_and_the_given_files(self):
        import json
        from tools.ic705mod import verify as V
        self.a_build()
        (self.out / "report.json").write_text(json.dumps({"modules": [], "split": {"sd": True}}), encoding="utf-8")
        (self.out / "MODS").mkdir()
        (self.out / "MODS" / "FT8.ICM").write_bytes(b"icm")
        (self.out / "MODS" / "LIST.TXT").write_bytes(b"FT8.ICM\r\n")
        cty = self.tmp / "CTY.BIN"
        cty.write_bytes(b"cty")
        self.app.card_files = {"IC-705/FT8/CTY.BIN": cty}
        made, cards = self.fake_emulator(), []
        real = V._make_card
        V._make_card = lambda path, files: cards.append((path, files)) or path
        try:
            self.app.start_emulator()
            self.wait_job()
        finally:
            V._make_card = real
        self.assertEqual(self.app.job["ok"], True, self.app.job["log"])
        self.assertEqual(cards, [(self.out / "cards" / "ui.img", {
            "IC-705/MODS/FT8.ICM": b"icm", "IC-705/MODS/LIST.TXT": b"FT8.ICM\r\n", "IC-705/FT8/CTY.BIN": b"cty"})])
        self.assertEqual(made[0].cmds[0], "boot")             # with a card: from power-on, no snapshot
        with self.assertRaisesRegex(H.HarnessError, "--sd"):  # a given image is used as it is
            self.webui.App(DAT, self.tmp / "e", self.out, self.tmp / "card.img", {"IC-705/X": cty})


if __name__ == "__main__":
    unittest.main()


SYNTH_PROGRAM = bytes((i * 7 + (i >> 9)) & 0xFF for i in range(0x3000)) + b"repeat " * 300
SYNTH_PART_A = b"part a " * 500
SYNTH_PART_B = b"part b " * 400


def synthetic_plain_dat() -> bytes:
    """A small plain DAT of the IC-705's layout, made up here (no firmware): main with the program
    at 0x10000, part_a and part_b LZSS, the lengths in the header."""
    import struct
    from tools import emulator
    from tools.ic705plain import format as P
    lz = emulator.lzss()
    a, b = lz.encode(SYNTH_PART_A), lz.encode(SYNTH_PART_B)
    main = bytearray(b"\xff" * (P.MAIN_FLASH_SPLIT + 0x1000))
    main[:P.PROGRAM_OFFSET] = bytes(range(256)) * (P.PROGRAM_OFFSET // 256)
    main = P.program_insert(bytes(main), SYNTH_PROGRAM)
    h = bytearray(P.HEADER_SIZE)
    for off, v in ((P.OFF_MAIN_LEN, len(main)), (P.OFF_MAIN_HIGH_DEST, 0xC00000), (P.OFF_MAIN_HIGH_LEN, 0x1000),
                   (0x54, len(a)), (0x58, len(SYNTH_PART_A)), (0x5C, len(b)), (0x60, len(SYNTH_PART_B))):
        struct.pack_into("<I", h, off, v)
    d = P.Dat(bytes(h), main, b"", bytes(16), a, b, b"\x12\x34")
    return P.serialize(d)


class PlainDatTests(unittest.TestCase):
    """tools/ic705plain: the container of the plain DAT each user prepares (no obfuscation here)."""

    def test_check_flash_and_finish(self):
        from tools.ic705plain import format as P
        dat = synthetic_plain_dat()
        self.assertEqual(P.check_plain(dat), [])
        d = P.parse(dat)
        self.assertEqual(P.program_extract(d.main), SYNTH_PROGRAM)
        self.assertEqual(P.part_image(d, "part_a"), SYNTH_PART_A)
        img = P.main_flash_image(d)
        self.assertEqual(len(img), P.FLASH_SIZE)
        self.assertEqual(img[:P.MAIN_FLASH_SPLIT], d.main[:P.MAIN_FLASH_SPLIT])
        self.assertEqual(img[0xC00000:0xC01000], d.main[P.MAIN_FLASH_SPLIT:])
        # a region not in the clear is found
        bad = bytearray(dat)
        bad[P.HEADER_SIZE + P.PROGRAM_OFFSET:P.HEADER_SIZE + P.PROGRAM_OFFSET + 8] = b"\x5a" * 8
        self.assertTrue(P.check_plain(bytes(bad)))
        # finish writes the MD5 fields over the regions as they are; nothing else changes
        turned = bytearray(dat)
        for k in range(P.HEADER_SIZE, P.HEADER_SIZE + len(d.main)):
            turned[k] ^= 0x5A                                # any change stands in for the user's own step
        done = P.finish(bytes(turned))
        self.assertEqual(P.check_stored(done), [])
        self.assertEqual(len(done), len(dat))
        self.assertTrue(P.check_stored(bytes(turned)))       # the MD5s were stale before

    def test_cli_check_plain_and_finish(self):
        import subprocess
        import sys
        import tempfile
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / "x.plain.dat"
            f.write_bytes(synthetic_plain_dat())
            run = lambda *a: subprocess.run([sys.executable, "-m", "tools.ic705mod", *a], cwd=ROOT,
                                            capture_output=True, text=True, encoding="utf-8")
            r = run("check-plain", str(f))                       # it decompresses, but it is no firmware this project knows
            self.assertEqual(r.returncode, 1)
            self.assertIn("no program this project knows", r.stdout)
            self.assertNotIn("reads as a plain DAT", r.stdout)
            r = run("finish", str(f), str(Path(td) / "y.dat"))   # still in the clear: refused
            self.assertEqual(r.returncode, 1)
            self.assertIn("still in the clear", r.stderr)

    def test_cli_check_plain_knows_the_program(self):
        """The program of a profile: it reads as a plain DAT. One byte of it different: main is named, whatever else is right."""
        import contextlib
        import hashlib
        import io
        import tempfile
        from types import SimpleNamespace
        from unittest import mock
        from tools.ic705mod import __main__ as M
        from tools.ic705plain import format as P
        dat = synthetic_plain_dat()
        known = SimpleNamespace(data={"firmware": {"name": "made up", "program_sha256": hashlib.sha256(SYNTH_PROGRAM).hexdigest()}})
        other = P.parse(dat)
        other.main = P.program_insert(other.main, bytes([SYNTH_PROGRAM[0] ^ 1]) + SYNTH_PROGRAM[1:])
        with tempfile.TemporaryDirectory() as td, mock.patch.object(M.H, "all_profiles", lambda: [known]):
            for buf, code, said in ((dat, 0, "main: the program is made up"), (P.serialize(other), 1, "no program this project knows")):
                f, out = Path(td) / "x.plain.dat", io.StringIO()
                f.write_bytes(buf)
                with contextlib.redirect_stdout(out):
                    self.assertEqual(M.main(["check-plain", str(f)]), code)
                self.assertIn(said, out.getvalue())
                self.assertEqual("reads as a plain DAT" in out.getvalue(), code == 0)


class StockCacheTests(unittest.TestCase):
    """tools/ic705mod/stock.py: the user's plain DAT, unpacked once and kept by its SHA-256."""

    def test_cache_gives_the_same_bytes_and_repairs_itself(self):
        import tempfile
        from tools.ic705plain import format as P
        from tools.ic705mod.stock import Stock
        dat = synthetic_plain_dat()
        with tempfile.TemporaryDirectory() as td:
            s = Stock(dat, Path(td))
            self.assertEqual(s.program, SYNTH_PROGRAM)
            self.assertEqual(s.part("part_a"), SYNTH_PART_A)
            self.assertEqual(s.main_plain, P.parse(dat).main)
            d = Path(td) / s.sha256
            self.assertTrue((d / "program.bin").exists())
            (d / "program.bin").write_bytes(b"broken")            # a damaged file is made again
            self.assertEqual(Stock(dat, Path(td)).program, SYNTH_PROGRAM)
            self.assertEqual((d / "program.bin").read_bytes(), SYNTH_PROGRAM)
        self.assertEqual(Stock(dat, None).program, SYNTH_PROGRAM)   # no cache at all


class StampTests(unittest.TestCase):
    """build.dat_with_mod: a new number at the end of the program region at every
    build, so the factory updater always switches to the side it writes."""

    def test_two_builds_differ_only_in_the_stamp(self):
        from tools.ic705plain import format as F
        dat = synthetic_plain_dat()
        prog = SYNTH_PROGRAM + b"\x00" * 64
        s1, s2 = B.new_stamp(), B.new_stamp()
        self.assertNotEqual(s1, s2)
        self.assertEqual(len(s1), 16)
        self.assertTrue(s1.startswith(B.STAMP_TAG))
        m1 = F.parse(B.dat_with_mod(dat, prog, stamp=s1)).main
        m2 = F.parse(B.dat_with_mod(dat, prog, stamp=s2)).main
        plain = F.parse(B.dat_with_mod(dat, prog)).main
        self.assertEqual(m1[B.STAMP_AT:F.PROGRAM_LIMIT], s1)
        self.assertEqual(plain[B.STAMP_AT:F.PROGRAM_LIMIT], b"\xff" * 16)
        self.assertEqual(m1[:B.STAMP_AT], m2[:B.STAMP_AT])
        self.assertEqual(m1[F.PROGRAM_LIMIT:], m2[F.PROGRAM_LIMIT:])
        self.assertEqual(F.program_extract(m1), prog)                  # the program reads as before
        self.assertEqual(F.check_plain(B.dat_with_mod(dat, prog, stamp=s1)), [])
        with self.assertRaises(B.ModError):
            B.dat_with_mod(dat, prog, stamp=b"short")


class CliTests(unittest.TestCase):
    """python -m tools.ic705mod build: faults in the arguments are reported
    before the DAT is read (no firmware and no compiler needed here)."""

    KEYLOG = "org.ic705cleanroom.key-logger"

    def run_build(self, *args):
        from tools.ic705mod.__main__ import main
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            rc = main(["build", "--dat", "no-such-file.dat", "--mod", str(EXAMPLES / "key-logger"), *args])
        return rc, err.getvalue()

    def test_set_for_a_module_not_in_the_build(self):
        rc, err = self.run_build("--set", "org.nosuch.mod.max_lines=8")
        self.assertEqual(rc, 1)
        self.assertIn("org.nosuch.mod", err)
        self.assertIn(self.KEYLOG, err)             # says which modules the build has
        self.assertNotIn("no-such-file.dat", err)   # found before the DAT is read

    def test_set_value_that_is_not_toml(self):
        for bad in ("abc", "", "1 2"):
            rc, err = self.run_build("--set", f"{self.KEYLOG}.max_lines={bad}")
            self.assertEqual(rc, 1, bad)
            self.assertIn("--set", err, bad)
            self.assertIn("max_lines", err, bad)
            self.assertNotIn("no-such-file.dat", err, bad)

    def test_sd_without_split(self):
        rc, err = self.run_build("--sd")
        self.assertEqual(rc, 1)
        self.assertIn("--split", err)
        self.assertNotIn("no-such-file.dat", err)

    def test_good_arguments_reach_the_dat(self):
        """Nothing wrong with the arguments: the next fault is the missing DAT,
        reported as one line and not as a traceback."""
        for args in (("--set", f"{self.KEYLOG}.max_lines=8"), ("--set", f"{self.KEYLOG}.with_time=false"),
                     ("--split", "--sd"), ()):
            rc, err = self.run_build(*args)
            self.assertEqual(rc, 1, args)
            self.assertIn("no-such-file.dat", err, args)
            self.assertTrue(err.startswith("error: "), err)
            self.assertEqual(err.count("\n"), 1, err)
