"""sdk/include/ic705_radio.h on the PC (zig cc) with the table the harness makes for each radio, and the
checks of what goes into it (core/models.toml, the profiles)."""
import copy
import importlib.util
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tools.ic705mod import build as B
from tools.ic705mod import harness as H

ROOT = Path(__file__).resolve().parents[1]
MAIN = r"""
#include <stdio.h>
#include <string.h>
#include "ic705_radio.h"
@INFO@
const struct ic_radio_info *ic_radio_info(void) { return &ic__radio_info; }
static uint16_t a[272][480], b[272][480], (*fb)[480];
static int list_open, injected;
int ic_ui_mode_list_open(void) { return list_open; }
int ic_touch_inject(uint32_t x, uint32_t y, uint32_t n) { injected = (int)(x * 1000000u + y * 1000u + n); return 1; }
void ic_screen_use(uint32_t f) { (void)f; }
void ic_screen_copy(uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, uint32_t dx, uint32_t dy)
{ for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) fb[dy + y][dx + x] = fb[sy + y][sx + x]; }
/* where the text goes, its size and colour (the glyphs are the SDK's own) */
uint32_t ic_screen_print(uint32_t x, uint32_t y, const char *s, uint32_t sc, uint16_t c)
{ for (; *s; s++, x += 6 * sc) for (uint32_t j = 0; j < 7 * sc; j++) for (uint32_t i = 0; i < 5 * sc; i++)
      fb[y + j][x + i] = (uint16_t)(c ^ (*s << 5) ^ (i << 3) ^ j);
  return x; }
/* FT8's own drawing before the SDK had the button (mods/ft8/src/ui.c, 2026-12-25) */
static void before(int ic7300, int lit)
{
    uint16_t c = lit ? 0x87F0u : 0xFFFFu;
    if (ic7300) {
        ic_screen_copy(390, 220, 77, 43, 390, 171);
        for (uint32_t x = 402; x < 390 + 77 - 4; x++) ic_screen_copy(400, 171, 1, 43, x, 171);
        ic_screen_print(390 + (77 - 34) / 2, 171 + (43 - 14) / 2, "FT8", 2, c);
        return;
    }
    ic_screen_copy(290, 164, 87, 49, 390, 164);
    for (uint32_t x = 0; x < 58; x++) ic_screen_copy(305, 164, 1, 49, 406 + x, 164);
    ic_screen_print(406 + (58 - 34) / 2, 183, "FT8", 2, c);
}
int main(int argc, char **argv)
{
    int r73 = argc > 1 && !strcmp(argv[1], "7300"), same = 1, hits = 0, wrong = 0;
    printf("%s|%s|%d", ic_model_name(), ic_net_kind_name(), (int)(ic_radio_info()->size == sizeof(struct ic_radio_info)));
    printf("|%d%d%d", ic_mode_button_draw(0, "FT8", 0), ic_mode_button_hit(430, 190), ic_mode_list_close());
    list_open = 1;
    for (int lit = 0; lit < 2; lit++) {
        uint32_t v = 7;
        for (int y = 0; y < 272; y++) for (int x = 0; x < 480; x++) { v = v * 1103515245u + 12345u; a[y][x] = b[y][x] = (uint16_t)(v >> 12); }
        fb = a; before(r73, lit);
        fb = b; if (!ic_mode_button_draw(0, "FT8", lit)) same = 0;
        if (memcmp(a, b, sizeof a)) same = 0;
    }
    for (uint32_t y = 0; y < 272; y++) for (uint32_t x = 0; x < 480; x++) {
        int was = r73 ? x >= 390 && x < 467 && y >= 171 && y < 214 : x >= 392 && x < 470 && y >= 166 && y < 208;
        hits += ic_mode_button_hit(x, y); wrong += was != ic_mode_button_hit(x, y);
    }
    printf("|same%d|%d|%d|%d", same, hits > 0, wrong, ic_mode_list_close());
    printf("|%d|%d%d", injected, ic_mode_button_draw(0, "", 0), ic_mode_button_draw(0, "TOOLONG", 0));
    printf("|%d%d%d%d%d%d%d", ic_rx_covers(29999), ic_rx_covers(30000), ic_rx_covers(14074000), ic_rx_covers(145000000),
           ic_rx_covers(200000000), ic_rx_covers(430000000), ic_rx_covers(440000001));
    printf("|%d%d%d%d", ic_key_present(IC_KEY_EXIT), ic_key_present(IC_KEY_AF), ic_key_present(0x40), ic_key_present(300));
    puts(""); return 0;
}
"""


@unittest.skipUnless(importlib.util.find_spec("ziglang"), "ziglang not installed")
class RadioInfoTests(unittest.TestCase):
    def run_for(self, name, arg):
        d = Path(tempfile.mkdtemp())
        info = H.radio_info_source(H.Profile.load(H.PROFILES / name))
        (d / "m.c").write_text(MAIN.replace("@INFO@", info), encoding="ascii")
        exe = d / ("m.exe" if sys.platform == "win32" else "m")
        subprocess.run([sys.executable, "-m", "ziglang", "cc", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-Wno-missing-braces", "-I", str(ROOT / "sdk" / "include"), "-o", str(exe), str(d / "m.c")], check=True)
        return subprocess.run([str(exe), arg], capture_output=True, text=True, check=True).stdout.strip()

    def test_ic705(self):
        self.assertEqual(self.run_for("705-1.40-J.toml", "705"),
                         "IC-705|WLAN|1|000|same1|1|0|1|430237003|00|0111010|1100")

    def test_ic7300(self):
        self.assertEqual(self.run_for("7300-1.43.toml", "7300"),
                         "IC-7300||1|000|same1|1|0|1|430237003|00|0110000|1010")


class RadioItemsTests(unittest.TestCase):
    def profile(self, name="705-1.40-J.toml"):
        p = copy.deepcopy(H.Profile.load(H.PROFILES / name))
        p.program = b"M" * 0x110000           # made up: the IC-705's side marker is copied from the user's program
        return p

    def test_what_the_ic9700_profile_must_hold(self):
        """The owner's answers of 2026-12-25: no transmitting in the DD (and satellite) mode, no connection to
        the radio itself. A profile without them is not built for the IC-9700."""
        ic9700, p = H.get_model("ic9700"), self.profile()
        with self.assertRaisesRegex(H.HarnessError, "voice_tx. needs tx_refuse.dd; .*tx_refuse.satellite.*net. needs net.refuse_own"):
            H.check_required(ic9700, p)
        p.data["tx_refuse"] = [{"name": n, "at": 0x20400000 + i, "mask": 1, "value": 1} for i, n in enumerate(("dd", "satellite", "dualwatch", "sub"))]
        p.data["net"]["refuse_own"] = False
        with self.assertRaisesRegex(H.HarnessError, "net.refuse_own"):
            H.check_required(ic9700, p)
        p.data["net"]["refuse_own"] = True
        H.check_profile(p.data, "x")
        H.check_required(ic9700, p)
        d = H.core_defines(p)
        self.assertIn("-DIC_TX_REFUSE=" + ",".join(f"{{{0x20400000 + i:#x}u,0x1u,0x1u}}" for i in range(4)), d)
        self.assertIn("-DIC_NET_REFUSE_OWN=1", d)
        for name in ("705-1.40-J.toml", "7300-1.43.toml"):              # the others: nothing new in their build
            q = self.profile(name)
            H.check_required(H.model_of(q), q)
            self.assertFalse([x for x in H.core_defines(q) if re.match("-DIC_(TX_REFUSE|NET_REFUSE_OWN)", x)])

    @unittest.skipUnless(shutil.which(B.GCC), "needs arm-none-eabi-gcc")
    def test_the_refusals_are_built(self):
        """tx.c, net.c and runtime.c with the IC-9700's items: compiled, and the code grows by them."""
        p, sizes = self.profile(), []
        freq = {k: p.data["radio"].pop(k) for k in ("tx_freq", "tx_freq_side", "tx_freq_bad")}
        for more in (False, True):
            if more:
                p.data["tx_refuse"] = [{"name": "dd", "at": 0x20400000, "mask": 0xF0, "value": 0x80}]
                p.data["net"]["refuse_own"] = True
                p.data["radio"].update(freq)
                H.check_profile(p.data, "x")
            d, row = Path(tempfile.mkdtemp()), []
            for f in ("tx", "net", "runtime"):
                o = d / f"{f}.o"
                H._run([B.GCC, *H.CFLAGS, *H.core_defines(p), "-I", str(H.SDK / "include"), "-I", str(H.SDK / "src"),
                        "-c", str(H.SDK / "src" / f"{f}.c"), "-o", str(o)])
                row.append(int(H._run([B.GCC.replace("gcc", "size"), str(o)]).splitlines()[1].split()[0]))
            sizes.append(row)
        for before, after in zip(*sizes):
            self.assertGreater(after, before)

    @unittest.skipUnless(shutil.which(B.GCC), "needs arm-none-eabi-gcc")
    def test_a_radio_without_the_pbt_and_af_dials(self):
        """The IC-9700 turns the PBT with MULTI and its AF knobs are not counters: [dial] leaves them out."""
        for name in ("705-1.40-J.toml", "7300-1.43.toml"):         # both ways of reading the touch
            p, sizes = self.profile(name), []
            for k in (None, ("pbt", "seen_pbt"), ("af", "seen_af")):
                for x in k or ():
                    p.data["dial"].pop(x, None)
                H.check_profile(p.data, "x")
                o = Path(tempfile.mkdtemp()) / "runtime.o"
                H._run([B.GCC, *H.CFLAGS, *H.core_defines(p), "-I", str(H.SDK / "include"), "-I", str(H.SDK / "src"),
                        "-c", str(H.SDK / "src" / "runtime.c"), "-o", str(o)])
                sizes.append(int(H._run([B.GCC.replace("gcc", "size"), str(o)]).splitlines()[1].split()[0]))
            self.assertTrue(sizes[0] > sizes[1] > sizes[2], sizes)
        p = self.profile()
        p.data["dial"].pop("seen_pbt")
        with self.assertRaisesRegex(H.HarnessError, "pbt, seen_pbt come together"):
            H.check_profile(p.data, "x")

    def test_bad_items_refused(self):
        def bad(change, text):
            p = self.profile()
            change(p.data)
            with self.assertRaisesRegex(H.HarnessError, text):
                H.check_profile(p.data, "x")
        bad(lambda d: d.update(tx_refuse=[{"name": "dd", "at": 1, "mask": 1}]), r"\[\[tx_refuse\]\] 1 lacks value")
        bad(lambda d: d.update(tx_refuse=[{"name": "dd", "at": 1, "mask": 1, "value": 2}]), "value within it")
        bad(lambda d: d["mode_button"].update(close=[100, 100]), "none of the .*touch_targets")
        bad(lambda d: d["mode_button"].update(cover=[406]), "cover must be 2 numbers")
        bad(lambda d: d["mode_button"].pop("hit"), "lacks hit")
        import tomllib
        good = tomllib.loads(H.MODELS_FILE.read_text(encoding="utf-8"))
        for key, val, text in (("net", "wifi", "net must be one of"), ("rx_ranges", [[2, 1]], "rx_ranges must be"),
                               ("require", {"voice_txx": ["a.b"]}, "require voice_txx")):
            m = copy.deepcopy(good)
            m["ic9700"][key] = val
            with self.assertRaisesRegex(H.HarnessError, text):
                H.check_models(m)


if __name__ == "__main__":
    unittest.main()
