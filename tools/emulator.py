# SPDX-License-Identifier: GPL-2.0-only
"""The public emulator's tools, used here and not copied (GPL-2.0-only, tools/ic705mod/LICENSE).

The update-file pieces this project needs already live in the public emulator
(https://github.com/JJ1BBY/ic705-emulator, GPL-2.0-only): the IC-7300 update file
(tools/ic7300dat: check, the flash image, with_program), the LZSS both radios use
(tools/ic7300dat/lzss.py), the program inside a flash image (tools/rza1h/program_image.py)
and the SD card image (tools/rza1h/fat32.py). They are loaded from a clone of it, under the
package name `emutools` (both repositories call their package `tools`).

Where the clone is: the environment variable IC_EMULATOR, else ../ic705-emulator beside this
repository, else work/ic705-emulator inside it.
"""

from __future__ import annotations

import importlib
import importlib.util
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NAME = "emutools"


class EmulatorMissing(RuntimeError):
    pass


def emulator_dir() -> Path:
    tried = []
    env = os.environ.get("IC_EMULATOR")
    for p in ([Path(env)] if env else []) + [ROOT.parent / "ic705-emulator", ROOT / "work" / "ic705-emulator"]:
        tried.append(str(p))
        if (p / "tools" / "ic7300dat" / "lzss.py").is_file():
            return p
    raise EmulatorMissing("the public emulator (ic705-emulator) was not found; clone it and set IC_EMULATOR "
                          "to its folder. Looked in: " + ", ".join(tried))


def _package():
    if NAME in sys.modules:
        return sys.modules[NAME]
    tools = emulator_dir() / "tools"
    spec = importlib.util.spec_from_file_location(NAME, tools / "__init__.py",
                                                  submodule_search_locations=[str(tools)])
    mod = importlib.util.module_from_spec(spec)
    sys.modules[NAME] = mod
    spec.loader.exec_module(mod)
    return mod


def load(name: str):
    """A module of the emulator's tools package, e.g. load("ic7300dat.format")."""
    _package()
    return importlib.import_module(f"{NAME}.{name}")


def lzss():
    return load("ic7300dat.lzss")


def ic7300dat():
    return load("ic7300dat.format")


def program_image():
    return load("rza1h.program_image")


def fat32():
    return load("rza1h.fat32")


def sdhi():
    return load("rza1h.sdhi")
