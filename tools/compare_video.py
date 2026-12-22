#!/usr/bin/env python3
"""Compares a Manim script, imported by manimcpp, with a video Manim rendered from it.

    python tools/compare_video.py script.py video.mp4 [--times 0 2.5 5] [--count 5] [--out media/compare_video]

For each time: the frame of the video (ffmpeg) next to `manimcpp frame` of the imported project, and the share
of the drawn pixels that differ. Side-by-side images (Manim | ManimCpp | difference) go to the output folder.
Needs ffmpeg / ffprobe on PATH, numpy and Pillow.
"""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent


def run(cmd):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("script")
    ap.add_argument("video")
    ap.add_argument("--times", type=float, nargs="*")
    ap.add_argument("--count", type=int, default=5)
    ap.add_argument("--out", default=str(ROOT / "media" / "compare_video"))
    ap.add_argument("--exe", default=str(ROOT / "build" / "Release" / "manimcpp.exe"))
    a = ap.parse_args()
    script, video, out = Path(a.script), Path(a.video), Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    name = script.stem
    project = out / (name + ".json")
    r = run([a.exe, "import", script, project])
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    kept = [l for l in r.stdout.splitlines() if "kept as Python" in l]
    probe = run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height:format=duration",
                 "-of", "default=nw=1:nk=1", video]).stdout.split()
    width, height, length = int(probe[0]), int(probe[1]), float(probe[2])
    info = run([a.exe, "info", project]).stdout
    ours = next((float(l.split()[1]) for l in info.splitlines() if l.startswith("Total")), 0.0)
    print(f"{name}: video {length:.2f} s, project {ours:.2f} s, {len(kept)} statement(s) kept as Python, "
          f"{sum('warning' in l for l in info.splitlines())} warning(s)")
    times = a.times or [length * (k + 0.5) / a.count for k in range(a.count)]
    worst = 0.0
    for t in times:
        ref, cpp = out / f"{name}_{t:.2f}_manim.png", out / f"{name}_{t:.2f}_cpp.png"
        run(["ffmpeg", "-v", "error", "-y", "-ss", f"{t:.4f}", "-i", video, "-frames:v", "1", ref])
        r = run([a.exe, "frame", project, f"{t:.4f}", cpp])
        if r.returncode or not ref.exists() or not cpp.exists():
            print(f"  t={t:.2f}: no frame ({(r.stdout + r.stderr).strip()[-200:]})")
            continue
        x = np.asarray(Image.open(ref).convert("RGB")).astype(int)
        y = np.asarray(Image.open(cpp).convert("RGB").resize((width, height))).astype(int)
        diff = np.abs(x - y).max(axis=2)
        drawn = (x.max(axis=2) > 12) | (y.max(axis=2) > 12)
        share = (diff > 48).sum() / max(1, drawn.sum()) * 100
        worst = max(worst, share)
        print(f"  t={t:.2f}: differs {share:.1f}%")
        Image.fromarray(np.concatenate([x, y, np.stack([diff] * 3, axis=2).clip(0, 255)], axis=1).astype("uint8")).save(
            out / f"{name}_{t:.2f}_side.png")
        ref.unlink()
        cpp.unlink()
    print(f"  worst {worst:.1f}%")


if __name__ == "__main__":
    main()
