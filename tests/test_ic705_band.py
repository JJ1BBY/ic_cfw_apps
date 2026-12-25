"""sdk/include/ic705_band.h on the PC (zig cc): the edges, the names, the numbers modules keep."""
import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

INC = Path(__file__).resolve().parents[1] / "sdk" / "include"
NAMES = ["160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m", "2m", "70cm", "23cm"]
EDGES = [(1800000, 2000000), (3500000, 4000000), (5000000, 5500000), (7000000, 7300000), (10100000, 10150000),
         (14000000, 14350000), (18068000, 18168000), (21000000, 21450000), (24890000, 24990000),
         (28000000, 29700000), (50000000, 54000000), (144000000, 148000000), (420000000, 450000000),
         (1240000000, 1300000000)]
MAIN = """#include <stdio.h>
#include "ic705_band.h"
int main(void) { unsigned hz; while (scanf("%u", &hz) == 1) printf("%d[%s]\\n", ic_band(hz), ic_band_name(ic_band(hz)));
 printf("n %d[%s][%s][%s]\\n", IC_BANDS, ic_band_name(-1), ic_band_name(0), ic_band_name(IC_BANDS + 1)); return 0; }
"""


@unittest.skipUnless(importlib.util.find_spec("ziglang"), "ziglang not installed")
class BandTests(unittest.TestCase):
    def test_bands(self):
        d = Path(tempfile.mkdtemp())
        (d / "m.c").write_text(MAIN)
        exe = d / ("m.exe" if sys.platform == "win32" else "m")
        subprocess.run([sys.executable, "-m", "ziglang", "cc", "-Wall", "-Wextra", "-Werror", "-I", str(INC), "-o", str(exe),
                        str(d / "m.c")], check=True)
        hz, want = [0, 4294967295, 9000000], ["0[]"] * 3
        for i, (lo, hi) in enumerate(EDGES, 1):
            hz += [lo - 1, lo, hi, hi + 1]
            want += ["0[]", f"{i}[{NAMES[i - 1]}]", f"{i}[{NAMES[i - 1]}]", "0[]"]
        out = subprocess.run([str(exe)], input=" ".join(map(str, hz)), capture_output=True, text=True, check=True).stdout
        self.assertEqual(out.split("\n")[:-1], want + ["n 14[][][]"])


if __name__ == "__main__":
    unittest.main()
