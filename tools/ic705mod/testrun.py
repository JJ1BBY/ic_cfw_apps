# SPDX-License-Identifier: GPL-2.0-only
"""Run the modules' [[tests]] in the emulator (harness stage H2). GPL-2.0-only.

The emulator is a separate process (emu_unicorn/service.py, GPL-2.0-only);
this module only speaks JSON to it and never imports Unicorn.

    python -m tools.ic705mod test --out work/out/demo --eeprom work/eeprom_after_init.bin

(Not for an SD build, whose modules are files on the card: `verify` boots
with a card and runs each module's tests from it.)

With the environment variable IC705_SUBCPU=1 the emulator boots with the
real sub-CPU firmware on the panel link (emu_unicorn/service.py), and a boot
snapshot made without it is not reused.

1. The build (flash_b.bin: stock on side A, the mod on side B) is booted
   from power-on to the main screen once; the state is saved next to the
   build (boot.snap) and reused while the build does not change.
2. Each test starts from that state and runs its steps:
     {wait_ms = N}                 run N emulated milliseconds
     {press = "MENU"}              short press (150 ms); {press = "MENU", ms = 1000} long
     {touch = [x, y]}              {touch = [x, y], ms = 1200} long
     {dial = "MAIN", steps = -3}   turn MAIN, MULTI, AF or PBT (+ = up)
     {gps = {fix = true, lat = 35.0, lon = 138.0}}   the emulated GPS (emu_unicorn/service.py cmd_gps)
     {expect_ram = {symbol = "counter", op = ">", value = 0}}   a module variable (4 bytes)
     {expect_log = "text"}         text in the SDK log (ic_log)
     {expect_screen = {region = [x0, y0, x1, y1], not_blank = true}}   with the mods' overlay
     {screenshot = "name"}         saved as <out>/tests/<name>.png
     {wait_change = "slot_seq", timeout_ms = 20000}   run until a module variable changes
   Audio (receive in, transmit out; nothing is transmitted):
     {audio_wav = "test/rx.wav", lead_ms = 500}       a WAV of the module's directory as receive audio
     {audio_ft8 = [["CQ JA1ABC PM95", 1200, 0.3]], ft4 = false, noise = 0.02, lead_ms = 500}
                                   FT8/FT4 signals (text, Hz, amplitude) plus noise, one slot
     {tx_capture = true}           start keeping the transmit audio (SSIF0 word 1)
     {expect_tx_ft8 = "CQ JA9TEST PM95", ft4 = false}  the kept transmit audio decodes (on the
                                   PC, tools/ft8host) to a message containing the text
"""

from __future__ import annotations

import hashlib
import json
import operator
import os
import queue
import re
import subprocess
import sys
import threading
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOOT_STEPS = 5_100_000_000          # power-on to the main screen
OPS = {">": operator.gt, ">=": operator.ge, "<": operator.lt, "<=": operator.le,
       "==": operator.eq, "!=": operator.ne}


from .harness import HarnessError


class TestError(HarnessError):
    pass


class Emulator:
    """A running emulator service process."""

    # The longest one command may take, in seconds of real time. A boot takes
    # about half a minute and a test step a few minutes at most; a service that
    # has not answered by then hangs, and is stopped (the job that waits for it
    # would otherwise never end).
    TIMEOUT_S = 1800.0

    def __init__(self, argv: list[str] | None = None) -> None:
        # the public emulator's service, run from its own folder (tools/emulator.py): a process of its
        # own, so nothing here imports its GPL code
        from tools import emulator
        emu_dir = emulator.emulator_dir()
        self.p = subprocess.Popen(argv or [sys.executable, "-m", "emu_unicorn.service"], cwd=emu_dir,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                  env={**__import__("os").environ, "PYTHONPATH": str(emu_dir)})
        self._lines: queue.Queue = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        """The service's replies, read apart so that waiting for one can time out."""
        try:
            for line in self.p.stdout:
                self._lines.put(line)
        except (OSError, ValueError):
            pass
        self._lines.put(None)                        # the process ended

    def __call__(self, **a) -> dict:
        return self._call(a, self.TIMEOUT_S)

    def _call(self, a: dict, timeout: float) -> dict:
        try:
            self.p.stdin.write(json.dumps(a) + "\n")
            self.p.stdin.flush()
        except (OSError, ValueError):                # the pipe is closed: the process is gone
            raise TestError(f"emulator process ended (command {a.get('cmd')})") from None
        while True:
            try:
                line = self._lines.get(timeout=timeout)
            except queue.Empty:
                self.p.kill()
                raise TestError(f"emulator did not answer in {timeout:.0f} s (command {a.get('cmd')}); "
                                "it was stopped") from None
            if line is None:
                self._lines.put(None)                # later commands see it too
                raise TestError(f"emulator process ended (command {a.get('cmd')})")
            if line.lstrip().startswith("{"):        # skip stray log lines from the service
                break
        r = json.loads(line)
        if not r.get("ok"):
            raise TestError(r.get("error", "emulator error"))
        return r

    def close(self) -> None:
        """Ask the service to end; a process that does not is killed (none is left behind)."""
        try:
            self._call({"cmd": "quit"}, 30.0)
        except Exception:
            pass
        try:
            self.p.wait(timeout=30)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait(timeout=30)
        for f in (self.p.stdin, self.p.stdout):
            try:
                f.close()
            except OSError:
                pass


def module_symbols(map_file: Path) -> dict[str, dict[str, int]]:
    """{module tag: {variable: address}} from the linker map (each variable
    has its own .bss.<name>/.data.<name> section; the object path names the
    module's directory)."""
    out: dict[str, dict[str, int]] = {}
    lines = map_file.read_text(encoding="utf-8", errors="replace").splitlines()
    pending = None
    for line in lines:
        m = re.match(r"^ \.(?:bss|data|rodata)\.([A-Za-z_]\w*)\s*$", line)
        if m:                               # long name: address on the next line
            pending = m.group(1)
            continue
        m = re.match(r"^ (?:\.(?:bss|data|rodata)\.([A-Za-z_]\w*))?\s+0x([0-9a-f]+)\s+0x[0-9a-f]+\s+(\S+)", line)
        if m and (m.group(1) or pending):
            name = m.group(1) or pending
            tag = re.search(r"(m_[a-z0-9_]+)[\\/]module_final\.o", m.group(3))
            if tag:
                out.setdefault(tag.group(1), {})[name] = int(m.group(2), 16)
        pending = None
    return out


def global_symbols(elf: Path) -> dict[str, int]:
    syms = {}
    for line in subprocess.run(["arm-none-eabi-nm", str(elf)], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 3:
            syms.setdefault(p[2], int(p[0], 16))
    return syms


@dataclass
class Result:
    module: str
    name: str
    passed: bool
    message: str = ""
    shots: list[str] = field(default_factory=list)


def ensure_boot(emu: Emulator, out: Path, eeprom: Path, spi4: Path,
                sd: Path | None = None) -> tuple[Path, dict]:
    """Boot the build once; reuse boot.snap while flash_b.bin is unchanged.
    With `sd` (an SD card image) the card is inserted at power-on, and the
    build is booted every time: a snapshot keeps the card's path and the
    file system's state in RAM, so a later load would use the card it was
    made with (not `sd`), or this card with what was written to it since.
    Returns the snapshot and the emulator status right after the boot."""
    # the emulator's service runs from the emulator's own folder: hand it absolute paths
    out, eeprom, spi4 = Path(out).resolve(), Path(eeprom).resolve(), Path(spi4).resolve()
    sd = Path(sd).resolve() if sd is not None else None
    flash = out / "flash_b.bin"
    snap, stamp = out / "boot.snap", out / "boot.snap.sha256"
    if sd:
        st = emu(cmd="boot", flash=str(flash), eeprom=str(eeprom), spi4=str(spi4), steps=BOOT_STEPS, sd=str(sd))
        if st.get("side") != 0:
            raise TestError("the build did not boot from side B")
        return snap, st
    digest = hashlib.sha256(flash.read_bytes()).hexdigest()
    sub = os.environ.get("IC705_SUBCPU", "")
    if sub not in ("", "0"):
        # the service boots with the real sub-CPU (emu_unicorn/service.py): a snapshot of a boot
        # without it (or with another one) is not reused
        digest += " subcpu=" + sub
    if snap.exists() and stamp.exists() and stamp.read_text().strip() == digest:
        return snap, emu(cmd="load", flash=str(flash), spi4=str(spi4), snapshot=str(snap))
    st = emu(cmd="boot", flash=str(flash), eeprom=str(eeprom), spi4=str(spi4), steps=BOOT_STEPS)
    if st.get("side") != 0:
        raise TestError("the build did not boot from side B")
    emu(cmd="save", snapshot=str(snap))
    stamp.write_text(digest)
    return snap, st


def run_tests(out: Path, eeprom: Path, spi4: Path, emu: Emulator | None = None) -> list[Result]:
    # the emulator's service runs from the emulator's own folder: hand it absolute paths
    out, eeprom, spi4 = Path(out).resolve(), Path(eeprom).resolve(), Path(spi4).resolve()
    import tomllib
    report = json.loads((out / "report.json").read_text(encoding="utf-8"))
    if report.get("split", {}).get("sd"):
        # the program holds the resident part only: without the card no module runs
        raise TestError("this is an SD build (its modules are files on the card): run verify, "
                        "which boots with a card and runs each module's tests from it")
    own = emu is None
    emu = emu or Emulator()
    results: list[Result] = []
    try:
        snap, _ = ensure_boot(emu, out, eeprom, spi4)
        local = module_symbols(out / "obj" / "mod.map")
        glob = global_symbols(out / "obj" / "mod.elf")
        (out / "tests").mkdir(exist_ok=True)
        for mod in report["modules"]:
            manifest = tomllib.loads((Path(mod["path"]) / "module.toml").read_text(encoding="utf-8"))
            for t in manifest.get("tests", []):
                r = Result(mod["id"], t.get("name", "?"), True)
                try:
                    emu(cmd="load", flash=str(out / "flash_b.bin"), spi4=str(spi4), snapshot=str(snap))
                    for step in t.get("steps", []):
                        _step(emu, step, mod, local, glob, out, r)
                except TestError as e:
                    r.passed, r.message = False, str(e)
                results.append(r)
    finally:
        if own:
            emu.close()
    (out / "tests.json").write_text(json.dumps([r.__dict__ for r in results], indent=2, ensure_ascii=False),
                                    encoding="utf-8")
    return results


def _u32(emu: Emulator, addr: int) -> int:
    return int.from_bytes(bytes.fromhex(emu(cmd="read", addr=addr, len=4)["hex"]), "little")


def _log(emu: Emulator, glob: dict) -> str:
    base = glob["ic__log"]
    head = _u32(emu, base + 4)
    data = bytes.fromhex(emu(cmd="read", addr=base + 8, len=2048)["hex"])
    if head <= 2048:
        return data[:head].decode("ascii", "replace")
    i = head % 2048
    return (data[i:] + data[:i]).decode("ascii", "replace")


def _local(mod: dict, local: dict, name: str) -> int:
    addr = local.get(mod["tag"], {}).get(name)
    if addr is None:
        raise TestError(f"symbol {name!r} not found in module {mod['id']}")
    return addr


def _audio(emu: Emulator, samples, lead_ms: float, out: Path) -> None:
    from array import array
    path = out / "tests" / "rx.s32"
    path.write_bytes(array("i", samples).tobytes())
    emu(cmd="audio", file=str(path), lead_ms=lead_ms)


def _step(emu: Emulator, step: dict, mod: dict, local: dict, glob: dict, out: Path, r: Result) -> None:
    """One step; a step that is written wrongly (a missing field, an unknown
    operator, a file that is not there) fails its test like an expectation
    that is not met, and the other tests still run."""
    try:
        _do_step(emu, step, mod, local, glob, out, r)
    except TestError:
        raise
    except (KeyError, ValueError, TypeError, OSError) as e:
        raise TestError(f"bad step {step}: {type(e).__name__}: {e}") from e


def _do_step(emu: Emulator, step: dict, mod: dict, local: dict, glob: dict, out: Path, r: Result) -> None:
    if "wait_change" in step:
        addr = _local(mod, local, step["wait_change"])
        start, waited, limit = _u32(emu, addr), 0.0, float(step.get("timeout_ms", 20000))
        while _u32(emu, addr) == start:
            if waited >= limit:
                raise TestError(f"{step['wait_change']} did not change in {limit:.0f} ms")
            emu(cmd="run", ms=50)
            waited += 50
    elif "audio_wav" in step:
        from tools import emulator
        wav_to_samples = emulator.load("rza1h.ssif").wav_to_samples
        _audio(emu, wav_to_samples(Path(mod["path"]) / step["audio_wav"], 48000, step.get("level", 1.0)),
               step.get("lead_ms", 0), out)
    elif "audio_ft8" in step:
        from tools.ft8host import signals
        msgs = [(str(t), float(hz), float(a)) for t, hz, a in step["audio_ft8"]]
        _audio(emu, signals.slot(msgs, bool(step.get("ft4", False)), float(step.get("noise", 0.02))),
               step.get("lead_ms", 500), out)
    elif "tx_capture" in step:
        emu(cmd="tx_capture")
    elif "expect_tx_ft8" in step:
        from array import array
        from tools.ft8host import signals
        path = out / "tests" / "tx.s32"
        emu(cmd="tx_save", file=str(path))
        tx = array("i")
        tx.frombytes(path.read_bytes())
        lines = signals.decode(list(tx), bool(step.get("ft4", False)))
        if not any(step["expect_tx_ft8"] in signals.text_of(x) for x in lines):
            raise TestError(f"transmit audio does not decode to {step['expect_tx_ft8']!r} (decoded: {lines})")
    elif "wait_ms" in step:
        emu(cmd="run", ms=step["wait_ms"])
    elif "press" in step:
        emu(cmd="key", name=step["press"], ms=step.get("ms", 150))
    elif "touch" in step:
        x, y = step["touch"]
        emu(cmd="touch", x=x, y=y, ms=step.get("ms", 100))
    elif "dial" in step:
        emu(cmd="dial", name=step["dial"], steps=int(step["steps"]))
    elif "gps" in step:
        emu(cmd="gps", **{k: step["gps"][k] for k in ("fix", "lat", "lon") if k in step["gps"]})
    elif "expect_ram" in step:
        e = step["expect_ram"]
        v = _u32(emu, _local(mod, local, e["symbol"]))
        if not OPS[e.get("op", "==")](v, e["value"]):
            raise TestError(f"{e['symbol']} = {v}, expected {e.get('op', '==')} {e['value']}")
    elif "expect_log" in step:
        text = _log(emu, glob)
        if step["expect_log"] not in text:
            raise TestError(f"log does not contain {step['expect_log']!r} (log: {text[-200:]!r})")
    elif "expect_screen" in step:
        e = step["expect_screen"]
        x0, y0, x1, y1 = e["region"]
        if not e.get("not_blank"):                   # the only expectation there is: without it nothing is checked
            raise TestError("expect_screen expects nothing (give not_blank = true)")
        n = emu(cmd="region", x0=x0, y0=y0, x1=x1, y1=y1, overlay=True)["nonblack"]
        if n == 0:
            raise TestError(f"screen region {e['region']} is blank")
    elif "screenshot" in step:
        path = out / "tests" / f"{step['screenshot']}.png"
        emu(cmd="screen", png=str(path))
        r.shots.append(str(path))
    else:
        raise TestError(f"unknown step {step}")
