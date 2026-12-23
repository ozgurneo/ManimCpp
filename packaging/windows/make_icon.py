#!/usr/bin/env python3
"""Makes packaging/windows/icon.ico, the Windows icon of manimcpp.exe and of the installer, and the pictures of the
Microsoft Store package (packaging/windows/msix/*.png, for make_msix.py), from the application icon
packaging/macos/icon/icon.png (the 1024 px drawing of packaging/macos/icon/make_icon.swift).

    python packaging/windows/make_icon.py        # needs Pillow (pip install pillow)

Run it only when the drawing changes; the .ico and the .png files are committed. The macOS icon has its rounded plate
in a square with a margin; a Windows icon fills its square, so the plate (with a little of its shadow) becomes the
whole icon, in the sizes Windows uses from the Start menu down to the title bar.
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

# The Store package: the tiles of the Start menu and the Store, and the icon of the taskbar and the title bar in the
# sizes Windows asks for (targetsize; "altform-unplated" is the same without a plate behind it: the icon has its own)
MSIX = ROOT / "packaging/windows/msix"
MSIX.mkdir(exist_ok=True)
def square(size, name):
    image.resize((size, size), Image.LANCZOS).save(MSIX / name)
def wide(w, h, name, icon):  # the icon in the middle of a transparent tile
    tile = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    tile.alpha_composite(image.resize((icon, icon), Image.LANCZOS), ((w - icon) // 2, (h - icon) // 2))
    tile.save(MSIX / name)
square(44, "Square44x44Logo.png")
for s in (16, 24, 32, 48, 256):
    square(s, f"Square44x44Logo.targetsize-{s}.png")
    square(s, f"Square44x44Logo.targetsize-{s}_altform-unplated.png")
wide(71, 71, "SmallTile.png", 56)
wide(150, 150, "Square150x150Logo.png", 110)
wide(310, 150, "Wide310x150Logo.png", 110)
square(50, "StoreLogo.png")
print(f"wrote {len(list(MSIX.glob('*.png')))} pictures to {MSIX}")
