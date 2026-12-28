# SPDX-License-Identifier: GPL-2.0-only
"""--fw-update's settings (tools/ic705mod/harness.py fw_update): a missing one stops the build (no emulator, no firmware)."""
import unittest

from tools.ic705mod import harness as H


def profile(name):
    return H.Profile.load(H.ROOT / "core" / "profiles" / f"{name}.toml")


class FwUpdateBuild(unittest.TestCase):
    def setUp(self):
        old = dict(H._CFW)
        self.addCleanup(lambda: (H._CFW.clear(), H._CFW.update(old)))
        H.set_fw_update(True)

    def test_needs_the_side_switch(self):
        """the IC-7300 and the IC-9700: not without --loader-setup; the IC-705 has none"""
        for name in ("7300-1.43", "9700-1.50"):
            with self.subTest(name):
                p = profile(name)
                H._CFW["loader_setup"] = None
                with self.assertRaisesRegex(H.HarnessError, "--loader-setup"):
                    H.fw_update(p)
                H._CFW["loader_setup"] = {"model": "x"}
                self.assertTrue(H.fw_update(p))

    def test_read_back_from_the_card(self):
        """from_card goes with in_module_area and --loader-setup: the IC-9700 alone has it"""
        H._CFW["loader_setup"] = {"model": "x"}
        self.assertTrue(H.fw_update(profile("9700-1.50"))["from_card"])
        self.assertNotIn("from_card", H.fw_update(profile("7300-1.43")))
        for key in ("from_card", "in_module_area"):
            with self.subTest(key):
                p = profile("9700-1.50")
                p.data["fw_update"] = {k: v for k, v in p.data["fw_update"].items() if k != key}
                with self.assertRaisesRegex(H.HarnessError, "from_card"):
                    H.fw_update(p)
        H._CFW["loader_setup"] = None
        self.assertNotIn("from_card", H.fw_update(profile("705-1.40-J")))

    def test_one_last_version(self):
        """the newest version that takes a mod is the loader's (sideloader.py TAKES_A_MOD)"""
        H._CFW["loader_setup"] = {"model": "x"}
        for name in ("7300-1.43", "9700-1.50"):
            for wrong in (None, 160):
                with self.subTest(name, wrong=wrong):
                    p = profile(name)
                    p.data["dat_update"] = {k: v for k, v in p.data["dat_update"].items() if k != "last_open"}
                    if wrong:
                        p.data["dat_update"]["last_open"] = wrong
                    with self.assertRaisesRegex(H.HarnessError, "last_open"):
                        H.fw_update(p)


if __name__ == "__main__":
    unittest.main()
