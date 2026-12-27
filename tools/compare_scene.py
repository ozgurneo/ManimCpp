#!/usr/bin/env python3
"""Runs a script with the real Manim and with ManimCpp and compares them strictly: the frames pixel by pixel, and every
object number by number at the end. Run it with a Python that has Manim.

    python tools/compare_scene.py scene.py [--scene Name] [--every 6] [--out media/scenes] [--fps 30] [--exe ...]

For every sixth frame (and the last): the largest difference of a colour channel (0 to 255), how many pixels differ by more
than 8 and by more than 48. Then, for each variable of construct() that ManimCpp has under the same name: the number of
points, the largest distance between two points, colours, opacities, widths, along the whole family. The pictures are
<out>/<script>_<Scene>/<frame>.png: Manim | ManimCpp | difference (times 4).

    SAME       every channel of every pixel within 2, every number within 1e-4
    CLOSE      no pixel off by more than 48 and at most 20 by more than 8: the edge of a line, rounded another way
    NO RESULT  Manim itself stops with an error
    DIFFERENT  anything else; also when the length of the scene differs or something was not imported
"""
import argparse
import inspect
import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

W, H = 960, 540


def run_manim(path, name, fps, every, media):
    """[(time, picture)], the length, the variables of construct() at its end; or the error."""
    import manim
    from manim import config
    config.pixel_width, config.pixel_height, config.frame_rate = W, H, fps
    config.dry_run, config.disable_caching, config.verbosity, config.progress_bar = True, True, "ERROR", "none"
    config.media_dir = str(media)  # (its own: two LaTeX runs in one folder disturb each other)
    module = sys.modules["scene_file"] = type(sys)("scene_file")  # (dataclasses look their module up)
    space = module.__dict__
    space["__file__"] = str(path)
    exec(compile(Path(path).read_text(encoding="utf-8-sig"), str(path), "exec"), space)
    config.pixel_width, config.pixel_height, config.frame_rate = W, H, fps
    scenes = [v for v in space.values() if inspect.isclass(v) and issubclass(v, manim.Scene) and v.__module__ == "scene_file"]
    out = {}
    for cls in scenes:
        if name and cls.__name__ != name:
            continue
        frames, last, found, count = [], [None], {}, [0]
        scene = cls()

        def add_frame(frame, num_frames=1, r=scene.renderer):
            if r.skip_animations:
                return
            for k in range(num_frames):
                if (count[0] + k) % every == 0:
                    frames.append((count[0] + k, np.array(frame[:, :, :3])))
                    if num_frames > 1 and len(frames) > 1 and k >= every:  # (a still picture: once is enough)
                        frames.pop()
            count[0] += num_frames
            last[0] = (count[0] - 1, np.array(frame[:, :, :3]))
            r.time += num_frames / fps

        scene.renderer.add_frame = add_frame
        code = cls.construct.__code__

        def watch(frame, event, _arg):
            if event == "return" and frame.f_code is code:
                found.update(frame.f_locals)

        sys.setprofile(watch)
        error = ""
        try:
            scene.render()
        except Exception as e:  # noqa: BLE001 - an error of the script in Manim is a result too
            error = f"{type(e).__name__}: {e}"
        finally:
            sys.setprofile(None)
        if last[0] and (not frames or frames[-1][0] != last[0][0]):
            frames.append(last[0])
        if not frames:  # nothing played: the picture at the end
            scene.renderer.update_frame(scene)
            frames.append((0, np.array(scene.renderer.get_frame()[:, :, :3])))
        out[cls.__name__] = (frames, count[0] / fps, found, error)
    return out


def family_differences(name, a, b, out, depth=0):
    """a: Manim's mobject, b: what `manimcpp points` says."""
    if len(out) > 12:
        return
    pa, pb = np.asarray(a.points, float).reshape(-1, 3), np.asarray(b["points"], float).reshape(-1, 3)
    if len(pa) != len(pb):
        out.append(f"{name}: {len(pa)} points in Manim, {len(pb)} here")
    elif len(pa) and np.abs(pa - pb).max() > 1e-4:
        k = int(np.abs(pa - pb).max(axis=1).argmax())
        out.append(f"{name}: point {k} of {len(pa)} is {np.round(pa[k], 4).tolist()} in Manim, {np.round(pb[k], 4).tolist()} here")
    if len(pa) and hasattr(a, "fill_rgbas") and not b["gradient"]:
        for what, rows in (("fill", a.fill_rgbas), ("stroke", a.stroke_rgbas)):
            r, mine = np.asarray(rows, float), np.asarray(b[what], float)
            if len(r) != 1:
                out.append(f"{name}: {len(r)} {what} colours in Manim, one here")
            elif abs(r[0][3] - mine[3]) > 1e-3 or (r[0][3] > 0 and np.abs(r[0][:3] - mine[:3]).max() > 3e-3):
                out.append(f"{name}: {what} {np.round(r[0], 3).tolist()} in Manim, {np.round(mine, 3).tolist()} here")
        if abs(float(a.stroke_width) - b["width"]) > 1e-4:
            out.append(f"{name}: stroke width {float(a.stroke_width):.5g} in Manim, {b['width']:.5g} here")
    if len(a.submobjects) != len(b["sub"]):
        out.append(f"{name}: {len(a.submobjects)} submobjects in Manim, {len(b['sub'])} here")
        return
    for k, (x, y) in enumerate(zip(a.submobjects, b["sub"])):
        family_differences(f"{name}[{k}]", x, y, out, depth + 1)


def frame_times(numbers, points, fps):
    """The time on ManimCpp's (continuous) time axis of Manim's frames: a play of 1.55 s has a whole number of frames."""
    try:
        p = json.loads(points)
        starts, counts = p["step_start"], p["step_frames"]
    except (ValueError, KeyError):
        return [k / fps for k in numbers]
    out = []
    for k in numbers:
        first = 0
        for s, n in zip(starts, counts):
            if k < first + n:
                break
            first += n
        else:
            s, first = (p["total"], first) if starts else (0, 0)
        out.append(s + (k - first) / fps)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("script")
    ap.add_argument("--scene", default="")
    ap.add_argument("--every", type=int, default=6)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--out", default="media/scenes")
    here = Path(__file__).resolve().parent.parent
    ap.add_argument("--exe", default=str(next((p for p in (here / "build/Release/manimcpp.exe", here / "build/manimcpp") if p.exists()), "manimcpp")))
    args = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    script, exe = Path(args.script).resolve(), str(Path(args.exe).resolve())
    worst = 0
    for name, (frames, length, found, error) in run_manim(script, args.scene, args.fps, args.every, Path(args.out).resolve() / "manim" / script.stem).items():
        folder = Path(args.out) / f"{script.stem}_{name}"
        folder.mkdir(parents=True, exist_ok=True)
        for old in folder.glob("*.png"):
            old.unlink()
        problems, notes = [], []
        if error:
            print(f"NO RESULT  {script.name} {name}: Manim itself fails: {error}")
            continue
        with tempfile.TemporaryDirectory(prefix="compare_scene_") as tmp:
            project = Path(tmp) / "p.json"
            r = subprocess.run([exe, "import", str(script), str(project), name], capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=str(script.parent))
            if r.returncode != 0:
                print(f"DIFFERENT  {script.name} {name}: not imported: {(r.stderr or r.stdout).strip()[:300]}")
                worst = 2
                continue
            notes += [l.strip() for l in r.stdout.split("\n")[1:] if l.strip()]
            j = json.loads(project.read_text(encoding="utf-8"))
            j["pixel_width"], j["pixel_height"], j["fps"] = W, H, args.fps
            project.write_text(json.dumps(j), encoding="utf-8")
            # Manim's frame k: every step has its own whole number of frames (as the video export counts them, EvalInfo::step_frames)
            shots, q = [], None
            try:
                q = json.loads(subprocess.run([exe, "points", str(project), "1e18"], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout)
                for start, n in zip(q["step_start"], q["step_frames"]):
                    shots += [start + j / args.fps for j in range(n)]
            except (ValueError, KeyError):
                pass
            times = [f"{(shots[k] if k < len(shots) else k / args.fps):.17g}" for k, _ in frames]
            subprocess.run([exe, "frames", str(project), tmp, *times], capture_output=True)
            state = 0
            for i, (k, a) in enumerate(frames):
                file = Path(tmp) / f"{i}.png"
                if not file.exists():
                    problems.append(f"t={times[i]}: no picture")
                    continue
                b = np.asarray(Image.open(file).convert("RGB")).astype(int)
                d = np.abs(a.astype(int) - b).max(axis=2)
                top, some, many = int(d.max()), int((d > 8).sum()), int((d > 48).sum())
                kind = 0 if top <= 2 else 1 if top <= 48 and some <= 20 else 2
                state = max(state, kind)
                if kind:
                    ys, xs = np.where(d > 2)
                    where = f"x {xs.min() / H * 8 - W / H * 4:.2f}..{xs.max() / H * 8 - W / H * 4:.2f}, y {4 - ys.max() / H * 8:.2f}..{4 - ys.min() / H * 8:.2f}"
                    problems.append(f"t={float(times[i]):.4g}: largest {top}, {some} pixels off by more than 8, {many} by more than 48, at {where}")
                    Image.fromarray(np.concatenate([a, b.astype("uint8"), np.stack([(d * 4).clip(0, 255)] * 3, 2).astype("uint8")], 1)).save(folder / f"{k:05d}.png")
            numbers = []
            p = q
            if p is None:
                p = {"total": -1, "objects": {}, "warnings": ["`points` failed"], "python_only": 0}
            if shots and len(shots) != round(length * args.fps):
                numbers.append(f"{round(length * args.fps)} frames in Manim, {len(shots)} here")
            elif not shots and abs(p["total"] - length) > 1.5 / args.fps and length > 0:
                numbers.append(f"length {length:.4g} s in Manim, {p['total']:.4g} s here")
            if p["python_only"]:
                numbers.append(f"{p['python_only']} objects or animations are Python-only")
            numbers += ["warning: " + w for w in p["warnings"]]
            compared = 0
            for var, m in found.items():
                if hasattr(m, "points") and hasattr(m, "submobjects") and var in p.get("objects", {}):
                    compared += 1
                    family_differences(var, m, p["objects"][var], numbers)
        if numbers or notes or not frames:
            state = 2
        worst = max(worst, state)
        print(f"{('SAME', 'CLOSE', 'DIFFERENT')[state]:10} {script.name} {name}: {len(frames)} frames, {length:.4g} s, {compared} objects compared")
        for l in (problems[:8] + ([f"... {len(problems) - 8} more frames"] if len(problems) > 8 else []) + numbers + ["importer: " + n for n in notes]):
            print("           " + l)
        if problems:
            print(f"           pictures: {folder}")
    return worst


if __name__ == "__main__":
    sys.exit(main())
