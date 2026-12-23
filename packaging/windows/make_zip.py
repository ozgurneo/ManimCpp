#!/usr/bin/env python3
"""Builds ManimCpp-Windows-x64.zip, and the installer ManimCpp-Windows-x64-Setup.exe, from a finished build.

    cmake --preset windows && cmake --build --preset release
    python packaging/windows/make_zip.py              # -> dist/ManimCpp-Windows-x64.zip
    python packaging/windows/make_zip.py --installer  # ... and dist/ManimCpp-Windows-x64-Setup.exe

The installer is one file to download and start: it puts the same folder into the user's programs (no administrator
rights), with a Start menu entry and an uninstaller (packaging/windows/installer.iss). It needs Inno Setup's compiler,
ISCC.exe: on PATH, in its usual folder under Program Files, or given with --iscc (https://jrsoftware.org/isinfo.php;
GitHub's Windows machines have it).

The .zip holds one folder, ManimCpp, that runs from wherever it is unpacked:
  * manimcpp.exe (the editor and the command line) and manimcpp-editor.exe (the editor without a console window),
    and the DLLs next to it in build/Release (Cairo, Pango, GLFW, ... as vcpkg built them)
  * the Visual C++ runtime DLLs of the compiler that built it, so that no "redistributable" has to be installed
  * ffmpeg.exe, for the video export: the one on PATH, or --ffmpeg PATH (--ffmpeg none: none). The program puts its own
    folder first on PATH when there is one (prepare_environment in src/app/tasks.cpp)
  * data/, tools/, examples/
  * LICENSE.txt, licenses/ (the licence of every library inside, as vcpkg recorded it; FFmpeg's) and READ ME.txt

Not inside: LaTeX and Python (see READ ME.txt). Needs only Python.
The GitHub workflow (.github/workflows/build.yml, job "windows") runs this on every push to main, with --keep-folder:
the same folder then becomes the Microsoft Store package (make_msix.py).
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

READ_ME = """ManimCpp for Windows (64-bit)

INSTALL
  The installer (ManimCpp-Windows-x64-Setup.exe): start it; ManimCpp is
  then in the Start menu. To update, run a newer installer.
  The .zip: unpack it anywhere (for example into Documents) and start
  manimcpp-editor.exe in the folder ManimCpp. To update, replace the
  folder with the one of a newer download. (manimcpp.exe is the same
  program with a console window: the one to use in a terminal.)

THE FIRST START
  The program is not signed, so Windows may show "Windows protected
  your PC". Click "More info", then "Run anyway".

WHERE THINGS ARE
  ManimCpp works in the folder it is started from. Installed, that is
  Documents\\ManimCpp: rendered videos are in its folder media, the
  example scenes in examples. From the .zip, it is the folder of
  manimcpp-editor.exe.

INCLUDED AND NOT INCLUDED
{ffmpeg}
  Formulas (MathTex, Tex) need LaTeX, which is not inside (it is more
  than a gigabyte): for example MiKTeX or TeX Live.
  A script that computes what it draws (NumPy, SciPy) is run once with
  Python: that needs Python with the packages the script imports.
  "Render with Python Manim" needs Python with Manim installed.

LICENCES
  The folder contains, among others, {ffmpeg_licence}Cairo, Pango, GLib, HarfBuzz and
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


def find_iscc(given):
    if given:
        return given if Path(given).exists() else None
    found = shutil.which("ISCC") or shutil.which("iscc")
    if found:
        return found
    for base in (os.environ.get("ProgramFiles(x86)", ""), os.environ.get("ProgramFiles", ""), os.environ.get("LOCALAPPDATA", "") + "/Programs"):
        for f in sorted(glob.glob(base + "/Inno Setup */ISCC.exe"), reverse=True):
            return f
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--build", default=str(ROOT / "build"), help="the CMake build folder (default: build)")
    ap.add_argument("--config", default="Release", help="the configuration that was built (default: Release)")
    ap.add_argument("--out", default=str(ROOT / "dist"), help="where the .zip is written (default: dist)")
    ap.add_argument("--url", default="", help="the project's page, for READ ME.txt (default: the git remote)")
    ap.add_argument("--ffmpeg", default="", help="ffmpeg.exe to put inside; 'none' for none (default: the one on PATH, none when there is none)")
    ap.add_argument("--installer", action="store_true", help="also make ManimCpp-Windows-x64-Setup.exe (needs Inno Setup)")
    ap.add_argument("--iscc", default="", help="Inno Setup's ISCC.exe, when it is not found by itself")
    ap.add_argument("--keep-folder", action="store_true", help="leave the folder dist/ManimCpp (make_msix.py packs it)")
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
    editor = bin_dir / "manimcpp-editor.exe"  # (the editor without a console window: src/app/launcher_win.cpp)
    if not editor.exists():
        sys.exit(f"{editor} is not there: build the whole project (cmake --build --preset release)")
    shutil.copyfile(editor, stage / "manimcpp-editor.exe")
    libraries = sorted(bin_dir.glob("*.dll"))
    if not libraries:
        sys.exit(f"no DLLs next to {exe}: this is not a vcpkg build")
    for dll in libraries:
        shutil.copyfile(dll, stage / dll.name)
    runtime = runtime_dlls()
    for dll in runtime:
        shutil.copyfile(dll, stage / dll.name)

    ffmpeg = None if args.ffmpeg == "none" else Path(args.ffmpeg or shutil.which("ffmpeg") or "none-found")
    if ffmpeg is not None and not ffmpeg.is_file():
        if args.ffmpeg:
            sys.exit(f"{ffmpeg} is not there (--ffmpeg none for a download without FFmpeg)")
        ffmpeg = None
    if ffmpeg is not None:
        ffmpeg = ffmpeg.resolve()
        shutil.copyfile(ffmpeg, stage / "ffmpeg.exe")

    for name in ("data", "tools", "examples"):
        shutil.copytree(ROOT / name, stage / name, ignore=shutil.ignore_patterns("__pycache__", ".DS_Store", "*.mp4"))
    shutil.copyfile(ROOT / "LICENSE", stage / "LICENSE.txt")
    licences = stage / "licenses"
    licences.mkdir()
    for share in sorted(build.glob("vcpkg_installed/*/share/*/copyright")):
        package = share.parent.name
        if not package.startswith("vcpkg-") and package not in ("pkgconf", "gperf"):  # (tools of the build, not inside)
            shutil.copyfile(share, licences / f"{package}.txt")
    if ffmpeg is not None:
        # the build's own licence file (gyan.dev and BtbN put one next to bin/), and where its source is
        for licence in (ffmpeg.parent.parent / "LICENSE", ffmpeg.parent.parent / "LICENSE.txt", ffmpeg.parent / "LICENSE.txt"):
            if licence.is_file():
                shutil.copyfile(licence, licences / "FFmpeg-LICENSE.txt")
                break
        banner = subprocess.run([str(ffmpeg), "-version"], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
        (licences / "FFmpeg.txt").write_text(
            "ffmpeg.exe in this folder is FFmpeg (https://ffmpeg.org), a separate program that ManimCpp starts for the video export.\n"
            "It is under the GNU General Public License, version 3 or later, when it was built with --enable-gpl (see below),\n"
            "otherwise under the GNU Lesser General Public License. Its source code: https://ffmpeg.org/download.html ; the\n"
            "Windows builds ManimCpp's downloads take, with their sources: https://www.gyan.dev/ffmpeg/builds/ and\n"
            "https://github.com/GyanD/codexffmpeg\n\nThis copy says about itself:\n\n" + banner, encoding="utf-8", newline="\r\n")
    ffmpeg_text = ("  Video export (MP4) works as it is: FFmpeg is inside (ffmpeg.exe)." if ffmpeg is not None else
                   "  Video export (MP4) needs FFmpeg, which is NOT inside: install it, for\n"
                   "  example with \"winget install Gyan.FFmpeg\" in a terminal, or set the\n"
                   "  path of ffmpeg.exe in the editor under Render > ffmpeg.")
    (stage / "READ ME.txt").write_text(READ_ME.format(url=url, version=version, build=count, commit=commit, ffmpeg=ffmpeg_text,
                                                      ffmpeg_licence="FFmpeg (GNU GPL),\n  " if ffmpeg is not None else ""),
                                       encoding="utf-8", newline="\r\n")

    archive = out / "ManimCpp-Windows-x64.zip"
    if archive.exists():
        archive.unlink()
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in sorted(stage.rglob("*")):
            if f.is_file():
                z.write(f, f.relative_to(out).as_posix())
    files = sum(1 for f in stage.rglob("*") if f.is_file())

    setup = None
    if args.installer:
        iscc = find_iscc(args.iscc)
        if not iscc:
            if not args.keep_folder:
                shutil.rmtree(stage)
            sys.exit("the .zip is made, the installer is not: Inno Setup's ISCC.exe was not found (give it with --iscc)")
        r = subprocess.run([iscc, "/Q", f"/DAppVersion={version}", f"/DStage={stage.resolve()}", f"/DOut={out.resolve()}", f"/DUrl={url}",
                            str(Path(__file__).with_name("installer.iss"))], capture_output=True, text=True)
        if r.returncode != 0:
            if not args.keep_folder:
                shutil.rmtree(stage)
            sys.exit(f"Inno Setup failed:\n{r.stdout}{r.stderr}")
        setup = out / "ManimCpp-Windows-x64-Setup.exe"
    if not args.keep_folder:
        shutil.rmtree(stage)

    print(f"{archive}: {archive.stat().st_size / 1e6:.0f} MB, {files} files, {len(libraries)} libraries, "
          f"Visual C++ runtime {'inside (' + str(len(runtime)) + ' DLLs)' if runtime else 'NOT inside (none found on this machine)'}, "
          f"FFmpeg {'inside' if ffmpeg is not None else 'NOT inside'}"
          f"  (version {version}, build {count}, {commit})")
    if setup:
        print(f"{setup}: {setup.stat().st_size / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
