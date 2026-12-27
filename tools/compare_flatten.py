#!/usr/bin/env python3
"""Compares ManimCpp's own runner (src/model/py_run.cpp, `manimcpp flatten`) with flatten_manim.py: both must make the same text
and the same tables of a script. Needs a Python with what the scripts import, not Manim.

    python tools/compare_flatten.py script.py ... [--manimcpp build/Release/manimcpp.exe] [--jobs 4]

same: equal, numbers up to rounding. DIFFERENT: the first lines that differ. python: the runner gave the script to Python
(with the reason), which is allowed; a script that Python cannot run either is `fails in both`.
"""
import argparse
import json
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
NUMBER = re.compile(r"(?<![\w.])-?\d+(?:\.\d+)?(?:e[-+]?\d+)?(?![\w.])")


def alike(a, b):
    if a == b:
        return True
    if NUMBER.sub("#", a) != NUMBER.sub("#", b):
        return False
    return all(abs(float(x) - float(y)) <= 1e-7 * max(1.0, abs(float(x))) for x, y in zip(NUMBER.findall(a), NUMBER.findall(b)))


def named(text):
    """The tables' names (made from their content, differently on both sides) become table_1, table_2 ..."""
    order = list(dict.fromkeys(re.findall(r"baked\('(\w+)'", text)))
    for k, name in enumerate(order):
        text = text.replace(name, f"table_{k + 1}")
    return text, order


def compare(script, exe):
    script = str(Path(script).resolve())
    folder = str(Path(script).parent)
    names = re.findall(r"^class (\w+)", Path(script).read_text(encoding="utf-8-sig"), re.M)
    t0 = time.time()
    r = subprocess.run([exe, "flatten", script], capture_output=True, text=True, encoding="utf-8", cwd=folder)
    t1 = time.time()
    mine = json.loads(r.stdout) if r.returncode == 0 else None
    with tempfile.TemporaryDirectory() as d:
        cmd = [sys.executable, str(HERE / "flatten_manim.py"), script, "-o", d + "/flat.py", "--baked", d + "/baked.json", "--manimcpp", exe, "--images", d + "/images"]
        if mine:
            cmd += ["--scene", re.search(r"^class (\w+)", mine["code"], re.M)[1]]
        elif len(names) > 1:
            pass
        p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=folder)
        t2 = time.time()
        ok = p.returncode == 0
        code = Path(d, "flat.py").read_text(encoding="utf-8") if ok else ""
        tables = json.loads(Path(d, "baked.json").read_text(encoding="utf-8")) if ok else {}
    times = f"{t1 - t0:.1f} s, Python {t2 - t1:.1f} s"
    if not mine:
        return ("python" if ok else "fails in both"), r.stderr.strip()[-300:]
    if not ok:
        return "DIFFERENT", "Python fails: " + (p.stderr.strip().splitlines() or ["?"])[-1][:300]
    (a, ta), (b, tb) = named(mine["code"]), named(code)
    for k, (x, y) in enumerate(zip(a.splitlines() + [""] * 5, b.splitlines() + [""] * 5)):
        if not alike(x, y):
            return "DIFFERENT", f"line {k + 1}\n    here:   {x[:300]}\n    Python: {y[:300]}"
    for x, y in zip(ta, tb):
        p1, p2 = mine["tables"][x], tables[y]
        if len(p1["keys"]) != len(p2["keys"]) or any(abs(u - v) > 1e-9 for u, v in zip(p1["keys"], p2["keys"])):
            return "DIFFERENT", f"keys of a table: {len(p1['keys'])} and {len(p2['keys'])}"
        for k, (u, v) in enumerate(zip(p1["rows"], p2["rows"])):
            if not alike(u, v):
                return "DIFFERENT", f"table row {k}\n    here:   {u[:300]}\n    Python: {v[:300]}"
    left = [n for n in p.stderr.splitlines() if n.startswith("note: ")]
    if len(left) != len(mine["notes"]):
        return "DIFFERENT", f"notes\n    here:   {mine['notes']}\n    Python: {left}"
    return "same", times + (f", {len(ta)} tables" if ta else "") + (f", {len(left)} left out" if left else "")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("scripts", nargs="+")
    ap.add_argument("--manimcpp", default=str(HERE.parent / "build" / ("Release/manimcpp.exe" if sys.platform == "win32" else "manimcpp")))
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args()
    exe = str(Path(args.manimcpp).resolve())
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    bad = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        for script, (what, detail) in zip(args.scripts, pool.map(lambda s: compare(s, exe), args.scripts)):
            print(f"{what:14} {Path(script).name}: {detail}")
            bad += what == "DIFFERENT"
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
