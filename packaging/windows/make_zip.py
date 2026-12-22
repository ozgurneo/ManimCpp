#!/usr/bin/env python3
"""Builds ManimCpp-Windows-x64.zip from a finished build.

    cmake --preset windows && cmake --build --preset release
    python packaging/windows/make_zip.py           # -> dist/ManimCpp-Windows-x64.zip

The .zip holds one folder, ManimCpp, that runs from wherever it is unpacked:
  * manimcpp.exe and the DLLs next to it in build/Release (Cairo, Pango, GLFW, ... as vcpkg built them)
  * the Visual C++ runtime DLLs of the compiler that built it, so that no "redistributable" has to be installed
  * data/, tools/, examples/
  * LICENSE.txt, licenses/ (the licence of every library inside, as vcpkg recorded it) and READ ME.txt

Not inside: FFmpeg (see READ ME.txt). Needs only Python.
The GitHub workflow (.github/workflows/build.yml, job "windows") runs this on every push to main.
"""
import argparse
import glob
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

READ_ME = """ManimCpp for Windows (64-bit)

INSTALL
  Unpack the .zip anywhere (for example into Documents) and start
  manimcpp.exe in the folder ManimCpp. To update, replace the folder
  with the one of a newer download.

THE FIRST START
  The program is not signed, so Windows may show "Windows protected
  your PC". Click "More info", then "Run anyway".

WHERE THINGS ARE
  ManimCpp works in the folder it is started from: rendered videos are
  in the folder media next to manimcpp.exe, the example scenes are in
  examples.

INCLUDED AND NOT INCLUDED
  Video export (MP4) needs FFmpeg, which is NOT inside: install it, for
  example with "winget install Gyan.FFmpeg" in a terminal, or set the
  path of ffmpeg.exe in the editor under Render > ffmpeg.
  Formulas (MathTex, Tex) need LaTeX, for example MiKTeX or TeX Live.
  "Render with Python Manim" needs Python with Manim installed.

LICENCES
  The folder contains, among others, Cairo, Pango, GLib, HarfBuzz and
  FriBidi (GNU LGPL), GLFW (zlib), Dear ImGui and nlohmann/json (MIT),
  and the Microsoft Visual C++ runtime. The licence of each library is
  in the folder licenses; their source code is available from their
  projects. ManimCpp itself is under the MIT licence (LICENSE.txt); its
  source is at {url}

Version {version} (build {build}, {commit})
"""


def git(*args):
    r = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def runtime_dlls():
    """The Visual C++ runtime of the newest compiler installed (the one CMake builds with), or [] when there is none."""
    found = []
    for base in ("C:/Program Files/Microsoft Visual Studio", "C:/Program Files (x86)/Microsoft Visual Studio"):
        found += glob.glob(base + "/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT")
    folders = [Path(f) for f in found if re.fullmatch(r"[0-9.]+", Path(f).parents[1].name)]
    if not folders:
        return []
    newest = max(folders, key=lambda f: tuple(int(n) for n in f.parents[1].name.split(".")))
    return sorted(newest.glob("*.dll"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--build", default=str(ROOT / "build"), help="the CMake build folder (default: build)")
    ap.add_argument("--config", default="Release", help="the configuration that was built (default: Release)")
    ap.add_argument("--out", default=str(ROOT / "dist"), help="where the .zip is written (default: dist)")
    ap.add_argument("--url", default="", help="the project's page, for READ ME.txt (default: the git remote)")
    args = ap.parse_args()

    build = Path(args.build)
    bin_dir = build / args.config
    exe = bin_dir / "manimcpp.exe"
    if not exe.exists():
        sys.exit(f"{exe} is not there: build first (cmake --preset windows && cmake --build --preset release)")

    version = re.search(r"project\(ManimCpp VERSION ([0-9.]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
    count = git("rev-list", "--count", "HEAD") or "0"
    commit = git("log", "-1", "--format=%h %cs") or "unknown"
    url = args.url or re.sub(r"\.git$", "", git("remote", "get-url", "origin"))

    out = Path(args.out)
    stage = out / "ManimCpp"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)

    shutil.copyfile(exe, stage / "manimcpp.exe")
    libraries = sorted(bin_dir.glob("*.dll"))
    if not libraries:
        sys.exit(f"no DLLs next to {exe}: this is not a vcpkg build")
    for dll in libraries:
        shutil.copyfile(dll, stage / dll.name)
    runtime = runtime_dlls()
    for dll in runtime:
        shutil.copyfile(dll, stage / dll.name)

    for name in ("data", "tools", "examples"):
        shutil.copytree(ROOT / name, stage / name, ignore=shutil.ignore_patterns("__pycache__", ".DS_Store", "*.mp4"))
    shutil.copyfile(ROOT / "LICENSE", stage / "LICENSE.txt")
    licences = stage / "licenses"
    licences.mkdir()
    for share in sorted(build.glob("vcpkg_installed/*/share/*/copyright")):
        package = share.parent.name
        if not package.startswith("vcpkg-") and package not in ("pkgconf", "gperf"):  # (tools of the build, not inside)
            shutil.copyfile(share, licences / f"{package}.txt")
    (stage / "READ ME.txt").write_text(READ_ME.format(url=url, version=version, build=count, commit=commit), encoding="utf-8", newline="\r\n")

    archive = out / "ManimCpp-Windows-x64.zip"
    if archive.exists():
        archive.unlink()
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in sorted(stage.rglob("*")):
            if f.is_file():
                z.write(f, f.relative_to(out).as_posix())
    files = sum(1 for f in stage.rglob("*") if f.is_file())
    shutil.rmtree(stage)

    print(f"{archive}: {archive.stat().st_size / 1e6:.0f} MB, {files} files, {len(libraries)} libraries, "
          f"Visual C++ runtime {'inside (' + str(len(runtime)) + ' DLLs)' if runtime else 'NOT inside (none found on this machine)'}"
          f"  (version {version}, build {count}, {commit})")


if __name__ == "__main__":
    main()
