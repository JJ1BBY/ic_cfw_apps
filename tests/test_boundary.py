# SPDX-License-Identifier: MIT
"""What must never be in this repository (NOTICE.md, docs/checks/copyright.md): anything for removing or applying
the obfuscation of Icom's update files, references to the unpublished analysis, firmware files and what is made
from them, signing keys, paths of somebody's own folders. Every file git would take is looked at, so a mistake
stops here and not after it was published.

The words are put together from pieces, so that this file passes its own check."""
from __future__ import annotations

import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RECORDS = "docs/checks/"                       # the records say what was taken out, by name
DATA_OK = {"mods/mahjong/data/MJTILES.BIN"}    # our own pictures and an OFL font (docs/checks/copyright.md)
# the files that say that the update files are obfuscated and that nothing here removes it
MAY_SAY = {"NOTICE.md", "README.md", "README.ja.md", "tools/ic705plain/__init__.py", "tools/ic705plain/format.py",
           "tools/ic705plain/ic9700.py", "tools/ic705mod/stock.py", "tests/test_boundary.py", "tests/test_ic705mod.py"}

ANYWHERE = {
    "a private tool for an obfuscated file": "ic705" + r"dat\b|ic9700" + r"dat\b",
    "code or words for the obfuscation": "de" + r"-?obfus|x" + r"code\b|key" + r"stream|(?:de|un)" + "scrambl|stream" + "_x|counter" + "_start"
                                         + "|難読化を外す" + "コード[^・]",
    "somebody's own folder": r"[A-Za-z]:[\\/]+Users[\\/]+\w",
}
NOT_IN_RECORDS = {
    "a reference to the radio's repair book": "service" + r"[ -]manual|サービス" + "マニュアル",
    "a reference to the unpublished analysis": r"\bnotes" + r"/|PROVEN" + r"ANCE|\bCLAUDE" + r"\.md|\bagents" + "/",
}
SAYS = re.compile("obfus" + "cat|難" + "読化", re.I)
FILES = re.compile(r"\.(dat|bin|img|key|icm|icl|icp|elf|flash)$|^(firmware|work|out|keys)/", re.I)


def problems(name: str, data: bytes) -> list[str]:
    out = []
    if FILES.search(name) and name not in DATA_OK:
        out.append(f"{name}: a file of this kind is never in Git")
    if name in DATA_OK:
        return out
    text = data.decode("utf-8", "replace")
    rules = dict(ANYWHERE)
    if not name.startswith(RECORDS):
        rules.update(NOT_IN_RECORDS)
        if name not in MAY_SAY and (m := SAYS.search(text)):
            out.append(f"{name}:{text[:m.start()].count(chr(10)) + 1}: speaks of the obfuscation (a file not listed in MAY_SAY)")
    for what, rule in rules.items():
        if m := re.search(rule, text, re.I):
            if name.startswith(RECORDS) and what.startswith("code or words"):
                continue                        # the records name the words they looked for
            out.append(f"{name}:{text[:m.start()].count(chr(10)) + 1}: {what} ({m.group(0)!r})")
    return out


class BoundaryTests(unittest.TestCase):
    def test_every_file(self):
        try:
            r = subprocess.run(["git", "-C", str(ROOT), "-c", "core.quotepath=off", "ls-files", "-co", "--exclude-standard"],
                               capture_output=True, check=True)
        except (OSError, subprocess.CalledProcessError) as e:
            self.skipTest(f"not a git checkout ({e})")
        names = [n for n in r.stdout.decode("utf-8").split("\n") if n and (ROOT / n).is_file()]
        self.assertGreater(len(names), 200)                          # the list is the repository's, not empty
        found = [p for n in names for p in problems(n, (ROOT / n).read_bytes())]
        self.assertEqual(found, [], "\n" + "\n".join(found))

    def test_the_check_itself(self):
        bad = {"tools/x.py": ["from tools.ic9700" + "dat import format", "def de" + "obfuscate(b):", "x" + "code(data)",
                              "see notes" + "/a.md", "(PROVEN" + "ANCE.md)", "obfus" + "cated", "C:" + "\\Users\\someone\\a", "the service" + " manual"],
               "a/705.dat": [""], "work/x.txt": [""], "MODS/FT8.ICP": [""], "keys/module.key": [""], "flash_a.bin": [""],
               RECORDS + "a.md": ["tools/ic705" + "dat"]}
        for name, texts in bad.items():
            for t in texts:
                with self.subTest(name, t=t):
                    self.assertTrue(problems(name, t.encode()))
        self.assertEqual(problems("NOTICE.md", ("the files are obfus" + "cated").encode()), [])
        self.assertEqual(problems(RECORDS + "sync.md", ("notes" + "/ への参照を外した").encode()), [])


if __name__ == "__main__":
    unittest.main()
