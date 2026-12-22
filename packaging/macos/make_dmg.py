#!/usr/bin/env python3
"""Builds ManimCpp.app and ManimCpp-macOS-arm64.dmg from a finished build.

    cmake --preset unix && cmake --build --preset unix -j
    python3 packaging/macos/make_dmg.py            # -> dist/ManimCpp.app, dist/ManimCpp-macOS-arm64.dmg

What it does:
  * ManimCpp.app/Contents/MacOS/manimcpp   the program from build/
  * .../Contents/MacOS/ffmpeg              the ffmpeg found on PATH (--ffmpeg PATH for another one, --ffmpeg none for none)
  * .../Contents/Frameworks/*.dylib        every library the two need that is not part of macOS (Homebrew's Cairo, Pango,
                                           GLFW, ... and ffmpeg's), with the references between them rewritten so that
                                           they are found inside the application and nothing of Homebrew is needed
  * .../Contents/Resources/{data,tools,examples}, LICENSE.txt and the icon (packaging/macos/icon/icon.png)
  * an ad-hoc signature (Apple Silicon runs nothing unsigned; this is NOT a Developer ID signature, see README.md)
  * a .dmg with the application, a link to /Applications and a note on opening it the first time

Only needs what macOS and the Xcode command line tools bring: python3, otool, install_name_tool, codesign, hdiutil.
The GitHub workflow (.github/workflows/build.yml, job "dmg") runs this on every push to main.
"""
import argparse
import os
import plistlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SYSTEM = ("/usr/lib/", "/System/")

FIRST_TIME = """ManimCpp for macOS (Apple Silicon)

INSTALL
  Drag ManimCpp onto the Applications folder next to it.
  To update, do the same with a newer download and choose "Replace".

THE FIRST START
  This application is not signed with an Apple Developer ID, so macOS
  refuses to open it the first time. Do one of these, once per download:

  a) Double-click ManimCpp, close the warning, then open
     System Settings > Privacy & Security, scroll down and click
     "Open Anyway" next to the line about ManimCpp.

  b) Or in the Terminal:
     xattr -dr com.apple.quarantine /Applications/ManimCpp.app

WHERE THINGS ARE
  Started from the Finder, ManimCpp works in the folder "ManimCpp" in
  your home folder: rendered videos are in ManimCpp/media, and the
  example scenes are copied to ManimCpp/examples the first time.

INCLUDED AND NOT INCLUDED
  Video export works as it is: FFmpeg is inside the application.
  Formulas (MathTex, Tex) need LaTeX on the Mac, for example MacTeX.
  "Render with Python Manim" needs Python with Manim installed.

LICENCES
  The application contains FFmpeg (GNU GPL version 3 or later, as built
  by Homebrew, https://ffmpeg.org) and, among others, Cairo, Pango, GLib,
  HarfBuzz, FriBidi (GNU LGPL), GLFW (zlib), Dear ImGui and nlohmann/json
  (MIT). Their source code is available from their projects. ManimCpp
  itself is under the MIT licence (LICENSE.txt inside the application);
  its source is at {url}

Version {version} (build {build}, {commit})
"""


def run(*cmd, check=True):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if check and r.returncode != 0:
        sys.exit(f"failed: {' '.join(str(c) for c in cmd)}\n{r.stdout}{r.stderr}")
    return r.stdout


def references(binary):
    """The libraries a Mach-O file names (without its own id)."""
    lines = run("otool", "-L", binary).splitlines()[1:]
    own = run("otool", "-D", binary).splitlines()[1:]
    return [n for n in (l.strip().split(" (")[0] for l in lines) if n and n not in own]


def rpaths(binary):
    out = run("otool", "-l", binary)
    return re.findall(r"cmd LC_RPATH\n\s+cmdsize \d+\n\s+path (.+?) \(offset", out)


def resolve(name, origin, search):
    """Where the library `name`, referenced by the file at `origin` (its place before copying), is on this machine."""
    if name.startswith("/"):
        return Path(name)
    base = os.path.basename(name)
    places = []
    if name.startswith("@loader_path/") or name.startswith("@executable_path/"):
        places.append(origin.parent / name.split("/", 1)[1])
    if name.startswith("@rpath/"):
        for r in rpaths(origin):
            r = r.replace("@loader_path", str(origin.parent)).replace("@executable_path", str(origin.parent))
            places.append(Path(r) / name.split("/", 1)[1])
    places += [origin.parent / base] + [Path(s) / base for s in search]
    for p in places:
        if p.exists():
            return p
    sys.exit(f"cannot find {name} (needed by {origin})")


def bundle_libraries(programs, frameworks, search):
    """Copies what `programs` ({file in the app: where it came from}) need into `frameworks` and rewrites the references."""
    frameworks.mkdir(parents=True, exist_ok=True)
    copied = {}  # real path of the original -> name in Frameworks
    todo = [(dest, src, f"@executable_path/../Frameworks/") for dest, src in programs.items()]
    while todo:
        dest, origin, prefix = todo.pop()
        for name in references(dest):
            if name.startswith(SYSTEM):
                continue
            src = resolve(name, origin, search)
            real = src.resolve()
            base = os.path.basename(name)
            if real not in copied:
                if base in copied.values():
                    sys.exit(f"two different libraries are both called {base}")
                copied[real] = base
                target = frameworks / base
                shutil.copyfile(real, target)
                target.chmod(0o755)
                run("install_name_tool", "-id", "@loader_path/" + base, target)
                todo.append((target, real, "@loader_path/"))
            run("install_name_tool", "-change", name, prefix + copied[real], dest)
    return sorted(copied.values())


def make_icns(png, icns, work):
    """The 1024 px picture in every size macOS wants, as one .icns."""
    iconset = work / "ManimCpp.iconset"
    if iconset.exists():
        shutil.rmtree(iconset)
    iconset.mkdir(parents=True)
    for size in (16, 32, 128, 256, 512):
        for scale in (1, 2):
            name = f"icon_{size}x{size}{'@2x' if scale == 2 else ''}.png"
            run("sips", "-z", size * scale, size * scale, png, "--out", iconset / name)
    run("iconutil", "-c", "icns", iconset, "-o", icns)
    shutil.rmtree(iconset)


def minimum_macos(files):
    best = (11, 0)
    for f in files:
        for m in re.findall(r"cmd LC_BUILD_VERSION\n(?:.*\n)*?\s+minos (\d+)\.(\d+)", run("otool", "-l", f)):
            best = max(best, (int(m[0]), int(m[1])))
    return f"{best[0]}.{best[1]}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--build", default=str(ROOT / "build"), help="the CMake build folder (default: build)")
    ap.add_argument("--out", default=str(ROOT / "dist"), help="where the .app and the .dmg are written (default: dist)")
    ap.add_argument("--ffmpeg", default="", help="ffmpeg to put inside the application; 'none' for none (default: the one on PATH)")
    ap.add_argument("--url", default="", help="the project's page, for the note in the .dmg (default: the git remote)")
    args = ap.parse_args()

    exe = Path(args.build) / "manimcpp"
    if not exe.exists():
        sys.exit(f"{exe} is not there: build first (cmake --preset unix && cmake --build --preset unix -j)")
    arch = run("lipo", "-archs", exe).strip()
    ffmpeg = None if args.ffmpeg == "none" else Path(args.ffmpeg or shutil.which("ffmpeg") or "")
    if ffmpeg is not None and not ffmpeg.is_file():
        sys.exit("no ffmpeg found (brew install ffmpeg, or --ffmpeg PATH, or --ffmpeg none)")

    version = re.search(r"project\(ManimCpp VERSION ([0-9.]+)", (ROOT / "CMakeLists.txt").read_text()).group(1)
    build = run("git", "-C", ROOT, "rev-list", "--count", "HEAD", check=False).strip() or "0"
    commit = run("git", "-C", ROOT, "log", "-1", "--format=%h %cs", check=False).strip() or "unknown"
    url = args.url or re.sub(r"\.git$", "", run("git", "-C", ROOT, "remote", "get-url", "origin", check=False).strip())

    out = Path(args.out)
    app = out / "ManimCpp.app"
    if app.exists():
        shutil.rmtree(app)
    macos, frameworks, resources = app / "Contents/MacOS", app / "Contents/Frameworks", app / "Contents/Resources"
    macos.mkdir(parents=True)
    resources.mkdir(parents=True)

    programs = {macos / "manimcpp": exe.resolve()}
    if ffmpeg is not None:
        programs[macos / "ffmpeg"] = ffmpeg.resolve()
    for dest, src in programs.items():
        shutil.copyfile(src, dest)
        dest.chmod(0o755)
    brew = run("brew", "--prefix", check=False).strip() if shutil.which("brew") else ""
    libraries = bundle_libraries(programs, frameworks, [brew + "/lib"] if brew else [])

    for name in ("data", "tools", "examples"):
        shutil.copytree(ROOT / name, resources / name, ignore=shutil.ignore_patterns("__pycache__", ".DS_Store", "*.mp4"))
    note = FIRST_TIME.format(url=url, version=version, build=build, commit=commit)
    (resources / "READ ME.txt").write_text(note)
    shutil.copyfile(ROOT / "LICENSE", resources / "LICENSE.txt")
    make_icns(ROOT / "packaging/macos/icon/icon.png", resources / "ManimCpp.icns", out)

    binaries = list(programs) + [frameworks / l for l in libraries]
    with open(app / "Contents/Info.plist", "wb") as f:
        plistlib.dump({
            "CFBundleName": "ManimCpp",
            "CFBundleDisplayName": "ManimCpp",
            "CFBundleExecutable": "manimcpp",
            "CFBundleIconFile": "ManimCpp",
            "CFBundleIdentifier": "io.github.manimcpp.ManimCpp",
            "CFBundlePackageType": "APPL",
            "CFBundleInfoDictionaryVersion": "6.0",
            "CFBundleShortVersionString": version,
            "CFBundleVersion": build,
            "LSMinimumSystemVersion": minimum_macos(binaries),
            "LSApplicationCategoryType": "public.app-category.graphics-design",
            "NSHighResolutionCapable": True,
        }, f)

    # Nothing may still point outside the application.
    for b in binaries:
        left = [n for n in references(b) if not n.startswith(SYSTEM + ("@loader_path/", "@executable_path/"))]
        if left:
            sys.exit(f"{b.name} still refers to {left}")

    # Rewriting the references broke the libraries' signatures; Apple Silicon needs every one of them signed again.
    for b in [frameworks / l for l in libraries] + list(programs):
        run("codesign", "--force", "--sign", "-", b)
    run("codesign", "--force", "--sign", "-", app)
    run("codesign", "--verify", "--deep", "--strict", app)

    dmg = out / f"ManimCpp-macOS-{arch}.dmg"
    stage = out / "dmg"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir()
    shutil.copytree(app, stage / "ManimCpp.app", symlinks=True)
    os.symlink("/Applications", stage / "Applications")
    (stage / "READ ME - first start.txt").write_text(note)
    if dmg.exists():
        dmg.unlink()
    run("hdiutil", "create", "-volname", "ManimCpp", "-srcfolder", stage, "-fs", "HFS+", "-format", "UDZO", "-ov", dmg)
    shutil.rmtree(stage)

    size = lambda p: sum(f.stat().st_size for f in p.rglob("*") if f.is_file()) / 1e6
    print(f"{app}: {size(app):.0f} MB, {len(libraries)} libraries, ffmpeg {'inside' if ffmpeg else 'not inside'}, "
          f"needs macOS {minimum_macos(binaries)} or newer ({arch})")
    print(f"{dmg}: {dmg.stat().st_size / 1e6:.0f} MB  (version {version}, build {build}, {commit})")


if __name__ == "__main__":
    main()
