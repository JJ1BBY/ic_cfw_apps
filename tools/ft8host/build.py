"""Build the host (PC) FT8 tools from third_party/ft8_lib with the C compiler
of the `ziglang` package: work/bin/gen_ft8.exe and work/bin/decode_ft8.exe.

    python -m tools.ft8host.build
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LIB = ROOT / "third_party" / "ft8_lib"
OUT = ROOT / "work" / "bin"


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    srcs = sorted(str(p) for p in (LIB / "ft8").glob("*.c")) + sorted(str(p) for p in (LIB / "common").glob("*.c"))
    srcs += [str(LIB / "fft" / "kiss_fft.c"), str(LIB / "fft" / "kiss_fftr.c")]
    for tool in ("gen_ft8", "decode_ft8"):
        exe = OUT / (tool + (".exe" if sys.platform == "win32" else ""))
        cmd = [sys.executable, "-m", "ziglang", "cc", "-O2", "-I", str(LIB),
               "-include", str(Path(__file__).with_name("compat.h")),
               "-o", str(exe), str(LIB / "demo" / (tool + ".c")), *srcs, "-lm"]
        subprocess.run(cmd, check=True)
        print(exe)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
