#!/usr/bin/env python3
"""Makes the Microsoft Store listing's pictures (Partner Center > Store listings > Store logos), from the application
icon packaging/macos/icon/icon.png, into packaging/windows/store-art/:

    poster-720x1080.png   9:16 poster art (the main logo on Windows 10/11, needed on Xbox)
    box-1080x1080.png     1:1 box art
    tile-300x300.png, tile-150x150.png, tile-71x71.png   the app tile icons

    python packaging/windows/make_store_art.py      # needs Pillow; the name is set in Georgia Bold (Windows' fonts)

The icon is drawn at 1024 px, so the larger sizes Partner Center also offers (1440x2160, 2160x2160) are left out: either
size is accepted.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "packaging/macos/icon/icon.png"
OUT = ROOT / "packaging/windows/store-art"
NAVY, CREAM, SOFT = (44, 52, 88), (247, 243, 234), (190, 196, 220)
FONTS = Path("C:/Windows/Fonts")


def font(names, size):
    for n in names:
        for d in (FONTS, Path("/Library/Fonts"), Path("/System/Library/Fonts/Supplemental")):
            if (d / n).exists():
                return ImageFont.truetype(str(d / n), size)
    raise SystemExit(f"none of the fonts {names} was found")


def background(w, h):  # navy, a little lighter at the top
    img = Image.new("RGBA", (w, h))
    px = ImageDraw.Draw(img)
    for y in range(h):
        f = y / (h - 1)
        px.line([(0, y), (w, y)], fill=tuple(int(c * (1.12 - 0.17 * f)) for c in NAVY) + (255,))
    return img


def text_centered(img, y, text, fnt, fill):
    d = ImageDraw.Draw(img)
    x0, _, x1, _ = d.textbbox((0, 0), text, font=fnt)
    d.text(((img.width - (x1 - x0)) / 2 - x0, y), text, font=fnt, fill=fill)


icon = Image.open(SRC).convert("RGBA")          # the plate with its shadow, on transparency
plate = icon.crop((72, 72, 952, 952))           # the plate filling its square (as the Windows icon)
OUT.mkdir(exist_ok=True)

poster = background(720, 1080)
size = 520
poster.alpha_composite(icon.resize((size, size), Image.LANCZOS), ((720 - size) // 2, 170))
text_centered(poster, 720, "ManimCpp", font(["georgiab.ttf", "Georgia Bold.ttf"], 96), CREAM)
text_centered(poster, 850, "Manim animations, live", font(["segoeui.ttf", "georgia.ttf", "Georgia.ttf"], 40), SOFT)
poster.convert("RGB").save(OUT / "poster-720x1080.png")

box = background(1080, 1080)
size = 760
box.alpha_composite(icon.resize((size, size), Image.LANCZOS), ((1080 - size) // 2, (1080 - size) // 2))
box.convert("RGB").save(OUT / "box-1080x1080.png")

for s in (300, 150, 71):
    plate.resize((s, s), Image.LANCZOS).save(OUT / f"tile-{s}x{s}.png")
print(f"wrote {len(list(OUT.glob('*.png')))} pictures to {OUT}")
