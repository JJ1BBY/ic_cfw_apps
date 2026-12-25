# SPDX-License-Identifier: GPL-2.0-only
"""The IC-705's and the IC-9700's update file as a container, as each user prepares it (format.py: the IC-705's,
ic9700.py: the IC-9700's). Nothing here removes or applies the update file's obfuscation."""


def tool_of(buf: bytes):
    """The module for this file, by its layout: the one whose header lengths add up to the file. None or both:
    refused (ValueError), never taken for one radio's by default."""
    from . import format as ic705
    from . import ic9700
    found, why = [], []
    for name, mod in (("IC-705", ic705), ("IC-9700", ic9700)):
        try:
            mod.parse(buf)
            found.append(mod)
        except mod.DatFormatError as e:
            why.append(f"{name}: {e}")
    if len(found) != 1:
        raise ValueError("this file is not laid out as an IC-705 or IC-9700 update file (" + "; ".join(why) + ")"
                         if not found else "this file reads as either radio's")
    return found[0]
