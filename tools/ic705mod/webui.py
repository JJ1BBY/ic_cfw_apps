# SPDX-License-Identifier: GPL-2.0-only
"""Local web UI for the module harness (stage H4
section 5). GPL-2.0-only. Python standard library only; listens on 127.0.0.1 only,
with a random token per start. The emulator runs as its own process
(emu_unicorn/service.py) through testrun.Emulator.

    python -m tools.ic705mod ui --dat firmware/705J140.dat [--port 8705]
        [--card-file IC-705/FT8/CTY.BIN=work/out/cty/CTY.BIN]

Flow: choose modules -> settings -> build -> emulator (screen, keys, touch)
-> verify (tests, checks, report) -> export (only a verified mod DAT).
Nothing is written to a radio.

The build is the combined one (every module in the program) or, with the
page's "SD" box, the SD one (: the program holds the resident
part, the modules are files for the card's IC-705/MODS). For an SD build, and
for the files given with --card-file, the emulator gets a new card image with
those files each time it is started.
"""

from __future__ import annotations

import datetime
import hashlib
import json
import math
import secrets
import shutil
import threading
import time
import traceback
import webbrowser
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse


from . import harness as H
from . import testrun

ROOT = H.ROOT
WEB = Path(__file__).resolve().parent / "web"
STATE_DIR = ROOT / "work" / "harness"
TRUSTED_DIRS = [ROOT / "mods" / "examples"]          # this project's own examples
MAX_BODY = 1 << 20                                   # a request body is a few hundred bytes of JSON
MAX_HOLD_MS = 10_000                                 # the longest key press or touch one request may ask for
IDLE_PAUSE_S = 120.0                                 # no page has asked for this long: the emulator waits
DIALS = ("MAIN", "MULTI", "AF", "PBT")               # emu_unicorn/service.py cmd_dial
AUDIO_DIRS = ("work", "tests", "mods")               # receive audio for the emulator: WAV files under these only


def card_file_arg(text: str) -> tuple[str, Path]:
    """--card-file <path on the card>=<file on this PC>, e.g.
    IC-705/FT8/CTY.BIN=work/out/cty/CTY.BIN. The card path is relative to the
    card's root and may not leave it."""
    dest, sep, src = text.partition("=")
    dest = dest.replace("\\", "/").strip("/")
    parts = dest.split("/")
    if not sep or not src or not dest or any(p in ("", ".", "..") or ":" in p for p in parts):
        raise H.HarnessError(f"--card-file {text!r}: expected <path on the card>=<file>, "
                             "e.g. IC-705/FT8/CTY.BIN=work/out/cty/CTY.BIN")
    if not Path(src).is_file():
        raise H.HarnessError(f"--card-file: {src} is not a file")
    return dest, Path(src)


class App:
    def __init__(self, dat: Path, eeprom: Path, out: Path, sd: Path | None = None,
                 card_files: dict[str, Path] | None = None):
        if sd and card_files:
            raise H.HarnessError("--card-file makes a new card image; it cannot be used with --sd "
                                 "(put the files into that image yourself)")
        self.sd = sd
        self.card_files = dict(card_files or {})
        self.dat_path = dat
        self.stock = dat.read_bytes()
        from .stock import Stock
        self.program = Stock(self.stock).program
        self.profile = H.detect_profile(self.program)
        self.eeprom = eeprom
        self.out = out
        self.lock = threading.Lock()                 # one job at a time
        self.job = {"name": None, "running": False, "log": [], "ok": None}
        self.selected: list[str] = []
        self.settings: dict[str, dict] = {}
        self.sd_build = False                        # the page's choice: the SD kind of build
        self.emu: testrun.Emulator | None = None
        self.emu_lock = threading.Lock()
        self.emu_running = False
        self.booting: testrun.Emulator | None = None  # the emulator of a start that has not finished
        self.stop_asked = False
        self.hold: dict | None = None                # a key or the finger held down: {"up", "left" (ms), "done"}
        self.last_seen = time.time()                 # the last time a page asked for the state or the screen
        self.screen: bytes | None = None             # the running emulator's screen (PNG)
        self.screen_png = STATE_DIR / "screen.png"
        STATE_DIR.mkdir(parents=True, exist_ok=True)
        self.trust_file = STATE_DIR / "trust.json"

    # ---- modules ----------------------------------------------------------------
    def modules(self) -> list[dict]:
        trust = self._trust()
        out = []
        for f in sorted((ROOT / "mods").rglob("module.toml")):
            d = f.parent
            try:
                m = H.Module.load(d)
                src = H.source_hash(d)
            except (H.HarnessError, OSError) as e:   # one unreadable module does not hide the others
                out.append({"path": str(d), "error": str(e)})
                continue
            builtin = any(d.resolve().is_relative_to(t.resolve()) for t in TRUSTED_DIRS)
            out.append({
                "id": m.id, "name": m.name, "version": m.version, "license": m.license,
                "description": m.raw.get("module", {}).get("description", ""),
                "permissions": m.permissions, "hooks": m.hooks, "resources": m.resources,
                "supports": m.supports, "path": str(d), "source_sha256": src,
                "forbidden": bool(set(m.permissions) & H.FORBIDDEN_PERMISSIONS),
                "builtin": builtin,
                "trusted": builtin or trust.get(f"{m.id}@{m.version}") == src,
                "settings": [{"key": s.key, "type": s.type, "label": s.label, "default": s.default,
                              "min": s.min, "max": s.max, "choices": s.choices} for s in m.settings],
                "tests": [t.get("name", "") for t in m.tests],
            })
        return out

    def _trust(self) -> dict:
        try:
            t = json.loads(self.trust_file.read_text(encoding="utf-8"))
            return t if isinstance(t, dict) else {}
        except (OSError, ValueError):
            return {}

    def trust(self, mid: str, version: str, src: str) -> None:
        if not all(isinstance(x, str) for x in (mid, version, src)):
            raise H.HarnessError("trust: id, version and source_sha256 must be text")
        t = self._trust()
        t[f"{mid}@{version}"] = src
        self.trust_file.write_text(json.dumps(t, indent=2), encoding="utf-8")

    # ---- state ------------------------------------------------------------------
    def state(self) -> dict:
        self.last_seen = time.time()

        def read(name):
            try:
                return json.loads((self.out / name).read_text(encoding="utf-8"))
            except (OSError, ValueError):
                return None
        return {
            "dat": str(self.dat_path), "profile": self.profile.id,
            "profile_name": self.profile.data["firmware"]["name"],
            "out": str(self.out), "selected": self.selected, "settings": self.settings,
            "sd_build": self.sd_build, "sd": str(self.sd) if self.sd else None,
            "card_files": sorted(self.card_files),
            "job": self.job, "report": read("report.json"), "verify": read("verify.json"),
            "verified": read("verified.json"), "emulator": self.emu is not None,
            "frames": self.frames,                   # screens made so far (it counts on while a key is held)
        }

    def screen_bytes(self) -> bytes | None:
        self.last_seen = time.time()
        return self.screen

    def set_settings(self, given: dict) -> None:
        """{module id: {key: value}} from the page, checked at once against what
        each module declares (a wrong value would fail the build much later)."""
        if not isinstance(given, dict) or not all(isinstance(v, dict) for v in given.values()):
            raise H.HarnessError("settings: expected {module id: {key: value}}")
        mods = {m["id"]: m for m in self.modules() if "id" in m}
        for mid, values in given.items():
            if mid not in mods:
                raise H.HarnessError(f"settings: module {mid} not found")
            known = {s["key"]: s for s in mods[mid]["settings"]}
            for key, value in values.items():
                if key not in known:
                    raise H.HarnessError(f"{mid}: unknown setting {key!r}")
                s = known[key]
                H.Setting(s["key"], s["type"], s["default"], s["label"], s["min"], s["max"], s["choices"]).check(value)
        self.settings = {str(k): dict(v) for k, v in given.items()}

    # ---- jobs -------------------------------------------------------------------
    def start_job(self, name: str, fn) -> None:
        if not self.lock.acquire(blocking=False):
            raise H.HarnessError(f"busy: {self.job['name']} is running")
        self.job = {"name": name, "running": True, "log": [f"{time.strftime('%H:%M:%S')} {name} started"], "ok": None}

        def run():
            try:
                fn()
                self.job["ok"] = True
                self.job["log"].append(f"{time.strftime('%H:%M:%S')} {name} finished")
            except Exception as e:                  # shown in the UI
                self.job["ok"] = False
                self.job["log"].append(f"{name} failed: {e}")
                if not isinstance(e, H.HarnessError):
                    self.job["log"].append(traceback.format_exc())
            finally:
                self.job["running"] = False
                self.lock.release()
        threading.Thread(target=run, daemon=True).start()

    def _chosen(self) -> list[Path]:
        mods = {m["id"]: m for m in self.modules() if "id" in m}
        paths = []
        for mid in self.selected:
            m = mods.get(mid)
            if m is None:
                raise H.HarnessError(f"module {mid} not found")
            if m["forbidden"]:
                raise H.HarnessError(f"{mid}: changes the transmit range (tx.range); never built")
            if not m["trusted"]:
                raise H.HarnessError(f"{mid}: not trusted yet; review its source and permissions first")
            paths.append(Path(m["path"]))
        if not paths:
            raise H.HarnessError("choose at least one module")
        return paths

    def _own_out(self) -> None:
        """A build empties the build directory first: only a directory that a
        build made (or an empty one) is taken, never one with other files."""
        o = self.out
        if o.exists() and (not o.is_dir() or (any(o.iterdir()) and not (o / "obj").is_dir()
                                              and not (o / "report.json").exists())):
            raise H.HarnessError(f"{o} holds other files, and a build empties its directory: "
                                 "give an empty or a new directory with --out")

    def build(self, sd: bool | None = None) -> None:
        if sd is not None:
            self.sd_build = bool(sd)
        sd = self.sd_build
        paths = self._chosen()
        self._own_out()

        def job():
            # inside the job (one at a time): a build asked for while another job runs
            # must not stop its emulator or remove the files it works on
            self.stop_emulator()
            if self.out.exists():
                shutil.rmtree(self.out)
            H.set_pin_log(False)
            H.set_keep_loader(False)
            H.set_loader_setup(None)
            H.set_cfw(None)                                  # a web UI build has no version ("dev") and a new stamp
            if sd:
                from . import split
                res = split.build_split(self.program, paths, self.settings, self.out, sd=True)
            else:
                res = H.build(self.program, paths, self.settings, self.out)
            rep = H.write_outputs(res, self.stock, self.out)
            self.job["log"].append(f"payload {rep['payload']['bytes']} / {rep['payload']['limit']} bytes")
            for m in rep.get("sd_modules", []):
                self.job["log"].append(f"card file IC-705/MODS/{m['file']}: {m['id']}, code {m['sizes']['code_bytes']} B, "
                                       f"RAM {m['sizes']['ram_bytes']} B")
        self.start_job("build", job)

    def _report(self) -> dict:
        try:
            return json.loads((self.out / "report.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            raise H.HarnessError("build first") from None

    def verify(self) -> None:
        from . import verify as V
        sd = bool(self._report().get("split", {}).get("sd"))

        def job():
            self.stop_emulator()
            self.job["log"].append("an SD build: one boot with the card and one more for each module, with its tests "
                                   "(some minutes)" if sd else "booting the build in the emulator and checking it "
                                   "(about 40 s the first time, about 15 s once booted)")
            res = V.verify(self.out, self.stock, self.eeprom, self.card_files if sd else None)
            for c in res["checks"]:
                self.job["log"].append(f"{'PASS' if c['passed'] else 'FAIL'} {c['name']} {c['detail']}")
            if not res["passed"]:
                raise H.HarnessError("some checks failed (see the report)")
        self.start_job("verify", job)

    def export(self, name: str) -> dict:
        if self.job["running"]:                      # the files may be half written
            raise H.HarnessError(f"busy: {self.job['name']} is running")
        ver = self.state()["verified"]
        mod_dat = self.out / json.loads((self.out / "report.json").read_text(encoding="utf-8")).get(
            "mod_dat_file", "mod.plain.dat")
        if not ver or not mod_dat.exists():
            raise H.HarnessError("verify the build first")
        if hashlib.sha256(mod_dat.read_bytes()).hexdigest() != ver["mod_dat_sha256"]:
            raise H.HarnessError(f"{mod_dat.name} changed after verification; verify again")
        report = self._report()
        card = {}                                    # an SD build: the module files that verify checked
        if report.get("split", {}).get("sd"):
            for m in report.get("sd_modules", []):
                data = (self.out / "MODS" / m["file"]).read_bytes()
                if hashlib.sha256(data).hexdigest() != m["sha256"]:
                    raise H.HarnessError(f"MODS/{m['file']} changed after verification; build and verify again")
                card[m["file"]] = data
            card["LIST.TXT"] = (self.out / "MODS" / "LIST.TXT").read_bytes()
            want = report["split"].get("updater_file")
            if want:                                 # the updater's code, read back after an app (the IC-9700)
                data = (self.out / "MODS" / "FWUPDATE.BIN").read_bytes()
                if hashlib.sha256(data).hexdigest() != want:
                    raise H.HarnessError("MODS/FWUPDATE.BIN changed after verification; build and verify again")
                card["FWUPDATE.BIN"] = data
        safe = "".join(c for c in name if c.isascii() and (c.isalnum() or c in "-_"))[:40] or "mod"
        dest = ROOT / "work" / "export" / safe
        dest.mkdir(parents=True, exist_ok=True)
        base = self.dat_path.stem
        shutil.copyfile(mod_dat, dest / f"{base}_{mod_dat.name}")
        shutil.copyfile(self.out / "report.md", dest / "report.md")
        if (dest / "MODS").is_dir():                 # of an earlier export under this name
            shutil.rmtree(dest / "MODS")
        if card:
            (dest / "MODS").mkdir()
            for n, data in card.items():
                (dest / "MODS" / n).write_bytes(data)
        return {"dir": str(dest), "files": sorted(p.relative_to(dest).as_posix() for p in dest.rglob("*") if p.is_file())}

    # ---- emulator ---------------------------------------------------------------
    def _card(self) -> Path | None:
        """The card of the emulator: the image given with --sd as it is; else,
        for an SD build or with --card-file, a new image (4 GiB sparse) with
        the build's IC-705/MODS and the given files."""
        sd_build = bool(self._report().get("split", {}).get("sd"))
        if self.sd:
            if sd_build:
                self.job["log"].append(f"the card is {self.sd} as it is: the module files of this SD build "
                                       "(MODS) are not copied to it")
            return self.sd
        files = {}
        if sd_build:
            for f in sorted((self.out / "MODS").iterdir()):
                if f.is_file():
                    files[f"IC-705/MODS/{f.name}"] = f.read_bytes()
        for dest, src in self.card_files.items():
            files[dest] = src.read_bytes()
        if not files:
            return None
        from .verify import _make_card
        (self.out / "cards").mkdir(exist_ok=True)
        self.job["log"].append("card: " + ", ".join(sorted(files)))
        return _make_card(self.out / "cards" / "ui.img", files)

    def start_emulator(self) -> None:
        if not (self.out / "flash_b.bin").exists():
            raise H.HarnessError("build first")

        def job():
            self.stop_emulator()
            self.stop_asked = False
            sd = self._card()
            emu = self.booting = testrun.Emulator()
            try:
                self.job["log"].append("booting the build with the card (about 30 s)" if sd else
                                       "booting the build (about 30 s the first time, a few seconds once booted)")
                testrun.ensure_boot(emu, self.out, self.eeprom, self.out / "part_a.img", sd)
            except BaseException as e:               # no emulator process is left behind
                self.booting = None
                emu.close()
                if self.stop_asked and isinstance(e, H.HarnessError):
                    raise H.HarnessError("stopped while booting") from None
                raise
            with self.emu_lock:
                self.booting = None
                self.screen = None
                self.last_seen = time.time()
                self.emu = emu
                self.emu_running = True
            threading.Thread(target=self._emu_loop, args=(emu,), daemon=True).start()
        self.start_job("emulator", job)

    def _emu_loop(self, emu: testrun.Emulator) -> None:
        paused = False
        while self.emu is emu and self.emu_running:
            if time.time() - self.last_seen > IDLE_PAUSE_S:
                # the page is closed: do not keep a processor busy; it goes on when a page asks again
                if not paused:
                    self.job["log"].append(f"{time.strftime('%H:%M:%S')} emulator waits: no page has asked for "
                                           f"{IDLE_PAUSE_S:.0f} s")
                paused = True
                time.sleep(0.2)
                continue
            paused = False
            with self.emu_lock:
                if self.emu is not emu:
                    break
                try:
                    hold = self.hold
                    ms = min(50.0, hold["left"]) if hold else 50.0
                    emu(cmd="run", ms=ms)
                    if hold:                         # the hold is counted in emulated time
                        hold["left"] -= ms
                        if hold["left"] <= 0:
                            self._let_go(emu)
                    emu(cmd="screen", png=str(self.screen_png))
                    self.screen = self.screen_png.read_bytes()     # whole frames only for the page
                    self.frames += 1
                except (H.HarnessError, OSError) as e:
                    # the process ended or the emulation stopped: not "running" any more
                    self.job["log"].append(f"{time.strftime('%H:%M:%S')} emulator stopped: {e}")
                    self.emu_running = False
                    self.emu = None
                    self._drop_hold()
                    emu.close()
            time.sleep(0.01)

    frames = 0                                       # screens made by the loop (for tests)

    def _let_go(self, emu: testrun.Emulator) -> None:
        """End the hold: the key or the finger up (called with emu_lock held)."""
        hold, self.hold = self.hold, None
        if hold:
            try:
                emu(**hold["up"])
            finally:
                hold["done"].set()

    def _drop_hold(self) -> None:
        hold, self.hold = self.hold, None
        if hold:
            hold["done"].set()

    def emu_hold(self, down: dict, up: dict, ms: float) -> None:
        """A key press or a touch of `ms` emulated milliseconds: down here, then
        the emulator's loop goes on running (and showing the screen) and lets
        go when the time is over. The lock is never held longer than one
        slice. A second press while one is held lets the first go at once.
        Returns when it was let go."""
        self.last_seen = time.time()
        done = threading.Event()
        with self.emu_lock:
            emu = self.emu
            if emu is None or not self.emu_running:
                raise H.HarnessError("emulator not running")
            self._let_go(emu)                        # whatever is still held
            emu(**down)
            self.hold = {"up": up, "left": float(ms), "done": done}
        done.wait(timeout=120 + ms / 10)             # (a slow machine: the loop lets go in any case)

    def emu_cmd(self, **a) -> dict:
        self.last_seen = time.time()
        with self.emu_lock:
            if self.emu is None:
                raise H.HarnessError("emulator not running")
            return self.emu(**a)

    def emu_audio(self, path: str, lead_ms: float = 0.0, level: float = 1.0) -> dict:
        """Receive audio from now on: a mono 16-bit WAV (as the test step
        audio_wav). Only a file under work/, tests/ or mods/ of this repository."""
        if not isinstance(path, str) or not path:
            raise H.HarnessError("path: expected a WAV file under " + ", ".join(AUDIO_DIRS))
        f = (ROOT / path).resolve()
        if not any(f.is_relative_to((ROOT / d).resolve()) for d in AUDIO_DIRS) or f.suffix.lower() != ".wav":
            raise H.HarnessError("path: only a .wav file under " + ", ".join(f"{d}/" for d in AUDIO_DIRS)
                                 + " of the repository")
        if not f.is_file():
            raise H.HarnessError(f"{path}: no such file")
        if self.emu is None:
            raise H.HarnessError("emulator not running")
        from array import array
        import wave
        from tools import emulator
        wav_to_samples = emulator.load("rza1h.ssif").wav_to_samples
        try:
            samples = wav_to_samples(f, 48000, level)
        except (wave.Error, EOFError, ValueError) as e:
            raise H.HarnessError(f"{path}: not a mono 16-bit WAV ({e})") from None
        (self.out / "tests").mkdir(exist_ok=True)
        s32 = self.out / "tests" / "ui_rx.s32"
        s32.write_bytes(array("i", samples).tobytes())
        r = self.emu_cmd(cmd="audio", file=str(s32), lead_ms=lead_ms)
        return {"samples": r.get("samples"), "seconds": round(len(samples) / 48000, 2)}

    def stop_emulator(self) -> None:
        self.emu_running = False
        self.stop_asked = True
        booting = self.booting
        if booting is not None:                      # a start in progress: end its process, the job reports it
            booting.p.kill()
        with self.emu_lock:
            if self.emu is not None:
                try:
                    self._let_go(self.emu)           # no key left down (also if the process were kept)
                except H.HarnessError:
                    pass
                self.emu.close()
                self.emu = None
            self._drop_hold()


def _number(body: dict, key: str, default, lo: float, hi: float) -> float:
    v = body.get(key, default)
    if isinstance(v, bool) or not isinstance(v, (int, float)) or math.isnan(v) or not lo <= v <= hi:
        raise ValueError(f"{key}: expected a number from {lo} to {hi}")
    return v


def make_handler(app: App, token: str):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):            # keep the console quiet
            pass

        def _send(self, code, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")     # the token is in the page's URL
            self.end_headers()
            self.wfile.write(body)

        def _json(self, obj, code=HTTPStatus.OK) -> None:
            self._send(code, json.dumps(obj, ensure_ascii=False).encode("utf-8"), "application/json; charset=utf-8")

        def _authorised(self) -> bool:
            q = parse_qs(urlparse(self.path).query)
            given = (self.headers.get("X-Token"), q.get("t", [None])[0])
            return any(g is not None and secrets.compare_digest(g.encode("utf-8", "replace"), token.encode())
                       for g in given)

        def do_GET(self):
            try:
                self._get()
            except ConnectionError:                   # the page went away
                pass
            except Exception as e:                    # answered, so that the page can show it
                self._json({"error": f"{type(e).__name__}: {e}"}, HTTPStatus.INTERNAL_SERVER_ERROR)

        def _get(self):
            path = urlparse(self.path).path
            if path in ("/", "/index.html"):
                if not self._authorised():
                    return self._send(HTTPStatus.FORBIDDEN, b"missing token (use the URL printed at start)", "text/plain")
                return self._send(HTTPStatus.OK, (WEB / "index.html").read_bytes(), "text/html; charset=utf-8")
            if not self._authorised():
                return self._json({"error": "forbidden"}, HTTPStatus.FORBIDDEN)
            if path == "/api/state":
                return self._json(app.state())
            if path == "/api/modules":
                return self._json(app.modules())
            if path == "/api/screen.png":
                png = app.screen_bytes()
                if png:
                    return self._send(HTTPStatus.OK, png, "image/png")
                return self._json({"error": "no screen"}, HTTPStatus.NOT_FOUND)
            if path == "/api/report.md":
                f = app.out / "report.md"
                return self._send(HTTPStatus.OK, f.read_bytes() if f.exists() else b"", "text/plain; charset=utf-8")
            return self._json({"error": "not found"}, HTTPStatus.NOT_FOUND)

        def do_POST(self):
            try:
                self._post()
            except ConnectionError:                   # the page went away
                pass
            except Exception as e:                    # answered, so that the page can show it
                self._json({"error": f"{type(e).__name__}: {e}"}, HTTPStatus.INTERNAL_SERVER_ERROR)

        def _post(self):
            if not self._authorised():
                return self._json({"error": "forbidden"}, HTTPStatus.FORBIDDEN)
            try:
                n = int(self.headers.get("Content-Length") or 0)
            except ValueError:
                n = -1
            if not 0 <= n <= MAX_BODY:
                self.close_connection = True          # the body is not read
                return self._json({"error": "bad Content-Length"}, HTTPStatus.BAD_REQUEST)
            try:
                body = json.loads(self.rfile.read(n) or b"{}")
            except ValueError:
                return self._json({"error": "bad json"}, HTTPStatus.BAD_REQUEST)
            if not isinstance(body, dict):
                return self._json({"error": "the body must be a JSON object"}, HTTPStatus.BAD_REQUEST)
            path = urlparse(self.path).path
            try:
                if path == "/api/select":
                    ids = body.get("ids", [])
                    if not isinstance(ids, list) or not all(isinstance(x, str) for x in ids):
                        raise ValueError("ids: expected a list of module ids")
                    app.selected = list(dict.fromkeys(ids))
                    return self._json({"ok": True})
                if path == "/api/settings":
                    app.set_settings(body.get("settings", {}))
                    return self._json({"ok": True})
                if path == "/api/trust":
                    app.trust(body["id"], body["version"], body["source_sha256"])
                    return self._json({"ok": True})
                if path == "/api/build":
                    app.build(bool(body["sd"]) if "sd" in body else None)
                    return self._json({"ok": True})
                if path == "/api/verify":
                    app.verify()
                    return self._json({"ok": True})
                if path == "/api/export":
                    return self._json({"ok": True, **app.export(str(body.get("name", "mod")))})
                if path == "/api/emu/start":
                    app.start_emulator()
                    return self._json({"ok": True})
                if path == "/api/emu/stop":
                    app.stop_emulator()
                    return self._json({"ok": True})
                if path == "/api/emu/key":
                    app.emu_hold({"cmd": "key_down", "name": str(body["name"])}, {"cmd": "key_up"},
                                 _number(body, "ms", 150, 1, MAX_HOLD_MS))
                    return self._json({"ok": True})
                if path == "/api/emu/touch":
                    app.emu_hold({"cmd": "touch_down", "x": int(_number(body, "x", None, 0, 479)),
                                  "y": int(_number(body, "y", None, 0, 271))}, {"cmd": "touch_up"},
                                 _number(body, "ms", 100, 1, MAX_HOLD_MS))
                    return self._json({"ok": True})
                if path == "/api/emu/dial":
                    if body.get("name") not in DIALS:
                        raise ValueError(f"name: expected one of {list(DIALS)}")
                    app.emu_cmd(cmd="dial", name=body["name"], steps=int(_number(body, "steps", None, -100, 100)))
                    return self._json({"ok": True})
                if path == "/api/emu/gps":
                    # degrees, + = north / east (the emulated receiver, tools/rza1h/peers.py GpsPeer)
                    a = {"fix": body.get("fix", True)}
                    if not isinstance(a["fix"], bool):
                        raise ValueError("fix: expected true or false")
                    if a["fix"] or "lat" in body or "lon" in body:
                        a["lat"] = float(_number(body, "lat", None, -90, 90))
                        a["lon"] = float(_number(body, "lon", None, -180, 180))
                    if body.get("pc_time") is True:   # the receiver's clock = this PC's clock (UTC), from now on
                        now = datetime.datetime.now(datetime.timezone.utc)
                        a["utc"] = [now.year, now.month, now.day, now.hour, now.minute, now.second]
                    r = app.emu_cmd(cmd="gps", **a)
                    return self._json({"ok": True, "fix": r.get("fix"), "lat": r.get("lat"), "lon": r.get("lon")})
                if path == "/api/emu/audio":
                    return self._json({"ok": True, **app.emu_audio(body.get("path"), _number(body, "lead_ms", 0, 0, 60_000),
                                                                   _number(body, "level", 1.0, 0, 4))})
                return self._json({"error": "not found"}, HTTPStatus.NOT_FOUND)
            except KeyError as e:
                return self._json({"error": f"missing {e}"}, HTTPStatus.BAD_REQUEST)
            except (H.HarnessError, ValueError) as e:
                return self._json({"error": str(e)}, HTTPStatus.BAD_REQUEST)
    return Handler


def make_server(app: App, token: str, port: int) -> ThreadingHTTPServer:
    """The server: on this PC's loopback address only, never on the network."""
    return ThreadingHTTPServer(("127.0.0.1", port), make_handler(app, token))


def serve(dat: Path, eeprom: Path, out: Path, port: int = 8705, open_browser: bool = True,
          sd: Path | None = None, card_files: dict[str, Path] | None = None) -> None:
    # the emulator's service runs from the emulator's own folder: hand it absolute paths
    eeprom, out = Path(eeprom).resolve(), Path(out).resolve()
    sd = Path(sd).resolve() if sd is not None else None
    app = App(dat, eeprom, out, sd, card_files)
    token = secrets.token_urlsafe(16)
    srv = make_server(app, token, port)
    url = f"http://127.0.0.1:{srv.server_address[1]}/?t={token}"
    print(f"IC-705 module harness: {url}  (firmware {app.profile.id}; Ctrl+C to stop)", flush=True)
    if open_browser:
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        app.stop_emulator()
        srv.server_close()
