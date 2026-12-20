# SPDX-License-Identifier: MIT
"""The numbers of MAP.BIN, read from mods/aprs/src/map_fmt.h (one place for the C and the tool)."""
from __future__ import annotations

import re
from pathlib import Path

HEADER = Path(__file__).resolve().parents[2] / "mods" / "aprs" / "src" / "map_fmt.h"
C = {m[0]: int(m[1]) for m in re.findall(r"#define (MAP_\w+) (\d+)", HEADER.read_text(encoding="ascii"))}
globals().update(C)
