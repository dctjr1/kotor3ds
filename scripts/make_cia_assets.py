#!/usr/bin/env python3
"""
make_cia_assets.py — Generates clean-room 3DS HOME Menu Banner (256x128 PNG),
Icon (48x48 PNG), and stereo 16-bit PCM Jingle (jingle.wav) for bannertool/makerom.
"""

import math
import os
import struct
import sys
import wave
from PIL import Image, ImageDraw


def generate_icon(path: str) -> None:
    img = Image.new("RGBA", (48, 48), (11, 15, 28, 255))
    d = ImageDraw.Draw(img)
    # Crimson & gold Old Republic emblem border + twin crossed blades
    d.rectangle([1, 1, 46, 46], outline=(186, 48, 42, 255), width=2)
    d.rectangle([4, 4, 43, 43], outline=(230, 182, 74, 255), width=1)
    # Crossed cyan & crimson blades
    d.line([10, 38, 37, 10], fill=(70, 210, 255, 255), width=4)
    d.line([10, 38, 37, 10], fill=(230, 250, 255, 255), width=2)
    d.line([38, 38, 11, 10], fill=(235, 55, 50, 255), width=4)
    d.line([38, 38, 11, 10], fill=(255, 220, 220, 255), width=2)
    # Gold K badge at center
    d.ellipse([18, 18, 29, 29], fill=(22, 26, 42, 255), outline=(240, 192, 82, 255))
    img.save(path)


def generate_banner(path: str) -> None:
    img = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # Rounded space card background
    d.rounded_rectangle([8, 8, 247, 119], radius=12, fill=(14, 18, 34, 245), outline=(228, 178, 68, 255), width=3)
    d.rounded_rectangle([14, 14, 241, 113], radius=8, outline=(172, 42, 38, 255), width=2)

    # Decorative starfield dots
    for i in range(28):
        sx = 22 + (i * 37) % 210
        sy = 20 + (i * 53) % 86
        d.point((sx, sy), fill=(210, 225, 255, 200))

    # Stylized horizontal lightsaber accent bar
    d.rectangle([28, 66, 62, 70], fill=(170, 176, 186, 255))
    d.rectangle([62, 67, 228, 69], fill=(95, 220, 255, 255))

    # Crisp vector block lettering: "KOTOR  N3DS"
    d.text((48, 32), "K O T O R   N 3 D S", fill=(245, 202, 88, 255))
    d.text((44, 82), "ODYSSEY ENGINE PORT", fill=(195, 212, 235, 255))
    img.save(path)


def generate_jingle(path: str) -> None:
    # 1.2s stereo 22050 Hz clean sci-fi fifth chord chime (well under 3DS 3-second banner limit)
    rate = 22050
    duration = 1.2
    n_samples = int(rate * duration)
    freqs = [293.66, 440.0, 587.33, 880.0]  # D4 - A4 - D5 - A5 open fifth fanfare

    frames = bytearray()
    for i in range(n_samples):
        t = i / rate
        env = math.exp(-2.6 * t) * min(1.0, t / 0.025)
        sample = 0.0
        for idx, f in enumerate(freqs):
            onset = idx * 0.07
            if t >= onset:
                lt = t - onset
                lenv = math.exp(-2.4 * lt) * min(1.0, lt / 0.015)
                sample += (0.22 / (1 + 0.3 * idx)) * lenv * math.sin(2.0 * math.pi * f * lt)
        val = max(-32000, min(32000, int(sample * env * 32767)))
        frames += struct.pack("<hh", val, val)

    with wave.open(path, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        wf.writeframes(bytes(frames))


def main() -> int:
    out_dir = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out_dir, exist_ok=True)
    generate_icon(os.path.join(out_dir, "icon.png"))
    generate_banner(os.path.join(out_dir, "banner.png"))
    generate_jingle(os.path.join(out_dir, "jingle.wav"))
    print(f"Generated clean-room CIA banner, icon, and jingle in {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
