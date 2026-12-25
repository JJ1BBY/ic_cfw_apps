# SPDX-License-Identifier: MIT
"""A module that transmits is not made for a radio that may transmit on another frequency than the one the
module looks at, until the module asks for the transmit frequency and the radio's profile gives it (in the
IC-9700's satellite mode MAIN receives and SUB transmits, and ic_frequency_hz is MAIN's). Not known: not sent.
ic_tx_frequency_hz answers 0 (not known) where the profile has no [radio] tx_freq, so asking alone is not enough:
the SDK's own refusal covers the satellite mode, not split or duplex.

Only the source and the manifest are read here: that the answer is used rightly is for the module's own tests."""
from __future__ import annotations

import re
import tempfile
import tomllib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODULES = ("aprs", "aprsmsg", "aprsplus", "aprsigate", "mahjong", "ft8", "examples/cw-keyer")
BEFORE = {"ic705", "ic7300"}                  # the radios these modules transmit on today; every other must ask
ASKS = re.compile(r"\bic_tx_frequency_hz\s*\(")


def answers(model: str) -> bool:
    """the radio can say its transmit frequency: it has a profile, and every one has [radio] tx_freq"""
    models = tomllib.loads((ROOT / "core" / "models.toml").read_text(encoding="utf-8"))
    files = sorted((ROOT / "core" / "profiles").glob(models[model]["profiles"] + "*.toml"))
    return bool(files) and all(tomllib.loads(f.read_text(encoding="utf-8")).get("radio", {}).get("tx_freq")
                               for f in files)


def trouble(manifest: dict, sources: str, answers=answers) -> str:
    """"" = may be made for its radios, else why not"""
    perms = manifest.get("permissions", {})
    if "tx" not in perms.get("list", []) + perms.get("optional", []):
        return ""
    other = sorted(set(manifest["module"].get("models", [])) - BEFORE)
    code = re.sub(r"/\*.*?\*/|//[^\n]*", "", sources, flags=re.S)
    if other and not ASKS.search(code):
        return f"transmits on {', '.join(other)} without asking for the transmit frequency"
    silent = [x for x in other if not answers(x)]
    if silent:
        return f"transmits on {', '.join(silent)}, whose profile does not give the transmit frequency ([radio] tx_freq)"
    return ""


def sources(mod: Path, manifest: dict) -> str:
    files = sorted((mod / "src").glob("*.c"))
    for n in manifest.get("build", {}).get("sources", []):           # a name, or a pattern ("ft8/*.c")
        found = sorted(ROOT.glob(n))
        if not found:                     # passed over in silence, the check would miss a source
            raise AssertionError(f"{mod.name}: [build] sources {n!r} finds no file")
        files += found
    if not files:
        raise AssertionError(f"{mod.name}: no sources")
    text = "\n".join(f.read_text(encoding="utf-8") for f in files)
    # and the module's own headers those include (the mahjong asks in mj_air.h)
    own = [mod / "src" / n for n in sorted(set(re.findall(r'^\s*#\s*include\s*"([^"]+)"', text, re.M)))]
    return "\n".join([text, *(f.read_text(encoding="utf-8") for f in own if f.is_file())])


class TxFrequencyTests(unittest.TestCase):
    def test_the_modules(self):
        for name in MODULES:
            with self.subTest(name):
                mod = ROOT / "mods" / name
                m = tomllib.loads((mod / "module.toml").read_text(encoding="utf-8"))
                self.assertEqual(trouble(m, sources(mod, m)), "")

    def test_the_check_itself(self):
        def m(models, perms, key="list"):
            return {"module": {"models": models}, "permissions": {key: perms}}
        def yes(_): return True
        ask = "if (ic_tx_frequency_hz() != f) return;"
        both = m(["ic705", "ic9700"], ["tx"])
        self.assertIn("without asking", trouble(both, "ic_frequency_hz();", yes))
        self.assertIn("without asking", trouble(m(["ic9700"], ["tx"], "optional"), "", yes))
        self.assertIn("without asking", trouble(both, f"/* {ask} */ // {ask}", yes))           # a comment only
        self.assertIn("does not give", trouble(both, ask, lambda _: False))                    # it would answer 0
        self.assertEqual(trouble(both, ask, yes), "")
        self.assertEqual(trouble(m(["ic705", "ic9700"], ["net"]), "", lambda _: False), "")    # never transmits
        self.assertEqual(trouble(m(["ic705", "ic7300"], ["tx"]), "", lambda _: False), "")
        self.assertIn(answers("ic705"), (True, False))        # the real tables are read
        with self.assertRaisesRegex(AssertionError, "finds no file"):
            sources(ROOT / "mods" / "ft8", {"build": {"sources": ["third_party/ft8_lib/ft8/*.nothing"]}})
        with tempfile.TemporaryDirectory() as d:              # a header counts only where a source includes it
            src = Path(d) / "src"
            src.mkdir()
            (src / "air.h").write_text(ask)
            (src / "a.c").write_text("")
            self.assertNotIn(ask, sources(Path(d), {}))
            (src / "a.c").write_text('#include "air.h"\n')
            self.assertIn(ask, sources(Path(d), {}))
        with self.assertRaises(KeyError):
            answers("ic0000")                                 # a radio that is not in the table: an error


if __name__ == "__main__":
    unittest.main()
