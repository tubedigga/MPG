#!/usr/bin/env python3
"""Write small demo WAVs into packaging/card-extras/MPG/samples/."""
from __future__ import annotations

import math
import struct
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "packaging" / "card-extras" / "MPG" / "samples"


def write_mono(path: Path, samples: list[float], rate: int = 44100) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "w") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        frames = b"".join(struct.pack("<h", max(-32767, min(32767, int(s * 32767)))) for s in samples)
        w.writeframes(frames)


def kick(rate: int = 44100) -> list[float]:
    n = int(rate * 0.7)
    out = []
    for i in range(n):
        t = i / rate
        env = math.exp(-t * 9.0)
        click = math.exp(-t * 140.0) * math.sin(2 * math.pi * 1600 * t) * 0.35
        body = math.sin(2 * math.pi * (58 * math.exp(-t * 5.0) + 38) * t) * env
        out.append(0.9 * body + click)
    return out


def glitch(rate: int = 44100) -> list[float]:
    n = rate
    out = []
    for i in range(n):
        t = i / rate
        env = math.exp(-t * 3.5)
        carrier = 180 + 90 * math.sin(2 * math.pi * 6 * t)
        mod = math.sin(2 * math.pi * 48 * t) * (30 + 180 * math.exp(-t * 4))
        tone = math.sin(2 * math.pi * carrier * t + mod) * env
        noise = (((i * 1103515245 + 12345) & 0xFFFF) / 32768.0 - 1.0) * math.exp(-t * 14) * 0.3
        out.append(0.55 * tone + noise)
    return out


def main() -> None:
    write_mono(OUT / "pad1_kick.wav", kick())
    write_mono(OUT / "pad2_glitch.wav", glitch())
    (OUT / "README.txt").write_text(
        "Sample Glitch optional demos\n"
        "============================\n"
        "These land at MPG/samples/ on the card (created if missing).\n"
        "The app also browses stock Samples/ and samples/ folders.\n"
        "Drop your own WAV/AIFF anywhere under those trees.\n"
    )
    print(f"Wrote demos under {OUT}")


if __name__ == "__main__":
    main()
