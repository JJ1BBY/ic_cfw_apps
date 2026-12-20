"""FT8 / FT4 test signals and decoding on the PC (MIT), for emulator tests
(emu_unicorn/modtest.py) and others. Uses the host tools built by
`python -m tools.ft8host.build` (work/bin/gen_ft8, decode_ft8; ft8_lib, MIT).

    from tools.ft8host import signals
    rx = signals.slot([("CQ JA1ABC PM95", 1200, 0.3)], ft4=False)   # 48 kHz, 24-bit
    t.audio_rx(rx, lead=0.5)                                         # 0.5 s into the slot
    ...
    signals.decode(t.tx_audio(), ft4=False)        # ['000000 +16.0 +0.64 1500 ~  CQ ...']

Levels: `amplitude` is the peak of each signal (1.0 = full scale), `noise`
the standard deviation of white noise at 12 kHz; the SNR in the usual 2500 Hz
bandwidth is then about 10 log10((a^2 / 2) / (noise^2 / 6000 * 2500)), e.g.
a = 0.3, noise = 0.02 -> 24.3 dB (as measured through the radio's path).
"""

from __future__ import annotations

import subprocess
import tempfile
import wave
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "work" / "bin"


def _exe(name: str) -> str:
    p = BIN / (name + ".exe")
    if not p.exists():
        p = BIN / name
    if not p.exists():
        raise FileNotFoundError(f"{p}: run python -m tools.ft8host.build first")
    return str(p)


def message(text: str, hz: float, ft4: bool = False) -> np.ndarray:
    """One FT8/FT4 signal at 12 kHz, peak 1.0, without the silence around it."""
    with tempfile.TemporaryDirectory() as d:
        path = Path(d) / "m.wav"
        subprocess.run([_exe("gen_ft8"), text, str(path), str(hz)] + (["-ft4"] if ft4 else []),
                       capture_output=True, check=True)
        with wave.open(str(path)) as w:
            x = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(float)
    nz = np.flatnonzero(np.abs(x) > 0)
    x = x[nz[0]:nz[-1] + 1]
    return x / np.abs(x).max()


def slot(messages, ft4: bool = False, noise: float = 0.02, seed: int = 1, seconds: float | None = None) -> list[int]:
    """Signals [(text, hz, amplitude), ...] starting together, plus white noise,
    as signed 24-bit samples at 48 kHz (the radio's receive path, SSIF0 word 0).
    Length: one slot (15 s / 7.5 s) unless `seconds` is given."""
    fs = 12000
    n = int(fs * (seconds if seconds is not None else (7.5 if ft4 else 15.0)))
    mix = np.zeros(n)
    for text, hz, a in messages:
        x = message(text, hz, ft4)[:n]
        mix[:len(x)] += a * x
    mix += np.random.default_rng(seed).normal(0, noise, n)
    y = np.interp(np.arange(n * 4) / 4, np.arange(n), mix)          # 12 -> 48 kHz
    return [int(v) for v in np.clip(y * (1 << 23) * 0.5, -(1 << 23), (1 << 23) - 1)]


def decode(samples48k, ft4: bool = False) -> list[str]:
    """Decode transmit audio (signed 24-bit at 48 kHz, e.g. ModTest.tx_audio())
    on the PC. Returns ft8_lib's decode lines (… SNR DT Hz ~ text); [] if
    there is no audio."""
    r = np.asarray(samples48k, dtype=np.int64)
    nz = np.flatnonzero(r)
    if not len(nz):
        return []
    x = r[int(nz[0]) % 6::6] >> 8                                    # 8 kHz, 16-bit
    with tempfile.TemporaryDirectory() as d:
        path = Path(d) / "tx.wav"
        with wave.open(str(path), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(8000)
            w.writeframes(np.clip(x[:8000 * (8 if ft4 else 15)], -32768, 32767).astype("<i2").tobytes())
        out = subprocess.run([_exe("decode_ft8")] + (["-ft4"] if ft4 else []) + [str(path)],
                             capture_output=True, text=True).stdout
    return [line for line in out.splitlines() if "~" in line]


def text_of(line: str) -> str:
    """The message of a decode line."""
    return line.split("~", 1)[1].strip() if "~" in line else ""
