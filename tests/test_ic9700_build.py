"""The IC-9700 build (core/profiles/9700-1.50.toml): what goes into the DAT. DatTests needs the user's own
plain DAT (README) and the Arm toolchain; skipped without."""
import contextlib
import copy
import io
import shutil
import struct
import tempfile
import unittest
from pathlib import Path

from tools.ic705mod import build as B
from tools.ic705mod import harness as H

ROOT = Path(__file__).resolve().parents[1]
DAT = ROOT / "work" / "firmware" / "9700J150.plain.dat"      # the plain DAT the user prepared (README)


class ProfileTests(unittest.TestCase):
    def test_transmitting_by_the_rules(self):
        """The radio's own voice memories and keyer, its own judgement, and the states the SDK refuses; the build
        stops without any one of them. No name in the profile is of the bands, the levels or the audio's source."""
        p = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        # D-STAR slow data: the two settings the radio's own functions 0x20210664 and 0x20210690 read (they had been
        # taken for one another); received bytes asked of the radio's own judgement
        self.assertEqual((p.data["dv"]["auto"], p.data["dv"]["fast"], p.data["dv"]["mode_dv"]), (0x204816E5, 0x204816EE, 8))
        self.assertEqual(p.data["hooks"]["dv.slowdata"]["judge_r2"], 0x20210ABC)
        q = copy.deepcopy(p.data)
        q["hooks"]["audio.tx"]["judge_r2"] = 0x20210ABC
        with self.assertRaisesRegex(H.HarnessError, "judge_r2"):
            H.check_profile(q, "x")
        self.assertEqual(p.data["radio"]["tx_check"], 0x20025CD8)
        self.assertEqual({t["name"] for t in p.data["tx_refuse"]}, {"dd", "satellite", "dualwatch", "sub"})
        ic9700 = H.get_model("ic9700")
        H.check_required(ic9700, p)
        for name in ("dd", "satellite", "dualwatch", "sub"):
            q = copy.deepcopy(p)
            q.data["tx_refuse"] = [t for t in q.data["tx_refuse"] if t["name"] != name]
            with self.assertRaisesRegex(H.HarnessError, f"tx_refuse.{name}"):
                H.check_required(ic9700, q)
        self.assertEqual(p.data["voice_tx"]["wav_rate"], 16000)
        self.assertEqual(p.data["hooks"]["audio.tx"]["half_rate"], 2 * H.AUDIO_TX_BLOCK)
        self.assertIn("-DIC_AUDIO_TX_HALF=1", H.core_defines(p))
        for change in ({"half_rate": 6}, {"half_rate": 12, "pick": {"step": 2, "count": 6}}, {"half_rate": 12, "kind": "after"}):
            q = copy.deepcopy(p.data)
            q["hooks"]["audio.tx"].update(change)
            with self.assertRaisesRegex(H.HarnessError, "half_rate is for"):
                H.check_profile(q, "x")
        def addresses(v):
            return [x for w in (v.values() if isinstance(v, dict) else v) for x in addresses(w)] if isinstance(v, (dict, list)) else [v]
        self.assertFalse({0x2047156C, 0x204107CC, 0x204107C0, 0x204811EF, 0x2047F1FF} & {x for x in addresses(p.data) if type(x) is int})
        self.assertEqual([t["name"] for t in p.data["touch_targets"]], ["mode_list_return"])
        self.assertEqual(H.target(p)[0].id, "ic9700")

    def test_wired_lan(self):
        """[net] kind = "lan": its own items, checked as strictly as the WLAN's, and only for a radio with one."""
        load = lambda name: copy.deepcopy(H.Profile.load(H.PROFILES / name))
        p = load("9700-1.50.toml")
        H.check_profile(p.data, "x")
        d = H.core_defines(p)
        self.assertIn("-DIC_NET_LAN=1", d)
        self.assertIn("-DIC_NET_REFUSE_OWN=1", d)
        ic705 = load("705-1.40-J.toml")
        ic705.program = b"M" * 0x110000       # made up: its side marker is copied from the user's program
        self.assertNotIn("-DIC_NET_LAN=1", H.core_defines(ic705))
        for change, says in ((lambda n: n.pop("last_error"), "last_error"), (lambda n: n.update(kind="wired"), "kind must be"),
                             (lambda n: n.update(setsockopt=1), "setsockopt")):
            q = load("9700-1.50.toml")
            change(q.data["net"])
            with self.assertRaisesRegex(H.HarnessError, says):
                H.check_profile(q.data, "x")
        q = load("9700-1.50.toml")
        q.data["net"]["refuse_own"] = False                  # the owner's answer 13A
        with self.assertRaisesRegex(H.HarnessError, "net.refuse_own"):
            H.check_required(H.get_model("ic9700"), q)
        q = load("9700-1.50.toml")
        q.data["net"] = load("705-1.40-J.toml").data["net"]  # the WLAN's items for a radio with a wired LAN
        with self.assertRaisesRegex(H.HarnessError, "is for the wlan"):
            H.core_defines(q)

    def test_verify_is_the_ic705s(self):
        """The checks of `verify` are written for the IC-705: another radio's file is refused before anything is read."""
        from unittest import mock
        from tools.ic705mod import __main__ as M, stock
        for radio in ("ic9700", "ic7300"):
            err = io.StringIO()
            with mock.patch.object(stock, "dat_model", lambda _, r=radio: H.get_model(r)), contextlib.redirect_stderr(err):
                rc = M.main(["verify", "--out", "no-such-folder", "--dat", __file__])
            self.assertNotEqual(rc, 0)
            self.assertIn("verify checks the IC-705's builds only", err.getvalue())

    def test_modes_translated(self):
        p = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        self.assertEqual({k: v for k, v in p.data["mode_map"].items()}, {"8": H.MODE_BITS["DV"], "9": H.MODE_BITS["DD"]})
        self.assertIn("-DIC_RADIO_MODE_MAP={8u,9u},{9u,10u}", H.core_defines(p))


@unittest.skipUnless(DAT.exists() and shutil.which(B.GCC), "needs work/firmware/9700J150.plain.dat and arm-none-eabi-gcc")
class DatTests(unittest.TestCase):
    def test_build(self):
        from tools.ic705mod import split as S
        from tools.ic705mod.stock import dat_model, program_of
        from tools.ic705plain import ic9700 as F9
        dat = DAT.read_bytes()
        self.assertEqual(dat_model(dat).id, "ic9700")
        program = program_of(dat)
        src = Path(tempfile.mkdtemp()) / "tick"
        shutil.copytree(ROOT / "mods" / "examples" / "tick-counter", src)
        t = (src / "module.toml").read_text(encoding="utf-8")
        t = "".join(x for x in t.splitlines(True) if not x.startswith("models"))
        (src / "module.toml").write_text(t.replace("[module]\n", '[module]\nmodels = ["ic9700"]\n', 1), encoding="utf-8")
        out = Path(tempfile.mkdtemp())
        res = S.build_split(program, [src], {}, out, sd=True)
        rep = H.write_outputs(res, dat, out)
        old, new = F9.parse(dat), F9.parse((out / "mod.plain.dat").read_bytes())
        for f in ("header", "gap", "part", "tail"):
            self.assertEqual(getattr(old, f), getattr(new, f), f)
        p0, p1 = F9.program_extract(old.main), F9.program_extract(new.main)
        self.assertEqual(F9.other_blocks(old.main), F9.other_blocks(new.main))                                          # the pictures behind the program
        self.assertEqual((p0, p1), (program, res.program))
        changed = {0x20005000 + i for i in range(0, len(p0), 4) if p0[i:i + 4] != p1[i:i + 4]}
        prof = H.Profile.load(H.PROFILES / "9700-1.50.toml")
        self.assertEqual(len(rep["version_display"]), 4)
        self.assertEqual(changed, {int(a, 16) for a in [*rep["sites"].values(), *rep["version_display"]]}
                         | {prof.sites["early"]["at"]})


if __name__ == "__main__":
    unittest.main()
