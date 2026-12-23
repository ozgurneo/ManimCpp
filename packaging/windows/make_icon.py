#!/usr/bin/env python3
"""Makes packaging/windows/icon.ico, the Windows icon of manimcpp.exe and of the installer, from the application icon
packaging/macos/icon/icon.png (the 1024 px drawing of packaging/macos/icon/make_icon.swift).

    python packaging/windows/make_icon.py        # needs Pillow (pip install pillow)

Run it only when the drawing changes; the .ico is committed. The macOS icon has its rounded plate in a square with a
margin; a Windows icon fills its square, so the plate (with a little of its shadow) becomes the whole icon, in the
sizes Windows uses from the Start menu down to the title bar.
"""
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "packaging/macos/icon/icon.png"
OUT = ROOT / "packaging/windows/icon.ico"
SIZES = [256, 128, 64, 48, 40, 32, 24, 20, 16]

image = Image.open(SRC).convert("RGBA").crop((72, 72, 952, 952))  # the plate is at 100..924 of 1024
frames = [image.resize((s, s), Image.LANCZOS) for s in SIZES]
frames[0].save(OUT, format="ICO", sizes=[(s, s) for s in SIZES], append_images=frames[1:], bitmap_format="bmp")
print(f"wrote {OUT} ({OUT.stat().st_size} bytes, {len(SIZES)} sizes)")
