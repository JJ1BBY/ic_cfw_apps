# SPDX-License-Identifier: GPL-2.0-only
"""core/src/fw_text.h: the texts of the firmware updater's screens (no emulator, no firmware needed)."""
import re
import unittest
from pathlib import Path

SRC = Path(__file__).resolve().parents[1] / "core" / "src"
# the kanji these texts use; all are in the IC-7300's font (237 kanji, looked up in the emulator 2026-12-27). A new one
# must be looked up there first: a string with a character the font lacks is not drawn at all.
KANJI = set("選択書換他機種用日本形式異常中待内容込使面消去残後自動再起秒間続電源切送信入直文字読実行失敗設定能分責任取同意保存")
# in the lines the IC-7300 has not (IC_FU_FEW_KANJI: it has the same in kana); the other two radios' fonts have them
NOT_7300 = set("押離")
OTHER = set("（）：、。ー")


class FwText(unittest.TestCase):
    def setUp(self):
        s = (SRC / "fw_text.h").read_text(encoding="utf-8")
        self.texts = re.findall(r'^#define T_(\w+) "(.*)"  /\* (.*) \*/$', s, re.M)
        self.assertEqual(len(self.texts), s.count("#define"))
        seven = s[s.index("#ifdef IC_FU_FEW_KANJI"):s.index("#else")]
        self.assertFalse(NOT_7300 & set(seven), "the IC-7300's own lines")

    def test_bytes_are_the_text(self):
        for name, c, text in self.texts:
            b = re.sub(rb"\\([0-7]{3})", lambda m: bytes([int(m[1], 8)]), c.encode("ascii"))
            self.assertEqual(b.decode("cp932"), text, name)
            self.assertLess(len(b), 64, name)

    def test_every_radio_can_draw_them(self):
        few = {"SW_2A", "SW_3A"}                 # one #else for the radios with these kanji, one line for the IC-7300
        for name, _, text in self.texts:
            for ch in text:
                self.assertTrue(ch.isascii() or ch in KANJI | OTHER or name in few and ch in NOT_7300 or "ぁ" <= ch <= "ヶ" and ch not in "わほどぼ",
                                f"{name}: {ch}")
        used = {ch for _, _, t in self.texts for ch in t if "一" <= ch <= "鿿"}
        self.assertEqual(used, KANJI | NOT_7300)

    def test_all_are_used(self):
        c = "".join((SRC / f).read_text(encoding="utf-8") for f in ("fw_screen.c", "fw_gone.c"))
        for name, _, _ in self.texts:
            self.assertRegex(c, rf"\bT_{name}\b")


if __name__ == "__main__":
    unittest.main()
