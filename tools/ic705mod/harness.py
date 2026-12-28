# SPDX-License-Identifier: GPL-2.0-only
"""Module harness, stage H1: firmware profiles,
module manifests (module.toml), named hooks, combining several modules,
build-time settings, memory accounting, permission checks.

Licence: GPL-2.0-only (tools/ic705mod/LICENSE): it uses the public emulator's tools (tools/emulator.py).

    python -m tools.ic705mod build --dat firmware/705J140.dat \
        --mod mods/examples/tick-counter --mod mods/examples/key-logger \
        --set org.example.key-logger.max_lines=8 --out work/out/demo

Outputs (derived from the user's Icom firmware, so they stay local and are
never distributed): program.bin, flash_b.bin (stock on side A, the mod on
side B, side-B marker), mod.dat, report.json.
"""

from __future__ import annotations

import hashlib
import json
import re
import shutil
import struct
import subprocess
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

from tools import emulator
from tools.ic705plain import format as F

from . import build as B

ROOT = Path(__file__).resolve().parents[2]
PROFILES = ROOT / "core" / "profiles"
SDK = ROOT / "sdk"
SDK_VERSION = (0, 2, 3)

# SDK functions each permission allows a module to call; memset/memcpy and
# the compiler's helper routines are always allowed.
PERMISSION_FUNCTIONS = {
    # ic__log: the SDK's log ring (sdk/src/runtime.c), read by FT8 to copy it to the card (mods/ft8/src/evlog.c)
    "log": {"ic_log", "ic_log_u32", "ic__log"},
    "time.read": {"ic_tick_count", "ic_clock"},
    "radio.read": {"ic_frequency_hz", "ic_tx_frequency_hz", "ic_ui_mode_list_open", "ic_ui_two_bands", "ic_my_position", "ic_cw_pitch_hz", "ic_tx_state", "ic_my_call",
                   "ic_cw_busy", "ic_cw_wpm", "ic_cw_breakin"},
    "radio.preset": {"ic_preset_active", "ic_preset_load", "ic_preset_unload"},
    "radio.tune": {"ic_radio_tune", "ic_radio_mode"},
    "ui.input": {"ic_input_grab", "ic_input_grabbed", "ic_touch", "ic_touch_inject", "ic_dial_delta"},
    "audio.read": set(),
    "dv.read": set(),        # hook "dv.slowdata": D-STAR slow data received
    "afsk": set(),           # the AFSK library's receiving functions (libs/afsk: split.py adds them)
    "thread": {"ic_thread_start", "ic_sleep_ms"},
    "heap": {"ic_alloc", "ic_alloc_left"},
    "heap.firmware": {"ic_fw_alloc", "ic_fw_free"},
    # parts read while the module runs: the module's own [[part]] files
    "parts": {"ic_part_load", "ic_part_unload", "ic_part_fn"},
    "borrow.picture": {"ic_borrow_picture"},
    "gps.read": {"ic_gps_fix"},
    "settings": {"ic__setting_int", "ic__setting_str", "ic__setting_set", "ic__setting_text",
                 "ic__settings_load", "ic__settings_save"},
    "ui.draw": {"ic_overlay_open", "ic_overlay_color", "ic_overlay_clear", "ic_overlay_fill",
                "ic_overlay_text", "ic_overlay_show", "ic_overlay_background", "ic_overlay_window",
                "ic_overlay_print", "ic_overlay_paint", "ic_screen_copy", "ic_screen_fill", "ic_screen_print", "ic_screen_use",
                # colour and the radio's parts (sdk/include/ic705_ui.h)
                "ic_gfx_colors", "ic_gfx_fill", "ic_gfx_vgrad", "ic_gfx_rrect", "ic_gfx_frame", "ic_gfx_line",
                "ic_gfx_tri", "ic_gfx_circle", "ic_gfx_text", "ic_gfx_text_width", "ic_gfx_dim",
                "ic_ui_panel", "ic_ui_title", "ic_ui_button", "ic_ui_list_row", "ic_ui_scrollbar",
                "ic_ui_side_buttons", "ic_ui_dialog", "ic_ui_dialog_hit",
                "ic_text", "ic_text_sjis", "ic_text_pending", "ic_ui_band_notice"},
    # SDK 0.2: every transmission through ic_tx_request; the radio's own
    # voice TX start/stop and the CW keyer's send/stop are the SDK's alone
    "tx": {"ic_tx_request", "ic_tx_state_of", "ic_tx_end", "ic_tx_channel_busy",
           "ic_voice_tx_busy", "ic_voice_tx_memory", "ic_voice_tx_rescan"},
    "net": {"ic_net_state", "ic_net_info", "ic_net_resolve", "ic_tcp_open", "ic_tcp_send", "ic_tcp_recv",
            "ic_tcp_close"},
    "sd": {"ic_file_open", "ic_file_read", "ic_file_write", "ic_file_seek", "ic_file_close", "ic_file_delete"},
    "fpu": set(),            # plus every function of newlib's libm (_libm_functions)
    "libc": {"strlen", "strcpy", "stpcpy", "strncpy", "strcmp", "strncmp", "strchr", "strrchr", "strcat",
             "memmove", "memcmp", "memchr", "atoi", "strtol", "strtoul", "qsort", "abs", "labs"},
}
# Permission "fpu": the module is compiled for the VFP (softfp ABI, so its
# hooks keep the soft-float calling convention) and may use libm. The RTOS
# saves the VFP registers per thread (0x200057BC), the interrupt entry does
# not (0x200051C8): functions called from an "irq" site are checked to hold
# no VFP instruction (mark them __attribute__((target("general-regs-only")))).
FPU_CFLAGS = ["-mfloat-abi=softfp", "-mfpu=vfpv3"]
# The floating-point builds: "vfpv3" uses
# d0-d31 and lets [build] neon compile third-party code for NEON (IC-705 only);
# "vfpv3-d16" keeps to d0-d15 without NEON, for a radio whose RTOS saves only
# those (IC-7300) or a module meant for both. core/models.toml says which a
# model allows; the default is the model's first.
FPU_BUILDS = {"vfpv3": FPU_CFLAGS, "vfpv3-d16": ["-mfloat-abi=softfp", "-mfpu=vfpv3-d16"]}
KNOWN_PERMISSIONS = set(PERMISSION_FUNCTIONS) | {"tx.range", "raw"}
# [build] sources and include directories must be under these (repository-relative)
THIRD_PARTY = "third_party"
# ... or, for sources only, another module's own sources (mods/<name>/src/*.c): a
# module that shares them without a copy (AICW TEST uses AICW's front end and decoder).
# They are compiled as the module's own sources are (its flags,
# -Wall -Werror, its settings header), not as third-party code.
SHARED_RE = re.compile(r"^mods/(?:[a-z0-9][a-z0-9_-]*/)+src/[^/*?]+\.c$")
ALWAYS_ALLOWED = {"memset", "memcpy", "ic_launcher_open", "ic_launcher_epoch", "ic_module_stopping", "ic_has",
                  "ic_radio_info"}
ALWAYS_ALLOWED_PREFIX = "__aeabi_"
# The user's decision (2026-11-27): "送信範囲は法令で決まっているが
# 変調方法のFT8は問題ない". Changing the transmit frequency range (band
# edges etc.) is never built; transmitting with a modulation such as FT8
# (transmit audio, PTT) is the permission "tx" (hook audio.tx, ic_voice_tx_*,
# and the radio's own CW keyer, ic_cw_send / ic_cw_stop).
FORBIDDEN_PERMISSIONS = {"tx.range"}
# [permissions] optional cannot hold these: a transmission or raw access is never "where the radio has it"
NOT_OPTIONAL = {"tx", "tx.range", "raw"}

ID_RE = re.compile(r"^[a-z0-9]+(\.[a-z0-9][a-z0-9-]*)+$")
KEY_RE = re.compile(r"^[a-z][a-z0-9_]*$")


class HarnessError(Exception):
    pass


# ---- versions ---------------------------------------------------------------

def parse_version(s: str) -> tuple[int, int, int]:
    m = re.fullmatch(r"(\d+)\.(\d+)(?:\.(\d+))?", s.strip())
    if not m:
        raise HarnessError(f"bad version {s!r}")
    return int(m[1]), int(m[2]), int(m[3] or 0)


def version_ok(version: tuple[int, int, int], spec: str) -> bool:
    """spec: comma-separated comparisons, e.g. ">=0.1, <0.2"."""
    for part in spec.split(","):
        m = re.fullmatch(r"\s*(>=|<=|==|>|<)\s*([\d.]+)\s*", part)
        if not m:
            raise HarnessError(f"bad version range {spec!r}")
        op, v = m[1], parse_version(m[2])
        ok = {">=": version >= v, "<=": version <= v, "==": version == v,
              ">": version > v, "<": version < v}[op]
        if not ok:
            return False
    return True


# ---- firmware profiles ----------------------------------------------------------

@dataclass
class Profile:
    id: str
    data: dict
    program: bytes | None = None          # the user's program it was found from (detect_profile)

    @property
    def sites(self) -> dict:
        return self.data["sites"]

    @property
    def hooks(self) -> dict:
        return self.data["hooks"]

    @classmethod
    def load(cls, path: Path) -> "Profile":
        """A profile file, checked (check_profile): an item that is missing, not known or of a wrong
        kind stops here with the file's and the item's name, not later as a default or a KeyError."""
        try:
            data = tomllib.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as e:                 # ValueError: bad TOML, bad UTF-8
            raise HarnessError(f"{path.name}: cannot be read as a profile ({type(e).__name__}: {e})") from None
        check_profile(data, path.name)
        return cls(data["firmware"]["id"], data)


# What a profile may hold (core/profiles/*.toml), section by section: the items a section must
# have when it is there, and the ones it may have. A section is a function of the radio joined
# to the SDK: a radio without the function leaves the section out (its code is then not built,
# sdk/src #ifdef); a section that is there must be whole. A third radio adds a profile, and a
# new item only here and where it is used.
PROFILE_ALWAYS = ("firmware", "memory", "sites", "hooks")
PROFILE_SECTIONS: dict[str, tuple[tuple[str, ...], tuple[str, ...]]] = {
    # section: (must have, may have)
    "firmware": (("id", "name", "program_sha256", "program_base"), ("main_md5",)),
    "memory": (("code_start", "code_end"), ("heap_a", "heap_b", "heap_b_cached", "run")),
    "sdk": ((), ("icm", "lacks", "lacks_functions", "sd_root")),
    "fw_heap": (("malloc", "lock", "unlock", "free_list", "ready", "cap", "reserve"), ()),
    "code_heap": (("bytes", "reserve", "malloc", "lock", "unlock", "free_list", "ready", "when"), ()),
    "overlay": ((), ("color", "buffer")),
    "text": (("draw", "width", "choose_config", "image", "surface", "get_surface", "get_context", "make_current",
              "query_surface", "finish", "getfv", "setfv", "geti", "seti", "display", "wake_flag", "wake"),
             ("bind", "clear", "context", "layers", "layer", "heights_at", "surfaces_at", "vg_clear", "font_cache")),
    "rtos": (("thread_create", "delay", "worker_priority"), ()),
    "rtos_extend": (("tasks", "max_tasks", "tcb_size", "tcb_block", "tcb_pool", "tcb_pool_refs", "active",
                     "active_refs", "task_create", "stacks"), ()),
    "clock": (("base",), ("order",)),
    "gps": (("pos", "mode", "when"), ("valid", "select")),
    "dv": (("put", "free", "clear", "queue", "owner", "owner_take", "usbb_ring", "usbb_read", "auto", "fast", "my",
            "mode_dv"), ()),
    "radio": (("freq",), ("mode", "my_call", "cw_pitch", "tx_state", "tx_check", "power", "power_off", "ms_counter",
                           "tx_freq", "tx_freq_side", "tx_freq_bad", "my_position")),
    "cw_keyer": (("state", "ring", "start", "stop_fifo", "stop_memory", "breakin", "vfo_table", "mode_kind"),
                 ("wpm", "vfo_select")),
    "ui": ((), ("mode_list", "mode_list_open", "activity", "idle", "two_bands")),
    "tune": (("data", "set_freq", "set_mode"), ("refuse",)),
    "preset": (("select", "load", "active", "unload", "list"), ()),
    "voice_tx": (("send", "stop", "state", "table", "rescan", "rescan_busy", "wav_rate"), ()),
    "net": (("socket", "close", "connect", "send", "recv", "setsockopt", "resolve", "address", "mode", "status"),
            ("refuse_own",)),
    "fs": (("create", "open", "close", "read", "write", "seek", "delete", "wait", "mode_write", "mode_read",
            "mode_append", "wait_code"), ("dir_open", "dir_read", "dir_close", "dir_make")),
    "borrow": ((), ("picture",)),
    "mode_button": (("from", "to", "face", "cover", "text", "hit", "close"), ()),
    "capture": (("buffer",), ()),
    "touch": (("block", "state"), ()),
    "front": (("table",), ()),
    "dial": (("main", "multi", "seen_main", "seen_multi"), ("pbt", "seen_pbt", "af", "seen_af")),
    "launcher": (("rows", "quick"), ("key_pending", "function_screen", "function_screen_open", "function_page",
                                     "function_page_2", "popup")),
    "pin_log": (("watch", "span_ms"), ()),
    "version_display": (("boot_literal", "boot_max", "info_value", "info_spare", "info_len"), ()),
    "side_switch": (("power_port", "power_bit", "ms_counter", "hold_ms", "max_ms", "side_flag", "write_marker"),
                    ("marker_in_program", "marker_at", "done_flag", "rearm_gap_ms")),
    "update_guard": (("site", "error"), ("enabled",)),
    "loader_keep": (("site", "jump"), ()),
    "loader_write": (("enter", "program", "leave"), ()),
    # the in-CFW firmware updater (core/src/fw_update.c): the side geometry and the stock SPIBSC functions.
    "fw_update": (("side_a", "side_b", "side_cap", "fonts", "enter", "program", "leave", "erase",
                   "display_site", "display_kick", "restart",
                   "save_take", "save_give", "save_space", "save_start", "save_poll", "save_ext",
                   "save_gather", "save_bytes"),
                  # save_*: the firmware's own save of the settings to the card
                  # fonts_flash: the shared fonts' flash offset (705); ch1_*: the 2nd flash's DV DSP/FPGA part (9700)
                  # display_site, display_kick, restart: write mode, ended by a restart
                  # few_kanji: the font lacks kanji the other texts use (core/src/fw_text.h)
                  # in_module_area: its code is in the module area until the first app is read in (split.py)
                  # from_card: after that it is read back from the card, MODS/FWUPDATE.BIN (sdk/src/loader.c fu_back)
                  ("fonts_flash", "ch1_erase", "ch1_program", "few_kanji", "in_module_area", "from_card")),
    # the plain DAT as fw_update.c reads it; offsets only, no firmware bytes.
    # magic: the DAT's first word (other_magics: the other radios'); prog_head: bytes before the program's stream;
    # region: the letter a DAT for this program's region has, at region_at or region_from_end bytes before the end;
    # last_open: the newest stock version (x 100) that still takes a mod
    "dat_update": (("hdr", "main_len", "magic", "other_magics", "prog_head"),
                   ("region", "region_at", "region_from_end", "last_open", "part_len", "part_size", "sub0", "sub1")),
}
# sections with a shape of their own (checked below): the sites and hooks, the key tables, the list
# of places ic_touch_inject may press
# [net] kind = "lan": the wired LAN's TCP/IP library (the IC-9700) instead of the WLAN part's driver
NET_LAN_ITEMS = (("kind", "socket", "close", "connect", "send", "recv", "blocking", "last_error", "sem_wait", "sem_release",
                  "name_sem", "name_set", "name_wait", "link", "ready", "lease", "settings", "refuse_own"), ())
PROFILE_OTHER = ("sites", "hooks", "keys", "key_map", "mode_map", "touch_targets", "tx_refuse")
# items that come together or not at all
PROFILE_TOGETHER = {
    "gps": [("valid", "select")],
    "fs": [("dir_open", "dir_read", "dir_close", "dir_make")],
    "text": [("bind", "clear", "context", "layers", "layer", "heights_at", "surfaces_at")],
    "radio": [("power", "power_off")],
    "dial": [("pbt", "seen_pbt")],
    "ui": [("mode_list", "mode_list_open")],
    "launcher": [("function_screen", "function_screen_open", "function_page", "function_page_2", "popup")],
    "borrow.picture": [("base", "size")],
}
SITE_ITEMS = (("at", "original", "context"), ())
AUDIO_TX_BLOCK = 6                      # sdk/include/ic705.h IC_AUDIO_TX_BLOCK
SITE_CONTEXTS = ("task", "irq")
HOOK_ITEMS = (("site", "kind", "permissions"),
              ("signature", "description", "only_nonzero", "always", "only_when", "after_call", "before_call",
               "writable", "buffer", "pick", "half_rate", "judge_r2"))
# the kinds _dispatch_source builds, and what a kind needs of its hook besides
HOOK_KINDS = {"before": (), "before_r0": (), "before_r2": (), "before_r0_r1": (), "before_buffer": ("buffer",),
              "after": (), "after_r1": (), "after_args4": (), "after_r0_r1": ("after_call",),
              "after_result": (), "filter_result": (), "guard": ()}
TX_REFUSE_ITEMS = (("name", "at", "mask", "value"), ())
MODE_BUTTON_SIZES = {"from": 4, "to": 2, "cover": 2, "text": 2, "hit": 4, "close": 2}
TOUCH_TARGET_ITEMS = (("name", "rect", "when_at", "when_value"), ())


def _check_items(where: str, table, spec: tuple[tuple[str, ...], tuple[str, ...]]) -> None:
    must, may = spec
    if not isinstance(table, dict):
        raise HarnessError(f"{where} must be a table")
    lacks = [k for k in must if k not in table]
    if lacks:
        raise HarnessError(f"{where} lacks {', '.join(lacks)}")
    extra = [k for k in table if k not in must and k not in may]
    if extra:
        raise HarnessError(f"{where} has {', '.join(map(str, extra))}, which {'is' if len(extra) == 1 else 'are'} "
                           f"not known (known: {', '.join((*must, *may))})")


def check_profile(data: dict, name: str = "profile") -> None:
    """Refuse a profile with a section or an item missing, unknown or of a wrong shape, naming it."""
    for sec in PROFILE_ALWAYS:
        if sec not in data:
            raise HarnessError(f"{name}: no [{sec}]")
    for sec, table in data.items():
        where = f"{name} [{sec}]"
        if sec == "net" and isinstance(table, dict) and "kind" in table:
            if table["kind"] != "lan":
                raise HarnessError(f'{where} kind must be "lan" (the WLAN\'s has none)')
            _check_items(where, table, NET_LAN_ITEMS)
        elif sec in PROFILE_SECTIONS:
            _check_items(where, table, PROFILE_SECTIONS[sec])
        elif sec not in PROFILE_OTHER:
            raise HarnessError(f"{where} is not a section the harness knows "
                               f"(known: {', '.join((*PROFILE_SECTIONS, *PROFILE_OTHER))})")
    for sec, groups in PROFILE_TOGETHER.items():
        table = data
        for part in sec.split("."):
            table = table.get(part) if isinstance(table, dict) else None
        if table is None:
            continue
        if sec == "borrow.picture":
            _check_items(f"{name} [{sec}]", table, (groups[0], ()))
            continue
        for g in groups:
            have = [k for k in g if k in table]
            if have and len(have) != len(g):
                raise HarnessError(f"{name} [{sec}]: {', '.join(g)} come together; it lacks "
                                   f"{', '.join(k for k in g if k not in table)}")
    popup = data.get("launcher", {}).get("popup", False)
    if popup is not False and type(popup) is not int:
        raise HarnessError(f"{name} [launcher]: popup is an address, or false (nothing opens over the FUNCTION screen)")
    tx = data.get("text")
    if tx is not None and ("context" in tx) == ("vg_clear" in tx):
        # sdk/src/text.c draws one of two ways: into a layer lent by the firmware, or into its own surface
        raise HarnessError(f"{name} [text]: give bind, clear, context, layers (the firmware's layer) or "
                           "vg_clear (the SDK's own surface), one of the two")
    if "voice_tx" in data:
        # The transmit requests (sdk/src/tx.c) are built with [voice_tx]. They must have the radio's own
        # "may transmit now" judgement to ask before keying (the owner's rules for transmitting:
        # the stock judgement stays in the path), the transmit state and the millisecond counter of the
        # time-out: without one of them tx.c would transmit unchecked, or leave the requests out silently.
        r = data.get("radio", {})
        lacks = [k for k in ("tx_state", "tx_check") if k not in r]
        if "ms_counter" not in r and "ms_counter" not in data.get("side_switch", {}):
            lacks.append("ms_counter")
        if lacks:
            raise HarnessError(f"{name}: [voice_tx] (transmitting) needs [radio] {', '.join(lacks)}")
    fw, mem = data["firmware"], data["memory"]
    if not isinstance(fw["id"], str) or not re.fullmatch(r"[0-9A-Za-z]+-[0-9]+\.[0-9]+(-[0-9A-Za-z]+)?", fw["id"]):
        raise HarnessError(f"{name} [firmware] id {fw['id']!r} must be <model>-<version>[-<region>], e.g. 705-1.40-J")
    if not isinstance(fw["program_sha256"], str) or not re.fullmatch(r"[0-9a-f]{64}", fw["program_sha256"]):
        raise HarnessError(f"{name} [firmware] program_sha256 must be 64 hex digits (lower case)")
    if not mem["code_start"] < mem["code_end"] or fw["program_base"] >= mem["code_start"]:
        raise HarnessError(f"{name} [memory]: program_base < code_start < code_end does not hold")
    for k in ("heap_a", "heap_b"):
        if k in mem and not (isinstance(mem[k], list) and len(mem[k]) == 2 and mem[k][0] < mem[k][1]):
            raise HarnessError(f"{name} [memory] {k} must be [start, end]")
    sites, hooks = data["sites"], data["hooks"]
    if "run" in mem:
        r = mem["run"]
        if not (isinstance(r, list) and len(r) == 2 and all(isinstance(x, int) and not x & 0xFF for x in r)
                and mem["code_end"] <= r[0] < r[1]):
            raise HarnessError(f"{name} [memory] run must be [start, end], multiples of 0x100, above code_end")
    if ("run" in mem) != ("early" in sites):
        raise HarnessError(f"{name}: [memory] run and [sites.early] come together (the resident part is copied to "
                           "`run` by the call at that site)")
    for s, table in sites.items():
        _check_items(f"{name} [sites.{s}]", table, SITE_ITEMS)
        if table["context"] not in SITE_CONTEXTS:
            raise HarnessError(f"{name} [sites.{s}] context {table['context']!r} must be one of {', '.join(SITE_CONTEXTS)}")
    if "ui.tick" not in hooks:
        raise HarnessError(f"{name}: no [hooks.\"ui.tick\"] (the SDK's own tick hangs on it)")
    for h, spec in hooks.items():
        where = f'{name} [hooks."{h}"]'
        _check_items(where, spec, HOOK_ITEMS)
        if spec["kind"] not in HOOK_KINDS:
            raise HarnessError(f"{where} kind {spec['kind']!r} is not one of {', '.join(sorted(HOOK_KINDS))}")
        lacks = [k for k in HOOK_KINDS[spec["kind"]] if k not in spec]
        if lacks:
            raise HarnessError(f"{where}: kind {spec['kind']} needs {', '.join(lacks)}")
        if "pick" in spec:
            _check_items(f"{where} pick", spec["pick"], (("step", "count"), ()))
            if spec["kind"] != "before_r0" or any(type(v) is not int or v < 1 for v in spec["pick"].values()):
                raise HarnessError(f"{where}: pick is for kind before_r0, step and count 1 or more")
        if "half_rate" in spec and (spec["kind"] != "before_r0" or "pick" in spec or spec["half_rate"] != 2 * AUDIO_TX_BLOCK):
            raise HarnessError(f"{where}: half_rate is for kind before_r0 without pick, and {2 * AUDIO_TX_BLOCK} samples")
        if "judge_r2" in spec and (spec["kind"] != "before_r0_r1" or type(spec["judge_r2"]) is not int):
            raise HarnessError(f"{where}: judge_r2 (a function of the firmware) is for kind before_r0_r1")
        for s in ([spec["site"]] if isinstance(spec["site"], str) else spec["site"]):
            if s == "early":
                raise HarnessError(f"{where}: [sites.early] is the resident part's own copy, not a hook's")
            if s not in sites:
                raise HarnessError(f"{where} names the site {s!r}, which [sites] does not have")
        bad = [p for p in spec["permissions"] if p not in KNOWN_PERMISSIONS]
        if bad:
            raise HarnessError(f"{where}: unknown permissions {bad}")
    lk0 = data.get("loader_keep")
    if lk0 and lk0["site"] not in data["sites"]:
        raise HarnessError(f"{name} [loader_keep] names the site {lk0['site']!r}, which [sites] does not have")
    fs = data.get("fw_update", {}).get("display_site")
    if fs is not None and fs not in sites:
        raise HarnessError(f"{name} [fw_update] names the site {fs!r}, which [sites] does not have")
    ug = data.get("update_guard")
    if ug and ug["site"] not in sites:
        raise HarnessError(f"{name} [update_guard] names the site {ug['site']!r}, which [sites] does not have")
    for i, t in enumerate(data.get("touch_targets", [])):
        _check_items(f"{name} [[touch_targets]] {i + 1}", t, TOUCH_TARGET_ITEMS)
        if not (isinstance(t["rect"], list) and len(t["rect"]) == 4):
            raise HarnessError(f"{name} [[touch_targets]] {i + 1}: rect must be [x0, y0, x1, y1]")
    for k in ("valid", "select"):
        v = data.get("gps", {}).get(k)
        if v is not None and not (isinstance(v, list) and len(v) == 2 and all(type(x) is int for x in v)
                                  and 0 < v[1] < 0x100):
            raise HarnessError(f"{name} [gps] {k} must be [address, {'mask' if k == 'valid' else 'value'} of one byte]")
    mp = data.get("radio", {}).get("my_position")
    if mp is not None and not (isinstance(mp, list) and len(mp) == 3 and all(type(v) is int for v in mp)):
        raise HarnessError(f"{name} [radio] my_position must be [address, the choice's address, its value]")
    tb = data.get("ui", {}).get("two_bands")
    if tb is not None and not (isinstance(tb, list) and len(tb) == 2 and all(type(v) is int for v in tb)
                               and 0 < tb[1] < 0x100):
        raise HarnessError(f"{name} [ui] two_bands must be [address, mask of one byte]")
    mm = data.get("mode_map", {})
    if any(not k.isdecimal() or v not in MODE_BITS.values() for k, v in mm.items()):
        raise HarnessError(f"{name} [mode_map] must be \"<the radio's number>\" = <the SDK's, {MODE_BITS}>")
    for i, t in enumerate(data.get("tx_refuse", [])):
        where = f"{name} [[tx_refuse]] {i + 1}"
        _check_items(where, t, TX_REFUSE_ITEMS)
        if not (0 < t["mask"] < 256 and t["value"] & ~t["mask"] == 0):
            raise HarnessError(f"{where}: mask must be 1..255 and value within it (they are of the byte at `at`)")
    mb = data.get("mode_button")
    if mb:
        where = f"{name} [mode_button]"
        for k, n in MODE_BUTTON_SIZES.items():
            if not (isinstance(mb[k], list) and len(mb[k]) == n and all(isinstance(x, int) and 0 <= x < 480 for x in mb[k])):
                raise HarnessError(f"{where} {k} must be {n} numbers within the screen")
        x, y = mb["close"]
        if not any(t["rect"][0] <= x <= t["rect"][2] and t["rect"][1] <= y <= t["rect"][3]
                   for t in data.get("touch_targets", [])):
            raise HarnessError(f"{where} close is in none of the [[touch_targets]] (ic_touch_inject would refuse it)")
    bad = [p for p in data.get("sdk", {}).get("lacks", []) if p not in KNOWN_PERMISSIONS]
    if bad:
        raise HarnessError(f"{name} [sdk] lacks: unknown permissions {bad}")


def run_area(profile: Profile) -> tuple[int, int]:
    """Where the resident part and the module run: [memory] run when the profile has it (they are
    copied there early in the start, split.early_copy), else code_start..code_end, where the program
    image itself puts them."""
    mem = profile.data["memory"]
    return tuple(mem["run"]) if "run" in mem else (mem["code_start"], mem["code_end"])


def all_profiles() -> list[Profile]:
    return [Profile.load(p) for p in sorted(PROFILES.glob("*.toml"))]


def detect_profile(program: bytes) -> Profile:
    digest = hashlib.sha256(program).hexdigest()
    for p in all_profiles():
        if p.data["firmware"]["program_sha256"] == digest:
            p.program = bytes(program)
            return p
    raise HarnessError(f"no profile for this firmware (program SHA-256 {digest}); "
                       "the harness only builds for analysed versions")


# ---- radio models (core/models.toml) ------------------------------------------------

MODELS_FILE = ROOT / "core" / "models.toml"


# A model's row: what every row has, and what a radio not analysed yet may leave out (Model.need)
MODEL_ALWAYS = ("name", "profiles", "bit", "icm")
MODEL_LATER = ("fpu", "missing", "fw_heap_total", "fw_heap_cap", "fw_heap_reserve", "dat", "screen",
               "rx_ranges", "net")
MODEL_MAY = ("fw_heap_declare", "fw_heap_from", "require", "heap_code")
NET_KINDS = {"none": 0, "wlan": 1, "lan": 2}                # sdk/include/ic705_radio.h IC_NET_KIND_*
ICM_FORMATS = (3, 4)                 # the module file formats (split.py)


@dataclass
class Model:
    id: str
    data: dict

    @property
    def name(self) -> str:
        return self.data["name"]

    def need(self, key: str):
        """An item of the row that a radio not analysed yet leaves out: asking for it stops the
        build, it never becomes a default."""
        if key not in self.data:
            raise HarnessError(f"{MODELS_FILE.name} [{self.id}]: {key} is not set (not known yet for the {self.name})")
        return self.data[key]

    @property
    def fpu(self) -> list[str]:
        return self.need("fpu")

    @property
    def missing(self) -> dict:
        return self.need("missing")

    @property
    def bit(self) -> int:
        return self.data["bit"]

    @property
    def icm(self) -> list[int]:
        return self.data["icm"]

    @property
    def dat(self) -> str:
        return self.need("dat")

    @property
    def screen(self) -> tuple[int, int]:
        return tuple(self.need("screen"))


def sdk_screen() -> tuple[int, int]:
    """IC_SCREEN_W / IC_SCREEN_H of sdk/include/ic705.h: the screen the modules are written for."""
    text = (SDK / "include" / "ic705.h").read_text(encoding="utf-8")
    m = [re.search(rf"^#define IC_SCREEN_{k} (\d+)u$", text, re.M) for k in "WH"]
    if not all(m):
        raise HarnessError("sdk/include/ic705.h: IC_SCREEN_W / IC_SCREEN_H not found")
    return int(m[0][1]), int(m[1][1])


def check_models(data: dict, name: str = MODELS_FILE.name) -> None:
    """Refuse a model table with a row's item missing, unknown or wrong, naming it."""
    if not data:
        raise HarnessError(f"{name}: no model")
    bits, heads = {}, {}
    for mid, row in data.items():
        where = f"{name} [{mid}]"
        _check_items(where, row, (MODEL_ALWAYS, (*MODEL_LATER, *MODEL_MAY)))
        if not re.fullmatch(r"ic[0-9a-z]+", mid):
            raise HarnessError(f"{where}: a model's id is ic<letters and digits>")
        bit, icm, head = row["bit"], row["icm"], row["profiles"]
        if isinstance(bit, bool) or not isinstance(bit, int) or bit <= 0 or bit & (bit - 1) or bit >= 1 << 32:
            raise HarnessError(f"{where}: bit must be one bit of 32 (1, 2, 4, ...)")
        if bit in bits:
            raise HarnessError(f"{where}: bit {bit} is the {bits[bit]}'s already")
        bits[bit] = mid
        if not isinstance(icm, list) or not icm or any(x not in ICM_FORMATS for x in icm) or len(set(icm)) != len(icm):
            raise HarnessError(f"{where}: icm must list module file formats ({', '.join(map(str, ICM_FORMATS))})")
        if not isinstance(head, str) or not re.fullmatch(r"[0-9A-Za-z]+-", head):
            raise HarnessError(f"{where}: profiles must be the start of its profiles' ids, e.g. \"705-\"")
        for other, h in heads.items():
            if h.startswith(head) or head.startswith(h):
                raise HarnessError(f"{where}: profiles {head!r} and the {other}'s {h!r} would take the same profile")
        heads[mid] = head
        if "fpu" in row and (not isinstance(row["fpu"], list) or not row["fpu"]
                             or any(x not in FPU_BUILDS for x in row["fpu"])):
            raise HarnessError(f"{where}: fpu must list floating-point builds ({', '.join(sorted(FPU_BUILDS))})")
        sc = row.get("screen", [1, 1])
        if not isinstance(sc, list) or len(sc) != 2 or any(isinstance(x, bool) or not isinstance(x, int) or x <= 0 for x in sc):
            raise HarnessError(f"{where}: screen must be [width, height] in pixels")
        if row.get("net", "none") not in NET_KINDS:
            raise HarnessError(f"{where}: net must be one of {', '.join(NET_KINDS)}")
        rx = row.get("rx_ranges", [[0, 1]])
        if not (isinstance(rx, list) and 0 < len(rx) <= 4 and all(
                isinstance(r, list) and len(r) == 2 and 0 <= r[0] < r[1] < 1 << 32 for r in rx)):
            raise HarnessError(f"{where}: rx_ranges must be 1 to 4 [lowest, highest] in Hz")
        for sec, items in row.get("require", {}).items():
            if sec not in PROFILE_SECTIONS or not items or not all(re.fullmatch(r"[a-z_]+\.[a-z_0-9]+", x) for x in items):
                raise HarnessError(f"{where} require {sec}: a profile's section and items \"<section>.<key>\"")
        for perm, why in row.get("missing", {}).items():
            if perm not in KNOWN_PERMISSIONS:
                raise HarnessError(f"{where} missing: {perm!r} is not a permission")
            _check_items(f"{where} missing {perm}", why, (("reason", "hooks"), ()))
        if not isinstance(row.get("heap_code", True), bool):
            raise HarnessError(f"{where}: heap_code must be true or false")
        if row.get("fw_heap_from", "heap_a") != "heap_a":
            raise HarnessError(f"{where}: fw_heap_from, when given, is \"heap_a\"")


def models() -> dict[str, Model]:
    try:
        data = tomllib.loads(MODELS_FILE.read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise HarnessError(f"{MODELS_FILE.name}: cannot be read ({type(e).__name__}: {e})") from None
    check_models(data)
    return {k: Model(k, v) for k, v in data.items()}


def get_model(model_id: str) -> Model:
    ms = models()
    if model_id not in ms:
        raise HarnessError(f"unknown model {model_id!r} (one of {sorted(ms)})")
    return ms[model_id]


def model_of(profile: Profile) -> Model:
    for m in models().values():
        if profile.id.startswith(m.data["profiles"]):
            return m
    raise HarnessError(f"profile {profile.id}: no model in {MODELS_FILE.name} for it")


def fw_heap_limits(model: Model, profile: Profile | None = None) -> dict:
    """{cap, reserve, declare} for ic_fw_alloc: the profile's [fw_heap] when it has one
    (never above the model's), else the model's."""
    cap, reserve = model.need("fw_heap_cap"), model.need("fw_heap_reserve")
    h = profile.data.get("fw_heap") if profile else None
    if h:
        if h["cap"] > cap or h["cap"] > model.need("fw_heap_total"):
            raise HarnessError(f"profile {profile.id}: [fw_heap] cap {h['cap']} is above the {model.name}'s "
                               f"limit {cap} ({MODELS_FILE.name})")
        cap, reserve = h["cap"], h["reserve"]
    return {"cap": cap, "reserve": reserve, "declare": bool(model.data.get("fw_heap_declare", False))}


def target(profile: Profile, model: str | None = None, fpu: str | None = None) -> tuple[Model, str]:
    """The model the firmware is for (an explicit model must be that one) and the
    floating-point build: the one asked for if the model allows it, else the model's default."""
    m = model_of(profile)
    if model is not None and model != m.id:
        want = get_model(model)
        raise HarnessError(f"the firmware ({profile.id}) is for the {m.name}, not the {want.name}")
    check_screen(m)
    check_required(m, profile)
    ch = profile.data.get("code_heap")
    if ch and (ch["bytes"] % 64 or ch["bytes"] + 64 > m.need("fw_heap_cap") or ch["reserve"] < m.need("fw_heap_reserve")):
        raise HarnessError(f"{profile.id} [code_heap]: bytes (a multiple of 64) + 64 must be at most {m.need('fw_heap_cap')} "
                           f"and reserve at least {m.need('fw_heap_reserve')} ({MODELS_FILE.name} [{m.id}])")
    return m, check_fpu(m, fpu)


def check_required(m: Model, profile: Profile) -> None:
    """core/models.toml [<model>.require]: what this radio's profile must hold along with a section."""
    lacks = []
    for sec, items in m.data.get("require", {}).items():
        if sec not in profile.data:
            continue
        for item in items:
            s, k = item.split(".", 1)
            have = (any(t["name"] == k for t in profile.data.get("tx_refuse", [])) if s == "tx_refuse"
                    else profile.data.get(s, {}).get(k) is True)
            if not have:
                lacks.append(f"[{sec}] needs {item}")
    if lacks:
        raise HarnessError(f"{profile.id}: {'; '.join(lacks)} (the {m.name}, {MODELS_FILE.name} require)")


def radio_info_source(profile: Profile) -> str:
    """C for ic__radio_info (sdk/include/ic705_radio.h): the radio's facts for modules."""
    m = model_of(profile)
    if len(m.name) > 11:
        raise HarnessError(f"{MODELS_FILE.name} [{m.id}]: name is longer than 11 characters")
    keys = [0] * 4
    codes = key_map(profile).values() or [k["code"] for k in profile.data.get("keys", {}).values() if isinstance(k, dict)]
    for c in codes:
        keys[c >> 5] |= 1 << (c & 31)
    rx = ", ".join(f"{{ {lo}u, {hi}u }}" for lo, hi in m.need("rx_ranges"))
    mb = profile.data.get("mode_button")
    button = ", ".join(str(x) for x in (*mb["from"], *mb["to"], mb["face"], *mb["cover"], *mb["text"], *mb["hit"],
                                        *mb["close"])) if mb else "0"
    return ('#include "ic705_radio.h"\n'
            f'const struct ic_radio_info ic__radio_info = {{ sizeof(struct ic_radio_info), "{m.name}", '
            f"{{ {', '.join(f'{k:#x}u' for k in keys)} }}, {{ {rx} }}, {NET_KINDS[m.need('net')]}u, {{ {button} }}, "
            f"{profile.data.get('voice_tx', {}).get('wav_rate', 0)}u }};")


def check_screen(m: Model) -> None:
    """The modules are written for the SDK's screen (ic705.h): a radio with another is refused."""
    if m.screen != sdk_screen():
        raise HarnessError(f"the {m.name}'s screen is {m.screen[0]} x {m.screen[1]} ({MODELS_FILE.name}), the SDK's "
                           f"{sdk_screen()[0]} x {sdk_screen()[1]} (sdk/include/ic705.h IC_SCREEN_W / _H)")


def check_fpu(m: Model, fpu: str | None) -> str:
    if fpu is None:
        return m.fpu[0]
    if fpu not in FPU_BUILDS:
        raise HarnessError(f"--fpu {fpu!r}: one of {sorted(FPU_BUILDS)}")
    if fpu not in m.fpu:
        raise HarnessError(f"--fpu {fpu} is not safe on the {m.name} (allowed: {', '.join(m.fpu)}; "
                           "its RTOS saves only d0-d15 at a thread switch)")
    return fpu


def check_model(mods: list["Module"], model: Model, profile: Profile | None = None,
                combined: bool = True) -> None:
    """Refuse, with the reasons, modules that use what the model does not have
    (core/models.toml [<model>.missing]) or borrow more of the firmware heap than
    its limit. combined: the modules are in one program together (their fw_heap_bytes
    add up); False for SD module files, loaded one at a time."""
    faults = []
    for m in mods:
        for perm, why in model.missing.items():
            if perm in m.optional:                       # used only where the radio has it
                continue
            used = [f"permission {perm}"] if perm in m.permissions else []
            used += [f"hook {h}" for h in why.get("hooks", []) if h in m.hooks]
            if used:
                faults.append(f"{m.id}: the {model.name} {why['reason']} ({', '.join(used)})")
    if not model.data.get("heap_code", True) and not any(
            "code_heap" in p.data for p in all_profiles() if p.id.startswith(model.data["profiles"])):
        # libraries and parts run where the loader reads them, in heap_a
        for m in mods:
            what = [k for k, have in (("a library ([depends] libraries)", m.raw.get("depends", {}).get("libraries")),
                                      ("parts ([[part]])", m.raw.get("part")), ("a library itself", "library" in m.raw)) if have]
            if what:
                faults.append(f"{m.id}: {' and '.join(what)} would run in the SDK's heap, which cannot hold code on the "
                              f"{model.name}")
    total = 0
    if model.data.get("fw_heap_from") == "heap_a":
        lim = {"cap": 0, "reserve": 0, "declare": False}   # nothing is borrowed: no limit to keep
    else:
        lim = fw_heap_limits(model, profile)
    for m in mods:
        n = m.resources.get("fw_heap_bytes")
        if n is not None and (isinstance(n, bool) or not isinstance(n, int) or n < 0):
            faults.append(f"{m.id}: [resources] fw_heap_bytes must be a number of bytes")
            continue
        if "heap.firmware" not in m.permissions:
            continue
        if model.data.get("fw_heap_from") == "heap_a":
            continue                       # ic_fw_alloc from the SDK's heap_a: nothing borrowed from the firmware
        if n is None:
            if lim["declare"]:
                faults.append(f"{m.id}: uses heap.firmware; on the {model.name} it must state the most it "
                              f"borrows in [resources] fw_heap_bytes (limit {lim['cap']} bytes)")
            continue
        if n > lim["cap"]:
            faults.append(f"{m.id}: fw_heap_bytes {n} is above the {model.name}'s limit of {lim['cap']} bytes "
                          "for the firmware heap")
        total += n
    if combined and total > lim["cap"] and not any("fw_heap_bytes" in f for f in faults):
        faults.append(f"the modules together borrow {total} bytes of the firmware heap, above the "
                      f"{model.name}'s limit of {lim['cap']}")
    if faults:
        raise HarnessError("; ".join(faults))


# ---- module manifests --------------------------------------------------------------

@dataclass
class Setting:
    key: str
    type: str
    default: object
    label: str = ""
    min: float | None = None
    max: float | None = None
    choices: dict | None = None
    build_only: bool = False      # not in the run-time table (ic_setting_*): chosen at build time only

    def check(self, value):
        t = self.type
        if t == "bool":
            if not isinstance(value, bool):
                raise HarnessError(f"{self.key}: expected true/false")
        elif t == "int":
            if not isinstance(value, int) or isinstance(value, bool):
                raise HarnessError(f"{self.key}: expected an integer")
            if self.min is not None and value < self.min or self.max is not None and value > self.max:
                raise HarnessError(f"{self.key}: {value} outside {self.min}..{self.max}")
        elif t == "enum":
            if value not in (self.choices or {}):
                raise HarnessError(f"{self.key}: {value!r} is not one of {list(self.choices or {})}")
        elif t == "str":
            # plain printable ASCII only (it becomes a C string literal); max = length limit
            limit = int(self.max) if self.max is not None else 16
            if not isinstance(value, str) or len(value) > limit or not re.fullmatch(r"[A-Za-z0-9 /.+\-]*", value):
                raise HarnessError(f"{self.key}: expected up to {limit} characters of A-Z, 0-9, space, / . + -")
        else:
            raise HarnessError(f"{self.key}: setting type {t!r} is not supported in SDK 0.1")
        return value

    def c_value(self, value) -> str:
        if self.type == "bool":
            return "1" if value else "0"
        if self.type == "enum":
            return str(list(self.choices).index(value))
        if self.type == "str":
            return '"' + value + '"'
        return str(int(value))


@dataclass
class Module:
    path: Path
    id: str
    name: str
    version: str
    license: str
    sdk: str
    supports: list[str]
    hooks: dict[str, str]
    permissions: list[str]
    resources: dict
    requires: list[str] = field(default_factory=list)
    conflicts: list[str] = field(default_factory=list)
    settings: list[Setting] = field(default_factory=list)
    tests: list[dict] = field(default_factory=list)
    order: int = 100
    raw: dict = field(default_factory=dict)

    @property
    def optional(self) -> set[str]:
        """[permissions] optional: the permissions used only where the radio has them."""
        return set(self.raw.get("permissions", {}).get("optional", []))

    def optional_hooks(self, profile: "Profile | None" = None) -> set[str]:
        """The module's hooks that belong to its optional permissions: those core/models.toml lists
        under such a permission for a model without it, and those whose permissions in the profile
        are all optional. They are joined only where the radio has them."""
        opt = self.optional
        if not opt:
            return set()
        out = set()
        for mdl in models().values():
            # a radio not analysed yet (no `missing` in its row) adds none
            for perm, why in mdl.data.get("missing", {}).items():
                if perm in opt:
                    out |= set(why.get("hooks", []))
        if profile is not None:
            for h in self.hooks:
                need = set(profile.hooks.get(h, {}).get("permissions", []))
                if need and need <= opt:
                    out.add(h)
        return out & set(self.hooks)

    @classmethod
    def load(cls, path: Path) -> "Module":
        """A damaged manifest (not TOML, a missing or wrongly typed field) is a
        HarnessError like every other fault of a module, so that the callers
        report it (the web UI lists every module under mods/)."""
        try:
            return cls._load(path)
        except HarnessError:
            raise
        except (KeyError, TypeError, ValueError, AttributeError) as e:    # ValueError: also bad TOML, bad UTF-8
            raise HarnessError(f"{path / 'module.toml'}: bad manifest ({type(e).__name__}: {e})") from e

    @classmethod
    def _load(cls, path: Path) -> "Module":
        f = path / "module.toml"
        if not f.exists():
            raise HarnessError(f"{path}: no module.toml")
        d = tomllib.loads(f.read_text(encoding="utf-8"))
        m = d.get("module", {})
        for k in ("id", "name", "version", "license", "sdk"):
            if k not in m:
                raise HarnessError(f"{f}: [module] needs {k!r}")
        if not ID_RE.match(m["id"]):
            raise HarnessError(f"{f}: bad id {m['id']!r}")
        parse_version(m["version"])
        # the module file's name on the card and the settings file's (split._icm_name, settings_file)
        if "short" in m and not re.fullmatch(r"[A-Za-z0-9_]{1,8}", str(m["short"])):
            raise HarnessError(f"{m['id']}: [module] short must be 1..8 letters, digits or _")
        perms = d.get("permissions", {}).get("list", [])
        # [permissions] optional: used where the radio has them. A model
        # without one does not refuse the module; its hooks are not joined there and ic_has() says 0
        optional = d.get("permissions", {}).get("optional", [])
        if not isinstance(optional, list) or not all(isinstance(x, str) for x in optional):
            raise HarnessError(f"{m['id']}: [permissions] optional must be a list of permissions")
        if set(optional) & NOT_OPTIONAL:
            raise HarnessError(f"{m['id']}: [permissions] optional cannot hold {sorted(set(optional) & NOT_OPTIONAL)}")
        perms = list(perms) + [x for x in optional if x not in perms]
        unknown = set(perms) - KNOWN_PERMISSIONS
        if unknown:
            raise HarnessError(f"{m['id']}: unknown permissions {sorted(unknown)}")
        settings = []
        for s in d.get("settings", []):
            if not KEY_RE.match(s.get("key", "")):
                raise HarnessError(f"{m['id']}: bad setting key {s.get('key')!r}")
            st = Setting(s["key"], s["type"], s.get("default"), s.get("label", ""),
                         s.get("min"), s.get("max"), s.get("choices"), bool(s.get("build_only", False)))
            for lim in (st.min, st.max):
                if lim is not None and (isinstance(lim, bool) or not isinstance(lim, (int, float))):
                    raise HarnessError(f"{m['id']}: setting {st.key}: min and max must be numbers")
            if st.type == "enum" and (not isinstance(st.choices, dict) or not all(
                    re.fullmatch(r"[A-Za-z0-9 _/.+\-]+", str(c)) for c in st.choices)):
                # the names become C string literals (ic_settings_gen.c)
                raise HarnessError(f"{m['id']}: setting {st.key}: choices must be a table whose names are "
                                   "letters, digits, space and _ / . + -")
            st.check(st.default)
            settings.append(st)
        var = d.get("resources", {}).get("variables", "area")
        if var not in ("area", "heap"):
            # "heap": the module's zeroed variables at the top of heap_a, outside the module area (SD
            # builds; split.py build_module)
            raise HarnessError(f"{m['id']}: [resources] variables must be \"area\" or \"heap\", not {var!r}")
        return cls(path, m["id"], m["name"], m["version"], m["license"], m["sdk"],
                   d.get("firmware", {}).get("supports", []), dict(d.get("hooks", {})), perms,
                   d.get("resources", {}), d.get("depends", {}).get("requires", []),
                   d.get("depends", {}).get("conflicts", []), settings, d.get("tests", []),
                   int(m.get("order", 100)), d)

    @property
    def tag(self) -> str:
        """C-safe prefix for this module's symbols."""
        return "m_" + re.sub(r"[^a-z0-9]", "_", self.id)


# The launcher: [launcher] name, entry, order, modes
MODE_BITS = {"LSB": 0, "USB": 1, "CW": 2, "CW-R": 3, "RTTY": 4, "RTTY-R": 5, "AM": 6, "FM": 7, "WFM": 8, "DV": 9, "DD": 10}
MODE_GROUPS = {"SSB": ["LSB", "USB"], "CWALL": ["CW", "CW-R"], "RTTYALL": ["RTTY", "RTTY-R"]}


def launcher_spec(m: "Module") -> dict | None:
    """The module's [launcher] checked: {name, entry, order, modes (bit mask), stop}; None if absent.
    stop: the function called before the module is taken out of RAM (SD builds),
or None."""
    la = m.raw.get("launcher")
    if la is None:
        return None
    name, entry = la.get("name", ""), la.get("entry", "")
    if not isinstance(name, str) or not re.fullmatch(r"[ -~]{1,20}", name) or '"' in name or "\\" in name:
        # it becomes a C string literal in the generated dispatch.c
        raise HarnessError(f"{m.id}: [launcher] name must be 1..20 printable ASCII characters, "
                           "without quotation marks and backslashes")
    if not re.fullmatch(r"[A-Za-z_]\w*", entry):
        raise HarnessError(f"{m.id}: [launcher] entry must name a function")
    stop = la.get("stop")
    if stop is not None and not re.fullmatch(r"[A-Za-z_]\w*", stop):
        raise HarnessError(f"{m.id}: [launcher] stop must name a function")
    mask = 0
    for mode in la.get("modes", ["any"]):
        if mode == "any":
            mask = 0xFFFFFFFF
        elif mode in MODE_GROUPS:
            for x in MODE_GROUPS[mode]:
                mask |= 1 << MODE_BITS[x]
        elif mode in MODE_BITS:
            mask |= 1 << MODE_BITS[mode]
        else:
            raise HarnessError(f"{m.id}: [launcher] mode {mode!r} is not one of {['any', *MODE_BITS, *MODE_GROUPS]}")
    return {"name": name, "entry": entry, "order": int(la.get("order", 100)), "modes": mask, "stop": stop}


def settings_file(m: "Module") -> str:
    """C:\\IC-705\\<NAME>.SET for the module's run-time settings."""
    short = m.raw.get("module", {}).get("short") or re.sub(r"[^A-Za-z0-9]", "", m.id.split(".")[-1])[:8]
    if not re.fullmatch(r"[A-Za-z0-9]{1,8}", short):
        raise HarnessError(f"{m.id}: [module] short must be 1..8 letters or digits")
    return "C:\\IC-705\\" + short.upper() + ".SET"


def _settings_source(m: "Module", values: dict) -> str:
    """The module's own ic_setting_* functions over its generated table (settings.c)."""
    kinds = {"int": "IC__SET_INT", "bool": "IC__SET_BOOL", "enum": "IC__SET_ENUM", "str": "IC__SET_STR"}
    c = ["/* generated by tools/ic705mod/harness.py: the module's run-time settings */",
         "#include <stdint.h>", '#include "ic_settings.h"']
    rows = []
    for i, st in enumerate(m.settings):
        if st.build_only:                            # not changeable at run time
            continue
        v = values.get(st.key, st.default)           # the build's value (the web UI's) is the default
        lo = int(st.min) if st.min is not None else -2147483647
        hi = int(st.max) if st.max is not None else 2147483647
        if st.type == "bool":
            lo, hi, d, ds, ch = 0, 1, (1 if v else 0), "0", "0"
        elif st.type == "enum":
            names = list(st.choices or {})
            c.append(f"static const char *const ic__ch{i}[] = {{ " + ", ".join('"' + n + '"' for n in names) + " };")
            lo, hi, d, ds, ch = 0, len(names) - 1, names.index(v), "0", f"ic__ch{i}"
        elif st.type == "str":
            hi = int(st.max) if st.max is not None else 16
            lo, d, ds, ch = 0, 0, '"' + v + '"', "0"
        else:
            d, ds, ch = int(v), "0", "0"
        n = len(st.choices or {}) if st.type == "enum" else 0
        rows.append(f'    {{ "{st.key}", {kinds[st.type]}, {n}, {lo}, {hi}, {d}, {ds}, {ch} }},')
    n = max(len(rows), 1)
    c.append("static const struct ic__setting_def ic__defs[] = {")
    c += rows or ['    { "", IC__SET_INT, 0, 0, 0, 0, 0, 0 },']
    c.append("};")
    c.append(f"static int32_t ic__ival[{n}];")
    c.append(f"static char ic__sval[{n} * IC__SET_STR_MAX];")
    cpath = settings_file(m).replace(chr(92), chr(92) * 2)     # a C string literal
    c.append(f'static struct ic__settings ic__set = {{ "{cpath}", {len(rows)}, ic__defs, ic__ival, ic__sval, 0 }};')
    c.append("int32_t ic_setting_int(const char *k) { return ic__setting_int(&ic__set, k); }")
    c.append("const char *ic_setting_str(const char *k) { return ic__setting_str(&ic__set, k); }")
    c.append("int ic_setting_set(const char *k, const char *t) { return ic__setting_set(&ic__set, k, t); }")
    c.append("int ic_setting_text(const char *k, char *o, uint32_t n) { return ic__setting_text(&ic__set, k, o, n); }")
    c.append("int ic_settings_load(void) { return ic__settings_load(&ic__set); }")
    c.append("int ic_settings_save(void) { return ic__settings_save(&ic__set); }")
    return "\n".join(c) + "\n"


def check_combination(mods: list[Module], profile: Profile) -> None:
    ids = {m.id: m for m in mods}
    if len(ids) != len(mods):
        raise HarnessError("the same module is selected twice")
    for m in mods:
        bad = set(m.permissions) & FORBIDDEN_PERMISSIONS
        if bad:
            raise HarnessError(f"{m.id}: permission {sorted(bad)} is forbidden in this project "
                               "(changing the transmit frequency range is not built)")
        if not version_ok(SDK_VERSION, m.sdk):
            raise HarnessError(f"{m.id}: needs SDK {m.sdk}, harness has {'.'.join(map(str, SDK_VERSION))}")
        # [module] models (module files of format 4): for every version of
        # the radios named, not for one firmware; the models are checked by split.file_models
        if m.supports and profile.id not in m.supports and not m.raw.get("module", {}).get("models"):
            raise HarnessError(f"{m.id}: does not support firmware {profile.id}")
        for hook in m.hooks:
            if hook not in profile.hooks and hook in m.optional_hooks(profile):
                continue                                 # not on this radio: not joined here
            if hook not in profile.hooks:
                raise HarnessError(f"{m.id}: unknown hook {hook!r} for {profile.id}")
            need = set(profile.hooks[hook].get("permissions", [])) - set(m.permissions)
            if need:
                raise HarnessError(f"{m.id}: hook {hook} needs permissions {sorted(need)}")
        for req in m.requires:
            rid, _, spec = req.partition(" ")
            rid = re.split(r"[<>=]", rid)[0]
            if rid not in ids:
                raise HarnessError(f"{m.id}: requires {rid}")
        for c in m.conflicts:
            if c in ids:
                raise HarnessError(f"{m.id} conflicts with {c}")


# ---- build -----------------------------------------------------------------------

def _run(cmd: list[str]) -> str:
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise HarnessError(f"{Path(cmd[0]).name} failed:\n{r.stderr or r.stdout}")
    return r.stdout


# Thumb-2: about a quarter smaller than ARM code.
# The sites (sites.S) stay ARM: they replace BL instructions in the
# firmware's ARM code, and the linker turns their BL to C into BLX.
CFLAGS = ["-mthumb", "-mcpu=cortex-a9", "-mfloat-abi=soft", "-Os", "-ffreestanding",
          "-fno-builtin", "-nostdlib", "-fno-common", "-ffunction-sections", "-fdata-sections",
          "-fvisibility=hidden", "-Wall", "-Werror"]


_LIB_CACHE: dict[str, set[str]] = {}


def _fpu_lib(name: str, fpu: str = "vfpv3") -> str:
    """Path of a newlib archive for the VFP (softfp) multilib. vfpv3 and vfpv3-d16
    pick the same one (thumb/v7-a+fp/softfp, made for d0-d15)."""
    return _run([B.GCC, "-marm", "-mcpu=cortex-a9", *FPU_BUILDS[fpu], f"-print-file-name={name}"]).strip()


def _libm_functions() -> set[str]:
    if "libm" not in _LIB_CACHE:
        syms = set()
        for line in _run([B.NM, "--defined-only", "-g", _fpu_lib("libm.a")]).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "TW":
                syms.add(parts[2])
        _LIB_CACHE["libm"] = syms
    return _LIB_CACHE["libm"]


# [build] optimize: the optimisation level of the module's third-party sources
# only (its own sources stay -Os). For compute kernels, where -Os costs time:
# AICW's kernel, -Os 4.35 M instructions a frame, -O2 3.54 M.
THIRD_PARTY_OPT = {"Os": "-Os", "O2": "-O2", "O3": "-O3"}


def _third_party_opt(m: Module) -> str:
    o = m.raw.get("build", {}).get("optimize", "Os")
    if o not in THIRD_PARTY_OPT:
        raise HarnessError(f"{m.id}: [build] optimize {o!r} must be one of {sorted(THIRD_PARTY_OPT)}")
    return THIRD_PARTY_OPT[o]


def _third_party_neon(m: Module) -> bool:
    """[build] neon = true: the third-party sources are compiled for NEON
    (-mfpu=neon, Advanced SIMD on the VFPv3). Needs permission "fpu"; the RTOS
    saves FPSCR and d0-d31 per thread (0x200057AC, all 32 when CPACR allows),
    so NEON is for worker threads only, as the VFP (never in "audio.rx")."""
    n = m.raw.get("build", {}).get("neon", False)
    if not isinstance(n, bool):
        raise HarnessError(f"{m.id}: [build] neon must be true or false")
    if n and "fpu" not in m.permissions:
        raise HarnessError(f"{m.id}: [build] neon needs the permission fpu")
    return n


def _third_party(m: Module) -> tuple[list[Path], list[Path], list[Path]]:
    """[build] sources (globs) and include directories, repository-relative,
    only under third_party/; and the sources named in another module's src/
    (one file each, no globs: SHARED_RE)."""
    b = m.raw.get("build", {})
    srcs, incs, shared = [], [], []
    for g in b.get("sources", []):
        if SHARED_RE.match(g) and ".." not in g:
            p = ROOT / g
            if not p.is_file():
                raise HarnessError(f"{m.id}: [build] source {g!r} matches nothing")
            if p.parent.parent.resolve() == m.path.resolve():
                raise HarnessError(f"{m.id}: [build] source {g!r} is in its own src/ already")
            shared.append(p)
            continue
        if not g.startswith(THIRD_PARTY + "/") or ".." in g:
            raise HarnessError(f"{m.id}: [build] source {g!r} must be under {THIRD_PARTY}/ "
                               f"(or be one file of another module's src/: mods/<name>/src/<file>.c)")
        found = sorted(ROOT.glob(g))
        if not found:
            raise HarnessError(f"{m.id}: [build] source {g!r} matches nothing")
        srcs += found
    for i in b.get("include", []):
        if not i.startswith(THIRD_PARTY) or ".." in i:
            raise HarnessError(f"{m.id}: [build] include {i!r} must be under {THIRD_PARTY}/")
        incs.append(ROOT / i)
    return srcs, incs, shared


def _module_object(m: Module, values: dict, out: Path, fpu: str = "vfpv3", extra_allowed: set[str] | None = None,
                   keep_global: set[str] | None = None) -> tuple[Path, dict[str, str]]:
    """Compile one module into a relocatable object whose only global symbols
    are its hook functions, renamed <tag>__<function>. Returns the object and
    {hook name: global symbol}. fpu: the floating-point build (FPU_BUILDS) of a
    module with the permission "fpu"; [build] neon counts with "vfpv3" only."""
    srcs = sorted(p for p in (m.path / "src").glob("*") if p.suffix in (".c", ".S"))
    if not srcs:
        raise HarnessError(f"{m.id}: no sources in src/")
    tp_srcs, tp_incs, shared = _third_party(m)
    flags = list(CFLAGS)
    if "fpu" in m.permissions:
        flags = [f for f in flags if not f.startswith("-mfloat-abi")] + FPU_BUILDS[fpu]
    inc = [a for i in tp_incs for a in ("-I", str(i))]
    d = out / m.tag
    d.mkdir(parents=True, exist_ok=True)
    cfg = d / "ic705_config.h"
    lines = [f"/* generated for {m.id} {m.version} */"]
    for s in m.settings:
        lines.append(f"#define IC_CFG_{s.key.upper()} {s.c_value(values[s.key])}")
    # the module's parts: the file to give ic_part_load and the number of
    # each function its export table holds, for ic_part_fn (1, 2, ... in the order of [[part]] exports)
    for pt in m.raw.get("part", []):
        f = str(pt["file"]).upper()
        lines.append(f'#define IC_PART_{f} "{f}.ICP"')
        for i, fn in enumerate(pt.get("exports", []), 1):
            lines.append(f"#define IC_PART_{f}_{str(fn).upper()} {i}u")
    cfg.write_text("\n".join(lines) + "\n", encoding="ascii")
    objs = []
    if "settings" in m.permissions:
        gen = d / "ic_settings_gen.c"
        gen.write_text(_settings_source(m, values), encoding="ascii")
        o = d / "ic_settings_gen.c.o"
        _run([B.GCC, *flags, "-I", str(SDK / "include"), "-I", str(SDK / "src"), "-c", str(gen), "-o", str(o)])
        objs.append(o)
    for s in srcs:
        o = d / (s.name + ".o")
        _run([B.GCC, *flags, "-I", str(SDK / "include"), *inc, "-include", str(cfg), "-c", str(s), "-o", str(o)])
        objs.append(o)
    for k, s in enumerate(shared):         # another module's sources: compiled as this module's own
        o = d / f"sh{k}_{s.name}.o"
        _run([B.GCC, *flags, "-I", str(SDK / "include"), *inc, "-include", str(cfg), "-c", str(s), "-o", str(o)])
        objs.append(o)
    tp_flags = [_third_party_opt(m) if f == "-Os" else f for f in flags if f not in ("-Wall", "-Werror")]
    if _third_party_neon(m) and fpu == "vfpv3":
        tp_flags = ["-mfpu=neon" if f.startswith("-mfpu=") else f for f in tp_flags]
    for k, s in enumerate(tp_srcs):        # third-party code: its own warnings are not errors
        o = d / f"tp{k}_{s.name}.o"
        _run([B.GCC, *tp_flags, "-w", *inc, "-c", str(s), "-o", str(o)])
        objs.append(o)
    rel = d / "module.o"
    _run([B.GCC.replace("gcc", "ld"), "-r", "-o", str(rel), *map(str, objs)])
    # permissions: every undefined symbol must be an allowed SDK function
    allowed = set(ALWAYS_ALLOWED) | set(extra_allowed or ())    # a library's functions (split.py)
    for p in m.permissions:
        allowed |= PERMISSION_FUNCTIONS.get(p, set())
    if "fpu" in m.permissions:
        allowed |= _libm_functions()
    undefined = set()
    for line in _run([B.NM, "-u", str(rel)]).splitlines():
        sym = line.split()[-1]
        if not (sym in allowed or sym.startswith(ALWAYS_ALLOWED_PREFIX)):
            undefined.add(sym)
    if undefined and "raw" not in m.permissions:
        raise HarnessError(f"{m.id}: uses {sorted(undefined)}, which its permissions {m.permissions} do not allow")
    defined = {line.split()[-1] for line in _run([B.NM, "--defined-only", "-g", str(rel)]).splitlines()}
    exports = {}
    args = [B.OBJCOPY]
    entries = dict(m.hooks)
    la = launcher_spec(m)
    if la:
        entries["launcher"] = la["entry"]            # the launcher's entry, exported like a hook
        if la["stop"]:
            entries["launcher.stop"] = la["stop"]    # called before the module is taken out (SD builds)
    for hook, fn in entries.items():
        if fn not in defined:
            raise HarnessError(f"{m.id}: {hook} names {fn}, which is not defined")
        exports[hook] = f"{m.tag}__{fn}"
        if f"--redefine-sym={fn}={m.tag}__{fn}" not in args:
            args += [f"--redefine-sym={fn}={m.tag}__{fn}"]
    final = d / "module_final.o"
    keep = sorted(set(exports.values()) | set(keep_global or ()))   # a library's own exports stay global
    _run(args + [str(rel), str(d / "renamed.o")])
    # Every other symbol becomes local. The names go on the command line, not in a file
    # (--keep-global-symbols=FILE): objcopy 2.44 of the Arm GNU Toolchain 14.3 on Windows
    # now and then ignored the file when its lines ended in CR LF (as write_text made
    # them), depending on the lengths of the command line and the environment, and
    # copied the object as it was, without any message (measured: 2 of 1160
    # combinations; none with LF, none with the names as options).
    _run([B.OBJCOPY, *([f"--keep-global-symbol={s}" for s in keep] or ["--wildcard", "--localize-symbol=*"]),
          str(d / "renamed.o"), str(final)])
    left = {line.split()[-1] for line in _run([B.NM, "--defined-only", "-g", str(final)]).splitlines()} - set(keep)
    if left:                                         # never link a module whose own names are still global
        raise HarnessError(f"{m.id}: objcopy left {sorted(left)[:5]} global (toolchain fault); build again")
    return final, exports


VFP_RE = re.compile(r"\t(v[a-z0-9]+)[.\s]", re.I)

# The --fpu vfpv3-d16 check: no register d16-d31
# (q8-q15) and no NEON instruction in what was linked.
_HIGH_REG = re.compile(r"\b(?:d(1[6-9]|2[0-9]|3[01])|q([89]|1[0-5]))\b")
_Q_REG = re.compile(r"\bq\d+\b")
_D_REG = re.compile(r"\bd\d+\b")
_S_REG = re.compile(r"\bs\d+\b")
_CORE_REG = re.compile(r"\b(?:r\d+|sl|fp|ip|sp|lr|pc|APSR_nzcv)\b")
_VFP_D_FORMS = {"vldr", "vstr", "vldm", "vldmia", "vldmdb", "vstm", "vstmia", "vstmdb", "vpush", "vpop",
                "vmrs", "vmsr"}
_CONDS = {"eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al"}


def is_neon(mnemonic: str, operands: str) -> bool:
    """An Advanced SIMD (NEON) instruction, from objdump's text (unified syntax).
    VFP instructions use s registers, or d registers with .f64, or are the VFP
    loads and stores, or move 32 bits between a core register and a d register."""
    mnemonic = mnemonic.lower()
    base, *types = mnemonic.split(".")
    if base[-2:] in _CONDS and base[:-2] in _VFP_D_FORMS | {"vmov"}:
        base = base[:-2]                    # conditional (in an IT block): vmovle, vldrgt, ...
    if _Q_REG.search(operands) or re.fullmatch(r"v(ld|st)[1-4]", base):
        return True
    if not _D_REG.search(operands):
        return False
    if _S_REG.search(operands) or base in _VFP_D_FORMS:
        return False
    if base == "vmov" and _CORE_REG.search(operands):
        return any(t in ("8", "16", "s8", "s16", "u8", "u16") for t in types)
    return not (types and all(t == "f64" for t in types))


def fpu_d16_findings(elf: Path) -> tuple[int, list[str]]:
    """Disassemble an ELF (or object); returns (VFP/NEON instructions seen, the ones
    that use d16-d31 or are NEON, as "address: text")."""
    text = _run([B.GCC.replace("gcc", "objdump"), "-d", str(elf)])
    seen, bad = 0, []
    for line in text.splitlines():
        parts = line.split("\t")
        if len(parts) < 3 or not parts[0].strip().endswith(":"):
            continue
        mnem = parts[2].strip()
        if not mnem.lower().startswith("v"):
            continue
        ops = re.split(r"\s[;@]", parts[3])[0] if len(parts) > 3 else ""
        seen += 1
        if _HIGH_REG.search(ops) or is_neon(mnem, ops):
            bad.append(f"{parts[0].strip()} {mnem} {ops.strip()}")
    return seen, bad


def check_fpu_d16(elf: Path, what: str) -> dict:
    """Refuse an ELF built with --fpu vfpv3-d16 that still uses d16-d31 or NEON."""
    seen, bad = fpu_d16_findings(elf)
    if bad:
        raise HarnessError(f"{what}: built for vfpv3-d16 but uses d16-d31 or NEON in {len(bad)} instruction(s), "
                           f"e.g. {'; '.join(bad[:3])}")
    return {"vfp_instructions": seen, "d16_d31_or_neon": 0}


def _check_irq_handlers(profile: Profile, mods: list[Module], exports: dict, elf: Path) -> None:
    """Handlers of hooks at "irq" sites must not use the VFP: the interrupt
    entry (0x200051C8) does not save its registers."""
    for m in mods:
        for hook, sym in exports[m.id].items():
            if hook not in profile.hooks:                  # the launcher's entry: called from ui.tick
                continue
            sites = profile.hooks[hook]["site"]
            if all(profile.sites[x].get("context") != "irq" for x in ([sites] if isinstance(sites, str) else sites)):
                continue
            text = _run([B.GCC.replace("gcc", "objdump"), "-d", f"--disassemble={sym}", str(elf)])
            bad = [l.strip() for l in text.splitlines() if VFP_RE.search(l)]
            if bad:
                raise HarnessError(f"{m.id}: {hook} runs in an interrupt and must not use the VFP "
                                   f"(mark it __attribute__((target(\"general-regs-only\")))): {bad[0]}")


def update_guard_on(profile: Profile) -> bool:
    """The profile's [update_guard] is there and not switched off (enabled = false)."""
    ug = profile.data.get("update_guard")
    return bool(ug) and bool(ug.get("enabled", True))


# The custom firmware's version: "CFW <stock>
# <letters>" for a release, "CFW <stock><letters>.<nn>.<4 hex of the stamp>" for
# a test build toward that release. One version for the whole set (the DAT and
# the modules built with it), never one per module. set_cfw() before a build;
# the stamp is then the one the DAT gets (write_outputs).
_CFW: dict = {"rel": None, "stamp": None, "pin_log": False, "keep_loader": False, "loader_setup": None, "fw_update": False}
CFW_REL = re.compile(r"[A-Z]{1,2}(\.[0-9]{2})?")



def set_keep_loader(on: bool) -> None:
    _CFW["keep_loader"] = bool(on)


def loader_keep(profile: Profile) -> dict | None:
    if not _CFW["keep_loader"]:
        return None
    if "loader_keep" not in profile.data:
        raise HarnessError(f"--keep-loader: the profile {profile.id} has no [loader_keep]")
    return profile.data["loader_keep"]


def set_loader_setup(dat: bytes | None) -> None:
    if dat is None:
        _CFW["loader_setup"] = None
        return
    import struct
    from . import sideloader as L
    model, old = L.loader_of(dat)
    new, ld = L.patch(old, model), L.LOADERS[model]
    code = new[L.PAYLOAD_AT:L.STAGE2].rstrip(b"\xff")
    code += b"\xff" * (-len(code) % 4)
    want = bytearray(old)
    want[L.PAYLOAD_AT:L.PAYLOAD_AT + len(code)] = code
    struct.pack_into("<III", want, ld.jump, L.JUMP_NEXT, ld.entry, L.FLASH + L.PAYLOAD_AT)
    if bytes(want) != new:
        raise HarnessError("--loader-setup: the loader's change is not the one core/src/loader_write.c makes")
    _CFW["loader_setup"] = {"model": model, "jump": ld.jump, "code": code, "sha256": ld.sha256}


def loader_setup(profile: Profile) -> dict | None:
    s = _CFW["loader_setup"]
    if not s:
        return None
    if "loader_write" not in profile.data or model_of(profile).id != s["model"]:
        raise HarnessError(f"--loader-setup: the profile {profile.id} has no [loader_write], or the DAT is another radio's")
    if not _CFW["keep_loader"]:
        raise HarnessError("--loader-setup needs --keep-loader: the mod's own update would erase the loader again")
    return {**s, **profile.data["loader_write"]}


def set_fw_update(on: bool) -> None:
    _CFW["fw_update"] = bool(on)


def fw_update(profile: Profile) -> dict | None:
    """The profile's [fw_update] merged with [dat_update] when the build is to have the updater, else None."""
    if not _CFW["fw_update"]:
        return None
    for sec in ("fw_update", "dat_update", "side_switch"):
        if sec not in profile.data:
            raise HarnessError(f"--fw-update: the profile {profile.id} has no [{sec}]")
    if "dir_open" not in profile.data["fs"]:
        raise HarnessError(f"--fw-update: the profile {profile.id} has no [fs] dir_open")
    if "loader_write" in profile.data and not _CFW["loader_setup"]:
        raise HarnessError("--fw-update needs --loader-setup --keep-loader on this radio: without the side switch in the "
                           "loader, a written side that takes no mod could not be left again")
    du = profile.data["dat_update"]
    from .sideloader import TAKES_A_MOD
    if "loader_write" in profile.data and du.get("last_open") != round(100 * float(TAKES_A_MOD[model_of(profile).id])):
        raise HarnessError(f"{profile.id} [dat_update]: last_open is not the loader's (sideloader.py TAKES_A_MOD)")
    if ("region" in du) != (("region_at" in du) + ("region_from_end" in du) == 1):
        raise HarnessError(f"{profile.id} [dat_update]: region needs one of region_at and region_from_end")
    fu = profile.data["fw_update"]
    if bool(fu.get("from_card")) != bool(fu.get("in_module_area") and _CFW["loader_setup"]):
        raise HarnessError(f"{profile.id} [fw_update]: from_card goes with in_module_area and --loader-setup, and they with it")
    return {**fu, "dat_update": profile.data["dat_update"]}


def stock_version(profile: Profile) -> str:
    """'1.40' from the profile id '705-1.40-J'."""
    parts = profile.id.split("-")
    if len(parts) < 2 or not re.fullmatch(r"[0-9]+\.[0-9]+", parts[1]):
        raise HarnessError(f"no stock version in the profile id {profile.id!r}")
    return parts[1]


def set_pin_log(on: bool) -> None:
    """A diagnostic build: log every port pin at start-up (profile [pin_log])."""
    _CFW["pin_log"] = bool(on)


def set_cfw(rel: str | None, stamp: bytes | None = None) -> None:
    """rel: 'A' (a release) or 'A.24' (test 24 toward A); None: a build without
    a version (shown as 'dev'). A new stamp is made when none is given."""
    if rel is not None and not CFW_REL.fullmatch(rel):
        raise HarnessError(f"--cfw {rel!r}: expected letters (A..ZZ), or letters and two digits (A.24)")
    _CFW["rel"] = rel
    _CFW["stamp"] = stamp if stamp is not None else B.new_stamp()


def cfw_version(profile: Profile) -> str:
    rel, stamp = _CFW["rel"], _CFW["stamp"]
    base = f"CFW {stock_version(profile)}"
    if rel is None:
        return f"{base} dev" + (f".{stamp[8:10].hex()}" if stamp else "")
    if "." in rel:
        return f"{base}{rel}.{stamp[8:10].hex()}"
    return f"{base}{rel}"


def cfw_boot_text(profile: Profile) -> str:
    """The start-up screen's text: the version without "CFW " and the stamp's 4 hex digits,
    cut to the screen's limit ("1.40A", "1.40A.25", "1.40 dev")."""
    rel = _CFW["rel"]
    text = f"{stock_version(profile)}{rel}" if rel else f"{stock_version(profile)} dev"
    return text[:profile.data["version_display"]["boot_max"]]


VERSION_SYMS = ("ic__cfw_boot", "ic__cfw_info")


def version_display_patch(profile: Profile, program: bytes, image: bytearray, base: int, syms: dict) -> list[str]:
    """Points the start-up screen and the Version screen's Main CPU value at the resident
    part's version strings. The profile holds only the addresses; the program is the one the profile
    was made for (detect_profile: its SHA-256), so the words there are the ones expected."""
    vd = profile.data.get("version_display")
    if not vd:
        return []
    if missing := [k for k in VERSION_SYMS if k not in syms]:
        raise HarnessError(f"version_display: the resident part has no {', '.join(missing)}")
    if hashlib.sha256(program).hexdigest() != profile.data["firmware"]["program_sha256"]:
        raise HarnessError("version_display: the program is not the one this profile was made for")
    def stock(at):
        if not isinstance(at, int) or not 0 <= at - base <= len(program) - 4:
            raise HarnessError(f"version_display: {at!r} is not an address in the program")
        return at
    info = syms["ic__cfw_info"] + 4                      # data symbols: no Thumb bit to clear
    n = len(cfw_version(profile)) - 4
    if not 0 < n < 256:
        raise HarnessError("version_display: the version text is too long")
    words = {
        stock(vd["boot_literal"]): syms["ic__cfw_boot"],
        stock(vd["info_value"]): 0xE3002000 | (info & 0xF000) << 4 | (info & 0xFFF),            # movw r2, #low
        stock(vd["info_spare"]): 0xE3402000 | (info >> 28) << 16 | (info >> 16 & 0xFFF),       # movt r2, #high
        stock(vd["info_len"]): 0xE3A03000 | n,                                                  # mov r3, #n
    }
    for at, w in words.items():
        struct.pack_into("<I", image, at - base, w)
    return [hex(a) for a in words]


def key_map(profile: Profile) -> dict[int, int]:
    """The profile's [key_map]: the radio's key code -> the SDK's (ic705.h IC_KEY_*); empty when the
    radio's codes are the SDK's (the IC-705)."""
    km = {int(k): int(v) for k, v in profile.data.get("key_map", {}).items()}
    if any(not 0 < k < 0x80 or not 0 < v < 0x80 for k, v in km.items()) or len(set(km.values())) != len(km):
        raise HarnessError(f"{profile.id}: [key_map] needs codes 1..127, each SDK code once")
    return km


def side_marker_of(profile: Profile, at: int) -> str:
    """The 16 characters at `at` in the user's program (the side marker the loader compares)."""
    if profile.program is None:
        raise HarnessError("the side marker is read from the user's program: find the profile with detect_profile")
    off = at - B.PROGRAM_BASE
    m = profile.program[off:off + 16]
    if len(m) != 16 or not all(0x20 <= c < 0x7F and c not in b'"\\' for c in m):
        raise HarnessError(f"no side marker at {at:#x} in the program")
    return m.decode("ascii")


def core_defines(profile: Profile) -> list[str]:
    """-D options for core/src/*.c and the SDK runtime from the profile's
    [side_switch] and [rtos], and the custom firmware's version."""
    out = [f'-DIC_CFW_VERSION="{cfw_version(profile)}"']
    # the permissions this radio lacks, for ic_has(): its model's and the profile's
    lacks = sorted(set(model_of(profile).missing) | set(profile.data.get("sdk", {}).get("lacks", [])))
    out.append(f'-DIC_LACKS="{",".join(lacks)}"')
    vd = profile.data.get("version_display")
    if vd:
        out.append(f'-DIC_CFW_BOOT="{cfw_boot_text(profile)}"')
    mem = profile.data.get("memory", {})
    for k in ("heap_a", "heap_b"):
        if k in mem:
            out += [f"-DIC_{k.upper()}_START={mem[k][0]:#x}u", f"-DIC_{k.upper()}_END={mem[k][1]:#x}u"]
    if any(h.get("half_rate") for h in profile.data.get("hooks", {}).values()):
        out.append("-DIC_AUDIO_TX_HALF=1")
    if "voice_tx" in profile.data:
        v = profile.data["voice_tx"]
        out += [f"-DIC_VTX_SEND={v['send']:#x}u", f"-DIC_VTX_STOP={v['stop']:#x}u", f"-DIC_VTX_STATE={v['state']:#x}u",
                f"-DIC_VTX_TABLE={v['table']:#x}u", f"-DIC_VTX_RESCAN={v['rescan']:#x}u",
                f"-DIC_VTX_RESCAN_BUSY={v['rescan_busy']:#x}u"]
    if "fs" in profile.data:
        f = profile.data["fs"]
        out += [f"-DIC_FS_{k.upper()}={f[k]:#x}u" for k in
                ("create", "open", "close", "read", "write", "seek", "delete", "wait", "mode_write", "mode_read", "mode_append", "wait_code")]
        if "dir_open" in f and fw_update(profile):
            out += [f"-DIC_FS_{k.upper()}={f[k]:#x}u" for k in ("dir_open", "dir_read", "dir_close", "dir_make")]
    if "net" in profile.data:
        n = profile.data["net"]
        kind = model_of(profile).need("net")
        if n.get("kind", "wlan") != kind:
            raise HarnessError(f"{profile.id}: [net] is for the {n.get('kind', 'wlan')}, {MODELS_FILE.name} says {kind}")
        if kind == "lan":
            out.append("-DIC_NET_LAN=1")
            items = [k for k in NET_LAN_ITEMS[0] if k not in ("kind", "refuse_own")]
        else:
            items = ["socket", "close", "connect", "send", "recv", "setsockopt", "resolve", "address", "mode", "status"]
        out += [f"-DIC_NET_{k.upper()}={n[k]:#x}u" for k in items]
    if mem.get("heap_b_cached"):
        out.append("-DIC_HEAP_B_CACHED=1")                 # no uncached RAM for it: written back by hand (text.c, overlay.c)
    ch = profile.data.get("code_heap")
    if ch:                                                 # libraries and parts in a block of the firmware's heap (runtime.c)
        out += [f"-DIC_CODE_HEAP={ch['bytes']}u", f"-DIC_CODE_RESERVE={ch['reserve']}u",
                *[f"-DIC_CODE_{k.upper()}={ch[k]:#x}u" for k in ("malloc", "lock", "unlock", "free_list", "ready")],
                f"-DIC_CODE_WHEN_AT={ch['when'][0]:#x}u", f"-DIC_CODE_WHEN={ch['when'][1]}u"]
    heap_a_fw = model_of(profile).data.get("fw_heap_from") == "heap_a" and "fw_heap" not in profile.data
    if heap_a_fw:
        out.append("-DIC_FW_FROM_HEAP_A=1")                # ic_fw_alloc from heap_a (sdk/src/runtime.c)
    if "fw_heap" in profile.data:
        h = profile.data["fw_heap"]
        out += [f"-DIC_FW_MALLOC={h['malloc']:#x}u", f"-DIC_FW_LOCK={h['lock']:#x}u", f"-DIC_FW_UNLOCK={h['unlock']:#x}u",
                f"-DIC_FW_FREE_LIST={h['free_list']:#x}u", f"-DIC_FW_READY={h['ready']:#x}u",
                f"-DIC_FW_CAP={h['cap']}u", f"-DIC_FW_RESERVE={h['reserve']}u"]
        if profile.data.get("overlay", {}).get("color"):
            out.append("-DIC_OVERLAY_COLOR=1")             # the GR3 layer in colour, from the firmware heap
    if "text" in profile.data and ("fw_heap" in profile.data or heap_a_fw):
        out += [f"-DIC_TEXT_{k.upper()}={v:#x}u" for k, v in profile.data["text"].items()]
    bp = profile.data.get("borrow", {}).get("picture")
    if bp:
        out += [f"-DIC_BORROW_PICTURE={bp['base']:#x}u", f"-DIC_BORROW_PICTURE_SIZE={bp['size']}u"]
    if "gps" in profile.data:
        g = profile.data["gps"]
        out += [f"-DIC_GPS_POS={g['pos']:#x}u", f"-DIC_GPS_MODE={g['mode']:#x}u", f"-DIC_GPS_WHEN={g['when']:#x}u"]
        if "valid" in g:                                   # a receiver that can be unplugged or not chosen
            out += [f"-DIC_GPS_VALID_AT={g['valid'][0]:#x}u", f"-DIC_GPS_VALID={g['valid'][1]:#x}u",
                    f"-DIC_GPS_SELECT_AT={g['select'][0]:#x}u", f"-DIC_GPS_SELECT={g['select'][1]}u"]
    if "launcher" in profile.data:
        lc = profile.data["launcher"]
        out += [f"-DIC_LAUNCHER_ROWS={lc['rows']:#x}u", f"-DIC_LAUNCHER_QUICK_ROW={lc['quick'][0]}u",
                f"-DIC_LAUNCHER_QUICK_BIT={lc['quick'][1]}u"]
        if "function_screen" in lc:
            out += [f"-DIC_LAUNCHER_FUNC_SCREEN={lc['function_screen']:#x}u",
                    f"-DIC_LAUNCHER_FUNC_SCREEN_OPEN={lc['function_screen_open']:#x}u",
                    f"-DIC_LAUNCHER_FUNC_PAGE={lc['function_page']:#x}u",
                    f"-DIC_LAUNCHER_FUNC_PAGE_2={lc['function_page_2']:#x}u"]
            if lc["popup"] is not False:                  # false: the profile says that nothing opens over the screen
                out.append(f"-DIC_LAUNCHER_POPUP={lc['popup']:#x}u")
        if "key_pending" in lc:
            out.append(f"-DIC_LAUNCHER_KEY_PENDING={lc['key_pending']:#x}u")
    if "radio" in profile.data:
        out.append(f"-DIC_RADIO_FREQ={profile.data['radio']['freq']:#x}u")
        if "my_position" in profile.data["radio"]:         # the 8 bytes, the choice's byte, its value for "typed in"
            out += [f"-DIC_MY_POS{k}={v:#x}u" for k, v in zip(("", "_SELECT", "_MANUAL"), profile.data["radio"]["my_position"])]
        if "mode" in profile.data["radio"]:
            out.append(f"-DIC_RADIO_MODE={profile.data['radio']['mode']:#x}u")
            mm = profile.data.get("mode_map")
            if mm:                                         # the radio's numbers that are not the SDK's (MODE_BITS)
                rows = ",".join(f"{{{int(k)}u,{v}u}}" for k, v in mm.items())
                out.append(f"-DIC_RADIO_MODE_MAP={rows}")
        if "cw_pitch" in profile.data["radio"]:
            out.append(f"-DIC_RADIO_CW_PITCH={profile.data['radio']['cw_pitch']:#x}u")
        if "tx_state" in profile.data["radio"]:
            out.append(f"-DIC_RADIO_TX_STATE={profile.data['radio']['tx_state']:#x}u")
        if "my_call" in profile.data["radio"]:
            out.append(f"-DIC_RADIO_MY_CALL={profile.data['radio']['my_call']:#x}u")
        if "tx_freq" in profile.data["radio"]:
            out.append(f"-DIC_RADIO_TX_FREQ={profile.data['radio']['tx_freq']:#x}u")
            if "tx_freq_side" in profile.data["radio"]:
                at, bit = profile.data["radio"]["tx_freq_side"]
                out += [f"-DIC_RADIO_TX_FREQ_SIDE={at:#x}u", f"-DIC_RADIO_TX_FREQ_SIDE_BIT={bit}u"]
            if "tx_freq_bad" in profile.data["radio"]:
                out.append(f"-DIC_RADIO_TX_FREQ_BAD={profile.data['radio']['tx_freq_bad']:#x}u")
        if "tx_check" in profile.data["radio"]:
            out.append(f"-DIC_TX_CHECK={profile.data['radio']['tx_check']:#x}u")
    if profile.data.get("tx_refuse"):
        rows = ",".join(f"{{{t['at']:#x}u,{t['mask']:#x}u,{t['value']:#x}u}}" for t in profile.data["tx_refuse"])
        out.append(f"-DIC_TX_REFUSE={rows}")
    if profile.data.get("net", {}).get("refuse_own"):
        out.append("-DIC_NET_REFUSE_OWN=1")
    if "dv" in profile.data:
        d = profile.data["dv"]
        out += [f"-DIC_DV_{k.upper()}={d[k]:#x}u" for k in
                ("put", "free", "clear", "queue", "owner", "owner_take", "usbb_ring", "usbb_read", "auto", "fast", "my",
                 "mode_dv")]
        if "mode" in profile.data.get("radio", {}):
            out.append(f"-DIC_DV_MODE_AT={profile.data['radio']['mode']:#x}u")
    if "power" in profile.data.get("radio", {}):
        # the IC-7300: its switch-off is a sleep; the loader takes the module out then (sdk/src/loader.c)
        out += [f"-DIC_RADIO_POWER={profile.data['radio']['power']:#x}u",
                f"-DIC_RADIO_POWER_OFF={profile.data['radio']['power_off']}u"]
    if "activity" in profile.data.get("ui", {}):
        out.append(f"-DIC_UI_ACTIVITY={profile.data['ui']['activity']:#x}u")   # sdk/src/runtime.c ic__activity
    ms = profile.data.get("side_switch", {}).get("ms_counter") or profile.data.get("radio", {}).get("ms_counter")
    if ms:
        out.append(f"-DIC_MS_COUNTER={ms:#x}u")           # the radio's 1 kHz millisecond counter (sdk/src/tx.c)
    if "cw_keyer" in profile.data:
        c = profile.data["cw_keyer"]
        need = ("state", "ring", "start", "stop_fifo", "stop_memory", "breakin", "vfo_table", "mode_kind")
        missing = [k for k in need if k not in c]
        if missing:
            raise HarnessError(f"[cw_keyer] lacks {', '.join(missing)}")
        # wpm and vfo_select are optional: the IC-7300 has no WPM function (the SDK divides 2400 by
        # the dot) and one VFO entry for the current VFO (sdk/src/runtime.c ic__cw_ready)
        out += [f"-DIC_CW_{k.upper()}={c[k]:#x}u" for k in (*need, "wpm", "vfo_select") if k in c]
    if "ui" in profile.data:
        u = profile.data["ui"]
        if "two_bands" in u:                               # [address, mask]: any of the bits = two bands shown
            at, mask = u["two_bands"]
            out += [f"-DIC_UI_TWO_BANDS_AT={at:#x}u", f"-DIC_UI_TWO_BANDS_MASK={mask:#x}u"]
        if "mode_list" in u:
            out += [f"-DIC_UI_MODE_LIST={u['mode_list']:#x}u", f"-DIC_UI_MODE_LIST_OPEN={u['mode_list_open']:#x}u"]
    if "preset" in profile.data:
        p = profile.data["preset"]
        out += [f"-DIC_PRESET_SELECT={p['select']:#x}u", f"-DIC_PRESET_LOAD={p['load']:#x}u",
                f"-DIC_PRESET_ACTIVE={p['active']:#x}u", f"-DIC_PRESET_UNLOAD={p['unload']:#x}u",
                f"-DIC_PRESET_LIST={p['list']:#x}u"]
    if "capture" in profile.data:
        out.append(f"-DIC_CAPTURE_BUF={profile.data['capture']['buffer']:#x}u")
    if "tune" in profile.data:
        t = profile.data["tune"]
        out += [f"-DIC_TUNE_DATA={t['data']:#x}u", f"-DIC_TUNE_SET_FREQ={t['set_freq']:#x}u",
                f"-DIC_TUNE_SET_MODE={t['set_mode']:#x}u"]
        if "refuse" in t:
            at, mask, value = t["refuse"]
            out += [f"-DIC_TUNE_REFUSE_AT={at:#x}u", f"-DIC_TUNE_REFUSE_MASK={mask:#x}u", f"-DIC_TUNE_REFUSE_VALUE={value:#x}u"]
    if "touch" in profile.data:
        t = profile.data["touch"]
        out += [f"-DIC_TOUCH_BLOCK={t['block']:#x}u", f"-DIC_TOUCH_STATE={t['state']:#x}u"]
    if "dial" in profile.data:
        d = profile.data["dial"]
        out += [f"-DIC_DIAL_{k.upper()}_AT={d[k]:#x}u" for k in
                ("main", "pbt", "af", "multi", "seen_main", "seen_pbt", "seen_af", "seen_multi") if k in d]
    if "front" in profile.data:                            # the IC-7300's front unit table (runtime.c)
        out.append(f"-DIC_FRONT_TABLE={profile.data['front']['table']:#x}u")
    if "buffer" in profile.data.get("overlay", {}):        # the colour layer at a fixed place (overlay.c)
        out += [f"-DIC_OVERLAY_BUFFER={profile.data['overlay']['buffer']:#x}u", "-DIC_OVERLAY_COLOR=1"]
    root = profile.data.get("sdk", {}).get("sd_root")
    if root:                                               # the radio's folder on the card (runtime.c, loader.c)
        if not re.fullmatch(r"C:\\[A-Z0-9-]{1,8}\\", root):
            raise HarnessError(f"[sdk] sd_root {root!r} must be C:\\<folder>\\")
        out.append('-DIC_SD_ROOT="' + root.replace("\\", "\\\\") + '"')
        out.append(f"-DIC_SD_ROOT_LEN={len(root)}u")
    km = key_map(profile)
    if km:                                                 # the radio's own key codes (dispatch, launcher.c)
        inv = {v: k for k, v in km.items()}
        if 0x08 in inv:
            out.append(f"-DIC_LAUNCHER_QUICK_CODE={inv[0x08]}u")
        if "pending" in profile.data.get("keys", {}):
            out.append(f"-DIC_KEY_PENDING={profile.data['keys']['pending']:#x}u")
    if "clock" in profile.data:
        out.append(f"-DIC_CLOCK_BASE={profile.data['clock']['base']:#x}u")
        order = profile.data["clock"].get("order", "smh")
        if order not in ("smh", "ymd"):
            raise HarnessError("[clock] order: 'smh' (second, minute, hour, ...; the default) or 'ymd' (year - 2000, "
                               "month, day, weekday, hour, minute, second)")
        if order == "ymd":
            out.append("-DIC_CLOCK_YMD=1")       # year - 2000, month, day, weekday, hour, minute, second
    rt = profile.data.get("rtos")
    if rt:
        out += [f"-DIC_RTOS_THREAD_CREATE={rt['thread_create'] | 1:#x}u", f"-DIC_RTOS_DELAY={rt['delay'] | 1:#x}u",
                f"-DIC_RTOS_WORKER_PRIORITY={rt['worker_priority']:#x}u"]
    rx = profile.data.get("rtos_extend")
    if rx:                                                 # the IC-7300's widened RTOS (runtime.c, split.py)
        out += [f"-DIC_RTOS_TASK_CREATE={rx['task_create'] | 1:#x}u", f"-DIC_RTOS_STACKS_START={rx['stacks'][0]:#x}u",
                f"-DIC_RTOS_STACKS_END={rx['stacks'][1]:#x}u"]
    pl = profile.data.get("pin_log")
    if _CFW["pin_log"]:
        if not pl or "side_switch" not in profile.data:
            raise HarnessError("--pin-log needs the profile's [pin_log] and [side_switch]")
        out += ["-DIC_PIN_LOG=1", f"-DIC_PIN_LOG_WATCH={pl['watch']:#x}u", f"-DIC_PIN_LOG_MS={pl['span_ms']}u"]
    lk = loader_keep(profile)
    if lk:
        out += [f"-DIC_LK_JUMP={lk['jump']:#x}u", f"-DIC_LK_ORIGINAL={profile.data['sites'][lk['site']]['original']:#x}u"]
    lw = loader_setup(profile)
    if lw:
        out += ["-DIC_LOADER_SETUP=1", f"-DIC_LW_JUMP={lw['jump']:#x}u", *[f"-DIC_LW_{k.upper()}={lw[k]:#x}u" for k in ("enter", "program", "leave")]]
    fu = fw_update(profile)
    if fu:
        du = fu["dat_update"]
        out += ["-DIC_FW_UPDATE=1",
                *[f"-DIC_FU_{k.upper()}={fu[k]:#x}u" for k in ("side_a", "side_b", "side_cap", "fonts", "enter",
                                                               "program", "leave", "erase", "restart", "display_kick",
                                                               "save_take", "save_give", "save_space", "save_start", "save_poll", "save_gather",
                                                               "save_bytes")],
                f'-DIC_FU_SAVE_EXT="{fu["save_ext"]}"',
                *([f"-DIC_FU_FONTS_FLASH={fu['fonts_flash']:#x}u"] if "fonts_flash" in fu else []),
                f'-DIC_FU_FOLDER="{profile.data["sdk"].get("sd_root", "C:/IC-705/")[3:-1]}"', f"-DIC_DU_MAGIC={du['magic']:#x}u",
                "-DIC_DU_OTHER_MAGICS={" + ",".join(f"{m:#x}u" for m in du["other_magics"]) + "}",
                f"-DIC_DU_PROG_HEAD={du['prog_head']}",
                *([f"-DIC_DU_REGION={ord(du['region'])}"] if "region" in du else []),
                *[f"-DIC_DU_{k.upper()}={du[k]}" for k in ("region_at", "region_from_end", "last_open") if k in du],
                f"-DIC_DU_HDR={du['hdr']:#x}", f"-DIC_DU_MAIN_LEN={du['main_len']:#x}"]
        if fu.get("in_module_area"):
            out += ["-DIC_FU_IN_AREA=1"]
        if fu.get("from_card"):
            out += ["-DIC_FU_FROM_CARD=1"]
        if fu.get("few_kanji"):
            out += ["-DIC_FU_FEW_KANJI=1"]
        if "ch1_erase" in fu:                    # the DV DSP/FPGA part on the second flash (IC-9700)
            out += ["-DIC_FU_HAS_PART=1",
                    f"-DIC_FU_CH1_ERASE={fu['ch1_erase']:#x}u", f"-DIC_FU_CH1_PROGRAM={fu['ch1_program']:#x}u",
                    *[f"-DIC_DU_{k.upper()}={du[k]:#x}" for k in ("part_len", "part_size", "sub0", "sub1")]]
    ss = profile.data.get("side_switch")
    if not ss:
        return out
    # the mark: where the firmware keeps it. No text of the firmware is held here: the IC-705's 16
    # characters are copied from the user's own program at build time (marker_in_program); the IC-7300's
    # resident part reads its loader's own version mark in the flash (marker_at)
    if ("marker_in_program" in ss) == ("marker_at" in ss):
        raise HarnessError("side_switch: give marker_in_program or marker_at (one of them)")
    if "marker_in_program" in ss:
        mark = [f'-DIC_SS_MARKER="{side_marker_of(profile, ss["marker_in_program"])}"']
    else:
        mark = [f"-DIC_SS_MARKER_AT={ss['marker_at']:#x}u"]
    if not 0 < ss["hold_ms"] < ss["max_ms"]:
        raise HarnessError("side_switch: hold_ms must be below max_ms")
    if "done_flag" in ss:
        mark.append(f"-DIC_SS_DONE_FLAG={ss['done_flag']:#x}u")
    if "rearm_gap_ms" in ss:
        if not ss["rearm_gap_ms"] > 0:
            raise HarnessError("side_switch: rearm_gap_ms must be above 0")
        mark.append(f"-DIC_SS_REARM_MS={ss['rearm_gap_ms']}u")
    return out + [f"-DIC_SS_POWER_AT={ss['power_port']:#x}u", f"-DIC_SS_POWER_BIT={ss['power_bit']}u",
            f"-DIC_SS_MS_AT={ss['ms_counter']:#x}u",
            f"-DIC_SS_HOLD_MS={ss['hold_ms']}u", f"-DIC_SS_MAX_MS={ss['max_ms']}u",
            f"-DIC_SS_SIDE_FLAG={ss['side_flag']:#x}u", f"-DIC_SS_WRITE_MARKER={ss['write_marker']:#x}u",
            *mark]


# The resident part's zeroed variables outside the loaded image (split.py, SD builds):
# the stage-2 loader does not clear that RAM, so the first entry into the
# resident part, whichever site it is (a key scan, a receive-audio interrupt, ...), clears it
# first (sdk/src/runtime.c ic__bss_zero; interrupts held off meanwhile). A load and a compare
# on every later entry.
_BSS_GUARD = ["    ldr r12, =ic__bss_ready", "    ldr r12, [r12]", "    cmp r12, #0", "    bne 1f",
              "    push {r0-r3, r12, lr}", "    bl ic__bss_zero", "    pop {r0-r3, r12, lr}", "1:"]


def _dispatch_source(profile: Profile, mods: list[Module], exports: dict, sd_launcher: bool = False,
                     far_bss: bool = False) -> str:
    """Assembly wrappers (one per used site) and C dispatchers (one per hook).
    sd_launcher: the SD loader's resident part (split.py): the launcher's handlers
    always, its table made at run time from the card."""
    asm = ["@ generated by tools/ic705mod/harness.py", ".syntax unified", ".arm",
           '.section .text.ic_sites, "ax"']
    c = ["/* generated by tools/ic705mod/harness.py */", "#include <stdint.h>",
         "extern volatile uint32_t ic__ticks;", radio_info_source(profile)]
    # where ic_touch_inject may press (the profile's [[touch_targets]]):
    # x0, y0, x1, y1, the 16-bit word to look at, the value it must hold
    tt = profile.data.get("touch_targets", [])
    c.append("const uint32_t ic__touch_targets[] = {" +
             ", ".join(f"{t['rect'][0]}u, {t['rect'][1]}u, {t['rect'][2]}u, {t['rect'][3]}u, "
                       f"{t['when_at']:#x}u, {t['when_value']:#x}u" for t in tt) + ("" if tt else "0") + "};")
    c.append(f"const uint32_t ic__touch_target_count = {len(tt)}u;")
    # the launcher (sdk/src/launcher.c): its table, and its own handlers ahead of the modules'
    launch = sorted(((launcher_spec(m)["order"], m.id, launcher_spec(m), exports[m.id]["launcher"])
                     for m in mods if "launcher" in exports.get(m.id, {})), key=lambda x: (x[0], x[1]))
    if launch or sd_launcher:
        c.append('#include "ic_settings.h"')
        if launch:                                   # SD: the loader's table instead (loader.c)
            for _, _, _, sym in launch:
                c.append(f"void {sym}(void);")
            c.append("const struct ic__launch ic__launch_table[] = {")
            for _, _, la, sym in launch:
                c.append(f'    {{ "{la["name"]}", {la["modes"]:#x}u, {sym} }},')
            c.append("};")
            c.append(f"const uint32_t ic__launch_count = {len(launch)}u;")

        class _Core:
            id, order = "sdk.launcher", -1
        mods = [_Core(), *mods]
        exports = {**exports, "sdk.launcher": {"ui.tick": "ic__launcher_tick", "key.filter": "ic__launcher_key",
                                               "touch.event": "ic__launcher_touch"}}
        if "screen.capture" in profile.hooks:
            exports["sdk.launcher"]["screen.capture"] = "ic__ov_capture"   # the overlay into the capture
        if "display.flip" in profile.hooks:
            # the text queued by ic_text (it draws first, sdk/src/text.c), and the button on FUNCTION
            # page 2 where the profile has that page (the IC-705). Hooked only with the button before:
            # on the IC-7300 the queued text was never drawn (2026-12-21)
            exports["sdk.launcher"]["display.flip"] = "ic__launcher_flip"
    elif "display.flip" in profile.hooks and (update_guard_on(profile) or
                                              any("ui.draw" in getattr(m, "permissions", ["ui.draw"]) for m in mods)):
        # no launcher: the SDK still draws the text queued by ic_text (sdk/src/text.c) in the display
        # task and asks for frames while text waits; the launcher's handlers do this when it is there
        class _Text:
            id, order = "sdk.text", -1
        mods = [_Text(), *mods]
        exports = {**exports, "sdk.text": {"ui.tick": "ic__text_tick", "display.flip": "ic__text_flip_hook"}}
        if "screen.capture" in profile.hooks:
            exports["sdk.text"]["screen.capture"] = "ic__ov_capture"
    used_sites: dict[str, dict] = {}
    for hook, spec in profile.hooks.items():
        handlers = [(m.order, m.id, exports[m.id][hook]) for m in mods if hook in exports[m.id]]
        if not handlers and hook != "ui.tick" and not spec.get("always"):
            continue
        handlers.sort()
        # a hook may list several sites ("guard": every place that must be held back)
        for site in ([spec["site"]] if isinstance(spec["site"], str) else spec["site"]):
            used_sites.setdefault(site, {})[spec["kind"]] = (hook, spec)
        cname = "ic__dispatch_" + hook.replace(".", "_")
        for _, _, sym in handlers:
            proto = "void %s(void);" if spec["kind"] in ("before", "after", "after_args4") else "void %s(uint32_t);"
            if spec["kind"] in ("before_r0", "before_r2", "after_r1", "before_buffer"):
                proto = "void %s(void *);"           # const int16_t * or int16_t *: see the hook's signature
            if spec["kind"] == "before_r0_r1":
                proto = "void %s(void *, uint32_t);"  # e.g. const char *bytes, uint32_t n: see the hook's signature
            if spec["kind"] == "filter_result":
                proto = "uint32_t %s(uint32_t);"
            if spec["kind"] == "guard":
                proto = "uint32_t %s(void);"
            if spec["kind"] == "after_r0_r1":
                proto = "void %s(void);"
            c.append(proto % sym)
        km = key_map(profile) if spec["kind"] in ("filter_result", "after_result") and hook.startswith("key.") else {}
        if km and "ic__key_in_map" not in "".join(c):
            # the radio's own key codes <-> the SDK's (profile [key_map]; a code not listed: 0x80 + it)
            kin = [0] + [km.get(k, 0x80 | k) for k in range(1, 128)]
            kout = [0] * 256
            for k in range(1, 128):
                kout[kin[k]] = k
            c.append("const uint8_t ic__key_in_map[128] = {" + ", ".join(map(str, kin)) + "};")
            c.append("const uint8_t ic__key_out_map[256] = {" + ", ".join(map(str, kout)) + "};")
        if km:
            # the dispatcher below works in the SDK's codes; this one takes and gives the radio's
            real = cname
            cname = cname + "_sdk"
            if spec["kind"] == "filter_result":
                clear = ("    if (raw && !v) *(volatile uint8_t *)IC_KEY_PENDING = 0;   /* kept back: not handed on later */\n"
                         if "pending" in profile.data.get("keys", {}) else "")
                c.append(f"uint32_t {cname}(uint32_t r);\nuint32_t {real}(uint32_t raw)\n{{\n"
                         "    uint32_t r = raw < 128u ? ic__key_in_map[raw] : 0;\n"
                         f"    uint32_t v = {cname}(r);\n" + clear +
                         "    return v == r ? raw : ic__key_out_map[v & 0xFFu];\n}")
            else:
                c.append(f"void {cname}(uint32_t r);\nvoid {real}(uint32_t raw)\n{{\n"
                         f"    {cname}(raw < 128u ? ic__key_in_map[raw] : 0);\n}}")
        if spec["kind"] == "before":
            body = [f"    {s}();" for _, _, s in handlers]
            pre_call = spec.get("before_call")
            if pre_call:
                # the hook's own core function first, every time (the IC-7300's dials: the steps are
                # used before the firmware's dial handlers see them, sdk/src/runtime.c ic__dial_hide)
                c.append(f"void {pre_call}(void);")
                body = [f"    {pre_call}();"] + body
            if hook == "ui.tick":
                # the colour table of the overlay layer follows its changes frame by frame (sdk/src/overlay.c)
                c.append("void ic__ov_tick(void) __attribute__((weak));")
                pre = ["    ic__ticks++;", "    if (ic__ov_tick) ic__ov_tick();"]
                if "side_switch" in profile.data:
                    c.append("int ic__core_tick(uint32_t ticks);")
                    pre.append("    if (ic__core_tick(ic__ticks)) return;   /* side switched: modules stay off */")
                # the SDK's transmit requests (sdk/src/tx.c) ahead of the modules
                c.append("void ic__tx_tick(void) __attribute__((weak));")
                pre.append("    if (ic__tx_tick) ic__tx_tick();")
                body = pre + body
            c.append(f"void {cname}(void)\n{{\n" + "\n".join(body) + "\n}")
        elif spec["kind"] == "filter_result":
            # handlers may replace the result, but it only takes effect while a
            # module holds the input (ic_input_grab); EXIT twice always releases
            # while the firmware's screen saver has the display closed, the key goes to the
            # firmware alone (it wakes the radio) and the modules do not see it (sdk/src/runtime.c)
            c.append("extern volatile uint32_t ic__input_grab;\nuint32_t ic__grab_guard(uint32_t r);\nint ic__screen_asleep(void);")
            # a module may pass the key on or drop it (0), never put another key in its place:
            # what else it returns is put back (sdk/src/runtime.c ic__key_keep)
            c.append("uint32_t ic__key_keep(uint32_t in, uint32_t out);")
            c.append(f"uint32_t {cname}(uint32_t r)\n{{\n    if (ic__screen_asleep()) {{ ic__grab_guard(r); return r; }}\n    uint32_t n = r;\n" +
                     "\n".join(f"    n = {s}(n);" if mid.startswith("sdk.") else f"    n = ic__key_keep(n, {s}(n));"
                                for _, mid, s in handlers) +
                     "\n    if (ic__grab_guard(r)) return r;\n    return ic__input_grab ? n : r;\n}")
        elif spec["kind"] == "guard":
            # any handler answering non-zero holds the original call back
            c.append(f"uint32_t {cname}(void)\n{{\n    uint32_t hold = 0;\n" +
                     "\n".join(f"    hold |= {s}();" for _, _, s in handlers) + "\n    return hold;\n}")
        elif spec["kind"] == "after_args4":
            c.append(f"void {cname}(void)\n{{\n" + "\n".join(f"    {s}();" for _, _, s in handlers) + "\n}")
        elif spec["kind"] == "after":
            # the original runs first; then the handlers, then the hook's own
            # core function (e.g. hiding a grabbed touch from the firmware)
            post = spec.get("after_call")
            if post:
                c.append(f"void {post}(void);")
            body = [f"    {s}();" for _, _, s in handlers] + ([f"    {post}();"] if post else [])
            if post:
                # the touch that wakes the radio from its screen saver is the firmware's alone
                c.append("int ic__touch_skip(void);")
                body = [f"    if (ic__touch_skip()) {{ {post}(); return; }}"] + body
            c.append(f"void {cname}(void)\n{{\n" + "\n".join(body) + "\n}")
        elif spec["kind"] in ("before_r0", "before_r2", "after_r1"):
            body = [f"    {s}((void *)r);" for _, _, s in handlers]
            pick = spec.get("pick")
            if pick:
                # the handlers get `count` 16-bit samples, every `step`th of the original's (the IC-9700's
                # receive audio: MAIN and SUB in turn); the original's buffer is only read
                n, step = int(pick["count"]), int(pick["step"])
                body = [f"    static int16_t ours[{n}];",
                        f"    for (int i = 0; i < {n}; i++) ours[i] = ((const int16_t *)r)[{step} * i];",
                        "    r = (uint32_t)ours;"] + body
            if spec.get("half_rate"):
                # the firmware's block has twice the samples (audio.tx on the IC-9700: 16 kHz): the handlers
                # get every other one and what they change is brought to its rate (sdk/src/tx.c)
                n = AUDIO_TX_BLOCK
                c.append("void ic__tx_up2(int16_t *fw, const int16_t *x);")
                body = [f"    int16_t half[{n}], *fw = (int16_t *)r;",
                        f"    for (int i = 0; i < {n}; i++) half[i] = fw[2 * i];",
                        "    r = (uint32_t)half;"] + body + ["    ic__tx_up2(fw, half);"]
            when = spec.get("only_when")
            if when:
                # e.g. audio.tx only while the SDK's own transmit request is on the air (sdk/src/tx.c)
                c.append(f"int {when}(void);")
                body = [f"    if (!{when}()) return;"] + body
            w = spec.get("writable")
            if w:
                # a buffer the handlers may change only at the listed bytes, to the listed values
                # (preset.record: DATA alone); the rest is put back
                n = int(w["bytes"])
                c.append("void ic_log_u32(const char *s, uint32_t v);")
                keep = [f"    uint8_t keep[{n}];", "    uint8_t *b = (uint8_t *)r;",
                        "    if (!b) return;", f"    for (int i = 0; i < {n}; i++) keep[i] = b[i];"]
                chk = [f"    uint32_t bad = 0;", f"    for (int i = 0; i < {n}; i++) {{"]
                allow = {int(k): [int(v) for v in vals] for k, vals in w["allow"].items()}
                conds = "".join(f" && !(i == {k} && ({' || '.join(f'b[i] == {v}' for v in vals)}))"
                                for k, vals in allow.items())
                chk += [f"        if (b[i] != keep[i]{conds}) {{ b[i] = keep[i]; bad++; }}", "    }",
                        f'    if (bad) ic_log_u32("sdk.{hook}_refused", bad);']
                body = keep + body + chk
            c.append(f"void {cname}(uint32_t r)\n{{\n" + "\n".join(body) + "\n}")
        elif spec["kind"] == "before_buffer":
            # before the original, the handlers get a pointer to a word holding a fixed address (the
            # IC-7300's display.flip: the frame the radio is about to show is always at one place); the
            # original call's arguments are not looked at
            c.append(f"static const uint32_t {cname}_buf = {int(spec['buffer']):#x}u;")
            c.append(f"void {cname}(void)\n{{\n" + "\n".join(f"    {s}((void *)&{cname}_buf);" for _, _, s in handlers) + "\n}")
        elif spec["kind"] == "after_r0_r1":
            # the original first; the handlers; then the hook's core function with the original call's
            # first two arguments (the IC-7300's touch reading: where it put x and y)
            post = spec["after_call"]
            c.append(f"void {post}(uint32_t, uint32_t);\nint ic__touch_skip(void);")
            c.append(f"void {cname}(uint32_t a, uint32_t b)\n{{\n    if (ic__touch_skip()) {{ {post}(a, b); return; }}\n" +
                     "".join(f"    {s}();\n" for _, _, s in handlers) + f"    {post}(a, b);\n}}")
        elif spec["kind"] == "before_r0_r1":
            # judge_r2: only what the firmware's own judgement, asked with the original's third argument,
            # answers 1 to (dv.slowdata on the IC-9700: not SUB's bytes while both bands are in DV)
            judge = f"    if (((uint32_t (*)(uint32_t)){spec['judge_r2']:#x}u)(a2) != 1u) return;\n" if "judge_r2" in spec else ""
            c.append(f"void {cname}(uint32_t r, uint32_t n{', uint32_t a2' if judge else ''})\n{{\n{judge}" +
                     "\n".join(f"    {s}((void *)r, n);" for _, _, s in handlers) + "\n}")
        else:
            cond = "    if (!r) return;\n" if spec.get("only_nonzero") else ""
            c.append(f"void {cname}(uint32_t r)\n{{\n{cond}" + "\n".join(f"    {s}(r);" for _, _, s in handlers) + "\n}")
    for site, kinds in used_sites.items():
        orig = profile.sites[site]["original"]
        name = f"ic__site_{site}"
        asm += [f".global {name}", f"{name}:", *(_BSS_GUARD if far_bss else [])]
        # before_r0_r1: the handler gets the original call's first two arguments (r0, r1 as they are)
        before = (kinds.get("before") or kinds.get("before_r0") or kinds.get("before_r2")
                  or kinds.get("before_r0_r1") or kinds.get("before_buffer"))
        if before:
            hook = before[0]
            # before_r2: the handler gets the original call's third argument
            arg = ["    mov r0, r2"] if "before_r2" in kinds else []
            asm += ["    push {r0-r3, r12, lr}", *arg, f"    bl ic__dispatch_{hook.replace('.', '_')}",
                    "    pop {r0-r3, r12, lr}"]
        if "guard" in kinds:
            # the original call is skipped (and 0 returned) while a handler holds it back
            hook = kinds["guard"][0]
            asm += ["    push {r0-r3, r4, lr}", f"    bl ic__dispatch_{hook.replace('.', '_')}", "    mov r4, r0",
                    "    pop {r0-r3}", "    cmp r4, #0", "    pop {r4, lr}", f"    ldreq r12, ={orig:#x}",
                    "    bxeq r12", "    mov r0, #0", "    bx lr", "    .ltorg"]
            continue
        if "after_result" in kinds or "filter_result" in kinds:
            asm += ["    push {r4, lr}", f"    ldr r12, ={orig:#x}", "    blx r12", "    mov r4, r0"]
            if "filter_result" in kinds:
                hook = kinds["filter_result"][0]
                asm += [f"    bl ic__dispatch_{hook.replace('.', '_')}", "    mov r4, r0"]
            if "after_result" in kinds:
                hook = kinds["after_result"][0]
                asm += ["    mov r0, r4", f"    bl ic__dispatch_{hook.replace('.', '_')}"]
            asm += ["    mov r0, r4", "    pop {r4, pc}", "    .ltorg"]
        elif "after_r0_r1" in kinds:
            # after the original, the handler gets its first two arguments as they were
            hook = kinds["after_r0_r1"][0]
            asm += ["    push {r0, r1, r4, lr}", f"    ldr r12, ={orig:#x}", "    blx r12", "    mov r4, r0",
                    "    ldr r0, [sp]", "    ldr r1, [sp, #4]", f"    bl ic__dispatch_{hook.replace('.', '_')}",
                    "    mov r0, r4", "    add sp, sp, #8", "    pop {r4, pc}", "    .ltorg"]
        elif "after_r1" in kinds:
            # after the original: the handler gets the original call's second
            # argument (e.g. the buffer it filled); the result is kept
            hook = kinds["after_r1"][0]
            asm += ["    push {r1, r4, r5, lr}", f"    ldr r12, ={orig:#x}", "    blx r12", "    mov r4, r0",
                    "    ldr r0, [sp]", f"    bl ic__dispatch_{hook.replace('.', '_')}",
                    "    mov r0, r4", "    pop {r1, r4, r5, pc}", "    .ltorg"]
        elif "after_args4" in kinds:
            # after the original, which takes up to four arguments on the stack: they are
            # copied below the saved registers so that the original finds them where it looks
            hook = kinds["after_args4"][0]
            asm += ["    push {r4, lr}", "    sub sp, sp, #16",
                    "    ldr r12, [sp, #24]", "    str r12, [sp]", "    ldr r12, [sp, #28]", "    str r12, [sp, #4]",
                    "    ldr r12, [sp, #32]", "    str r12, [sp, #8]", "    ldr r12, [sp, #36]", "    str r12, [sp, #12]",
                    f"    ldr r12, ={orig:#x}", "    blx r12", "    mov r4, r0", "    add sp, sp, #16",
                    f"    bl ic__dispatch_{hook.replace('.', '_')}",
                    "    mov r0, r4", "    pop {r4, pc}", "    .ltorg"]
        elif "after" in kinds:
            hook = kinds["after"][0]
            asm += ["    push {r4, lr}", f"    ldr r12, ={orig:#x}", "    blx r12", "    mov r4, r0",
                    f"    bl ic__dispatch_{hook.replace('.', '_')}",
                    "    mov r0, r4", "    pop {r4, pc}", "    .ltorg"]
        else:
            asm += [f"    ldr r12, ={orig:#x}", "    bx r12", "    .ltorg"]
    sites = list(used_sites)
    ug = profile.data.get("update_guard") if update_guard_on(profile) else None
    if ug:
        # the updater's writer is never called from the mod: nothing is written, its own error comes back
        if ug["site"] in sites:
            raise HarnessError(f"update_guard: site {ug['site']} is also used by a hook")
        asm += [f".global ic__site_{ug['site']}", f"ic__site_{ug['site']}:", *(_BSS_GUARD if far_bss else []),
                "    push {r4, lr}",
                "    bl ic__ug_refuse", f"    ldr r0, ={ug['error'] & 0xFFFFFFFF:#x}", "    pop {r4, pc}",
                "    .ltorg"]
        sites.append(ug["site"])
    lk = loader_keep(profile)
    if lk:
        if lk["site"] in sites:
            raise HarnessError(f"loader_keep: site {lk['site']} is also used by a hook")
        asm += [f".global ic__site_{lk['site']}", f"ic__site_{lk['site']}:", *(_BSS_GUARD if far_bss else []), "    ldr r12, =ic__lk_compare", "    bx r12", "    .ltorg"]
        sites.append(lk["site"])
    fu = fw_update(profile)
    if fu and "display_site" in fu:              # the display task's wait, then fw_update.c may keep it there
        if fu["display_site"] in sites:
            raise HarnessError(f"fw_update: site {fu['display_site']} is also used by a hook")
        asm += [f".global ic__site_{fu['display_site']}", f"ic__site_{fu['display_site']}:" , *(_BSS_GUARD if far_bss else []), "    push {r4, lr}",
                f"    ldr r12, ={profile.data['sites'][fu['display_site']]['original']:#x}", "    blx r12",
                "    mov r4, r0", "    bl ic__fu_display", "    mov r0, r4", "    pop {r4, pc}", "    .ltorg"]
        sites.append(fu["display_site"])
    return "\n".join(asm) + "\n", "\n\n".join(c) + "\n", sites


def fpu_report(mods: list[Module], fpu: str, elf: Path, what: str) -> dict:
    """The report's "fpu": the build, the modules whose [build] neon was left out, and
    for vfpv3-d16 the disassembly check of the linked ELF (refuses on a find)."""
    info = {"build": fpu, "neon_off": [m.id for m in mods if fpu != "vfpv3" and _third_party_neon(m)]}
    if fpu == "vfpv3-d16":
        info["check"] = check_fpu_d16(elf, what)
    return info


@dataclass
class BuildResult:
    program: bytes
    symbols: dict[str, int]
    report: dict


def check_resources(m: Module, sizes: dict) -> None:
    """One module's sizes against its declared [resources]. sizes: {code_bytes,
    ram_bytes}. Called by build() and split.build_split()."""
    for k in ("code_bytes", "ram_bytes"):
        lim = m.resources.get(k)
        if lim is not None and sizes[k] > lim:
            raise HarnessError(f"{m.id}: {k} {sizes[k]} exceeds the declared {lim}")


def build(program: bytes, mod_dirs: list[Path], settings: dict[str, dict] | None = None,
          out: Path | None = None, model: str | None = None, fpu: str | None = None) -> BuildResult:
    """Combine modules into the stock program. settings: {module id: {key: value}}.
    model: the radio the build is for (must be the firmware's; core/models.toml);
    fpu: the floating-point build (FPU_BUILDS; None: the model's default)."""
    if shutil.which(B.GCC) is None:
        raise HarnessError(f"{B.GCC} not found (Arm GNU Toolchain)")
    profile = detect_profile(program)
    mdl, fpu = target(profile, model, fpu)
    if "run" in profile.data["memory"]:
        raise HarnessError(f"{profile.id}: [memory] run needs the split build (--split, with --sd for module files)")
    mods = [Module.load(Path(p)) for p in mod_dirs]
    check_combination(mods, profile)
    check_model(mods, mdl, profile)
    settings = settings or {}
    out = Path(out or ROOT / "work" / "out" / "build")
    obj_dir = out / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)
    values, exports, objs = {}, {}, []
    for m in mods:
        given = settings.get(m.id, {})
        unknown = set(given) - {s.key for s in m.settings}
        if unknown:
            raise HarnessError(f"{m.id}: unknown settings {sorted(unknown)}")
        values[m.id] = {s.key: s.check(given.get(s.key, s.default)) for s in m.settings}
        o, ex = _module_object(m, values[m.id], obj_dir, fpu)
        objs.append(o)
        exports[m.id] = ex
    asm, csrc, sites = _dispatch_source(profile, mods, exports)
    (obj_dir / "sites.S").write_text(asm, encoding="ascii")
    (obj_dir / "dispatch.c").write_text(csrc, encoding="ascii")
    mem = profile.data["memory"]
    ld = obj_dir / "mod.ld"
    ld.write_text(f"""
MEMORY {{ gap (rwx) : ORIGIN = {mem['code_start']:#x}, LENGTH = {mem['code_end'] - mem['code_start']:#x} }}
SECTIONS {{
  .text : {{ KEEP(*(.text.ic_sites)) *(.text*) *(.rodata*) }} > gap
  .data : {{ *(.data*) }} > gap
  .bss  : {{ *(.bss*) . = ALIGN(4); __payload_end = .; }} > gap
  /DISCARD/ : {{ *(.ARM.exidx*) *(.comment) *(.ARM.attributes) }}
}}
""", encoding="ascii")
    elf = obj_dir / "mod.elf"
    _run([B.GCC, *CFLAGS, "-I", str(SDK / "include"), "-T", str(ld), "-Wl,--gc-sections",
          *[f"-Wl,--undefined=ic__site_{s}" for s in sites], "-Wl,--undefined=ic__log", f"-Wl,-Map={obj_dir / 'mod.map'}",
          "-Wl,--undefined=ic__ticks", *[f"-Wl,--undefined={v}" for v in VERSION_SYMS if "version_display" in profile.data],
          "-o", str(elf),
          *core_defines(profile),
          "-I", str(SDK / "src"),
          str(obj_dir / "sites.S"), str(obj_dir / "dispatch.c"), str(SDK / "src" / "runtime.c"), str(SDK / "src" / "overlay.c"), str(SDK / "src" / "gfx.c"), str(SDK / "src" / "text.c"), str(SDK / "src" / "screen.c"), str(SDK / "src" / "font5x7.c"),
          str(SDK / "src" / "settings.c"), str(SDK / "src" / "launcher.c"), str(SDK / "src" / "net.c"), str(SDK / "src" / "tx.c"),
          *([str(ROOT / "core" / "src" / "side_switch.c")] if "side_switch" in profile.data else []),
          *([str(ROOT / "core" / "src" / "update_guard.c")] if update_guard_on(profile) else []),
          *([str(ROOT / "core" / "src" / "loader_keep.c")] if loader_keep(profile) else []),
          *map(str, objs),
          *([_fpu_lib("libm.a", fpu), _fpu_lib("libc_nano.a", fpu)] if any("fpu" in m.permissions for m in mods) else []),
          "-lgcc"])
    _check_irq_handlers(profile, mods, exports, elf)
    fpu_info = fpu_report(mods, fpu, elf, "the build")
    binf = obj_dir / "mod.bin"
    _run([B.OBJCOPY, "-O", "binary", str(elf), str(binf)])
    syms = {}
    for line in _run([B.NM, str(elf)]).splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[2]] = int(parts[0], 16)
    payload = binf.read_bytes()
    end = syms["__payload_end"] - mem["code_start"]
    payload += bytes(end - len(payload))
    base = profile.data["firmware"]["program_base"]
    image = bytearray(program) + bytes(mem["code_start"] - base - len(program)) + payload
    for s in sites:
        at = profile.sites[s]["at"]
        word = struct.unpack_from("<I", program, at - base)[0]
        if B.bl_target(word, at) != profile.sites[s]["original"]:
            raise HarnessError(f"site {s} at {at:#x} is not the expected BL (profile mismatch)")
        struct.pack_into("<I", image, at - base, B.bl_word(at, syms[f"ic__site_{s}"]))
    version_patched = version_display_patch(profile, program, image, base, syms)
    # per-module sizes against the declared resources
    sizes = {}
    for m, o in zip(mods, objs):
        t, dd, bss = (int(x) for x in _run([B.GCC.replace("gcc", "size"), str(o)]).splitlines()[1].split()[:3])
        sizes[m.id] = {"code_bytes": t + dd, "ram_bytes": bss}
        check_resources(m, sizes[m.id])
    report = {
        "profile": profile.id,
        "model": mdl.id,
        "fpu": fpu_info,
        "cfw": cfw_version(profile),
        "pin_log": _CFW["pin_log"],
        **({"keep_loader": True} if _CFW["keep_loader"] else {}),
        "version_display": version_patched,
        "stock_program_sha256": hashlib.sha256(program).hexdigest(),
        "mod_program_sha256": hashlib.sha256(bytes(image)).hexdigest(),
        "sdk": ".".join(map(str, SDK_VERSION)),
        "payload": {"start": hex(mem["code_start"]), "bytes": len(payload),
                    "limit": mem["code_end"] - mem["code_start"]},
        "sites": {s: hex(profile.sites[s]["at"]) for s in sites},
        "modules": [{"id": m.id, "path": str(m.path), "tag": m.tag, "name": m.name, "version": m.version, "license": m.license,
                     "permissions": m.permissions, "hooks": m.hooks, "settings": values[m.id],
                     "sizes": sizes[m.id], "source_sha256": source_hash(m.path)} for m in mods],
        "symbols": {k: hex(v) for k, v in syms.items() if k.startswith(("ic__", "m_"))},
    }
    return BuildResult(bytes(image), syms, report)


def check_for_model(mod_dirs: list[Path], model: str, fpu: str | None = None,
                    out: Path | None = None) -> list[dict]:
    """Whether modules can be built for a model, without its firmware or profile
    (`check --model`): the model's missing functions and firmware-heap limit, and for
    a module with the permission "fpu" a trial compile and link (its own code, the
    third-party code, libm and libc as the linker takes them) checked for d16-d31 and
    NEON when the build is vfpv3-d16. Hooks and sizes need the model's profile and are
    not checked. Returns per module {id, fpu, check}."""
    mdl = get_model(model)
    fpu = check_fpu(mdl, fpu)
    mods = [Module.load(Path(p)) for p in mod_dirs]
    check_model(mods, mdl, combined=False)
    results = []
    for m in mods:
        r = {"id": m.id, "fpu": fpu if "fpu" in m.permissions else None, "check": None}
        if "fpu" in m.permissions and fpu == "vfpv3-d16":
            if shutil.which(B.GCC) is None:
                raise HarnessError(f"{B.GCC} not found (Arm GNU Toolchain)")
            d = Path(out or ROOT / "work" / "out" / "check") / mdl.id
            d.mkdir(parents=True, exist_ok=True)
            values = {s.key: s.default for s in m.settings}
            obj, exports = _module_object(m, values, d, fpu)
            ld = d / m.tag / "trial.ld"
            ld.write_text("""
MEMORY { area (rwx) : ORIGIN = 0x20000000, LENGTH = 0x1000000 }
SECTIONS {
  .text : { *(.text*) *(.rodata*) } > area
  .data : { *(.data*) } > area
  .bss  : { *(.bss*) } > area
  /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.ARM.attributes) }
}
""", encoding="ascii")
            elf = d / m.tag / "trial.elf"
            # the SDK's functions are left unresolved: only what the module brings is checked
            _run([B.GCC, *CFLAGS, "-T", str(ld), "-Wl,--gc-sections", "-Wl,--unresolved-symbols=ignore-all",
                  "-Wl,-e,0", *[f"-Wl,--undefined={x}" for x in exports.values()], "-o", str(elf), str(obj),
                  _fpu_lib("libm.a", fpu), _fpu_lib("libc_nano.a", fpu), "-lgcc"])
            r["check"] = check_fpu_d16(elf, m.id)
            r["neon_off"] = _third_party_neon(m)
        results.append(r)
    return results


def source_hash(path: Path) -> str:
    h = hashlib.sha256()
    for f in sorted(p for p in path.rglob("*") if p.is_file()):
        h.update(f.relative_to(path).as_posix().encode() + b"\0" + f.read_bytes())
    return h.hexdigest()


def _write_outputs_ic7300dat(result: BuildResult, stock_dat: bytes, out: Path) -> dict:
    """An IC-7300 DAT: program.bin, mod.dat (the user's DAT with the program put back by the public
    emulator's tools/ic7300dat with_program, the one combining step), flash_a.bin (the emulator's
    flash from that DAT, side A) and report.json."""
    F7 = emulator.ic7300dat()
    profile = detect_profile(F7.parse(stock_dat).program())
    (out / "program.bin").write_bytes(result.program)
    try:
        mod_dat = F7.with_program(stock_dat, result.program, profile.data["firmware"].get("main_md5"))
    except F7.DatFormatError as e:
        raise HarnessError(f"the IC-7300 DAT: {e}") from None
    (out / "mod.dat").write_bytes(mod_dat)
    (out / "flash_a.bin").write_bytes(F7.main_flash_image(F7.parse(mod_dat)))
    rep = dict(result.report)
    rep["stock_dat_sha256"] = hashlib.sha256(stock_dat).hexdigest()
    rep["mod_dat_file"] = "mod.dat"
    rep["mod_dat_sha256"] = hashlib.sha256(mod_dat).hexdigest()
    (out / "report.json").write_text(json.dumps(rep, indent=2, ensure_ascii=False), encoding="utf-8")
    return rep


def _write_outputs_ic9700plain(result: BuildResult, stock_dat: bytes, out: Path) -> dict:
    """The IC-9700's plain DAT (tools/ic705plain/ic9700.py): program.bin, mod.plain.dat (the user's plain DAT
    with the program replaced, which the user turns back into an update file by their own means and then
    `finish`es), flash_a.bin (the emulator's flash from that DAT, side A) and report.json."""
    from tools.ic705plain import ic9700 as F9
    try:
        dat = F9.parse(stock_dat)
        if dat_program_check(result, F9.program_extract(dat.main)) is None:
            raise HarnessError("the build is not from this DAT's program")
        rest = F9.other_blocks(dat.main)
        dat.main = F9.program_insert(dat.main, result.program)
        mod_dat = F9.serialize(dat)
        back = F9.parse(mod_dat)
        problems = F9.check_plain(mod_dat)
        same = F9.program_extract(back.main) == result.program and F9.other_blocks(back.main) == rest
    except F9.DatFormatError as e:
        raise HarnessError(f"the IC-9700 plain DAT: {e}") from None
    if problems or not same:
        raise HarnessError(f"the mod plain DAT does not read back as built: {problems}")
    (out / "program.bin").write_bytes(result.program)
    (out / "mod.plain.dat").write_bytes(mod_dat)
    (out / "flash_a.bin").write_bytes(F9.main_flash_image(back))
    rep = dict(result.report)
    rep["stock_dat_sha256"] = hashlib.sha256(stock_dat).hexdigest()
    rep["mod_dat_file"] = "mod.plain.dat"                          # a plain DAT (tools/ic705plain/ic9700.py)
    rep["mod_dat_sha256"] = hashlib.sha256(mod_dat).hexdigest()
    (out / "report.json").write_text(json.dumps(rep, indent=2, ensure_ascii=False), encoding="utf-8")
    return rep


def dat_program_check(result: BuildResult, stock_program: bytes) -> bytes | None:
    """The stock program if the build was made from it (its SHA-256 is in the report), else None."""
    return stock_program if hashlib.sha256(stock_program).hexdigest() == result.report["stock_program_sha256"] else None


def write_outputs(result: BuildResult, stock_dat: bytes, out: Path) -> dict:
    """The build's files in `out`, as the DAT's kind writes them (core/models.toml `dat`):
    program.bin, the DAT with the mod, the emulator's flash image and report.json."""
    from .stock import dat_model
    out.mkdir(parents=True, exist_ok=True)
    return DAT_WRITERS[dat_model(stock_dat).dat](result, stock_dat, out)


def _write_outputs_ic705plain(result: BuildResult, stock_dat: bytes, out: Path) -> dict:
    """The IC-705's plain DAT (tools/ic705plain): program.bin, flash_b.bin (stock on side A, the mod on
    side B), mod.plain.dat (which the user turns back into an update file by their own means and then
    `finish`es), part_a.img and report.json."""
    from .stock import Stock
    st = Stock(stock_dat)                                           # unpacked once, kept in work/cache
    (out / "program.bin").write_bytes(result.program)
    flash = B.flash_with_mod_on_b(st.flash(), result.program)
    (out / "flash_b.bin").write_bytes(flash)
    stamp = _CFW["stamp"] or B.new_stamp()                         # the one the version shows (set_cfw)
    mod_dat = B.dat_with_mod(stock_dat, result.program, st.main_plain, stamp)
    problems = F.check_plain(mod_dat, deep=False)
    if problems:
        raise HarnessError(f"the mod plain DAT fails the check: {problems}")
    (out / "mod.plain.dat").write_bytes(mod_dat)
    (out / "part_a.img").write_bytes(st.part("part_a"))            # for the emulator (RSPI4 flash)
    rep = dict(result.report)
    rep["stock_dat_sha256"] = st.sha256
    rep["mod_dat_file"] = "mod.plain.dat"                          # a plain DAT (tools/ic705plain)
    rep["mod_dat_sha256"] = hashlib.sha256(mod_dat).hexdigest()
    rep["stamp"] = stamp.hex()
    (out / "report.json").write_text(json.dumps(rep, indent=2, ensure_ascii=False), encoding="utf-8")
    return rep


# core/models.toml `dat` -> the function that writes a build's files for that kind of DAT (the kinds
# themselves: stock.py DAT_KINDS). A radio's DAT tool is joined here and there, nowhere else.
DAT_WRITERS = {"ic705plain": _write_outputs_ic705plain, "ic7300dat": _write_outputs_ic7300dat,
               "ic9700plain": _write_outputs_ic9700plain}
