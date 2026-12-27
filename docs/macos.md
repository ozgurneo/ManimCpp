# Building on macOS

**State (December 2026).** The project builds and its tests pass on macOS 27 (Apple Silicon, Apple Clang 21, Homebrew
Pango 1.59 / Cairo 1.18 / GLFW 3.5), from the same source as the Windows build. The editor opens and draws; some of its
features fall back to a simpler version (list below). Most development is still done on Windows with MSVC, so a change
made there can fail to compile here; the rules that prevent that are in `CLAUDE.md` under "One source, three systems".

What the first build needed: `.template get<T>()` in seven lines of `src/model/registry.cpp`, and a wider tolerance in
the one test that measures text in the system's default font. Check 2 below (stroke cache) found no difference on the
two example projects. Check 3 and the Python Manim tools have not been run here.

## Build

```bash
xcode-select --install                                   # compiler, if not there yet
brew install cmake pkgconf pango cairo glfw ffmpeg
cmake --preset unix                                      # Release, into build/
cmake --build --preset unix -j
ctest --preset unix                                      # the `release` test preset is Windows-only
./build/manimcpp examples/intro.py                     # editor
```

A debug build goes into its own folder: `cmake --preset unix-debug && cmake --build --preset unix-debug -j` gives
`build-debug/manimcpp`. In VS Code, select the configure preset "macOS / Linux (Release)". (`.vscode/` is each machine's own and not
in the repository.)

- The output is `build/manimcpp` (single-configuration generator, so no `build/Release/`). `data/`, `tools/` and
  `examples/` are copied next to it; the program finds `data/manim_api.json` relative to the executable.
- nlohmann/json and Dear ImGui are downloaded by CMake (`FetchContent`). GLFW comes from Homebrew; if CMake does not find
  it, it downloads and builds GLFW 3.4 itself.
- On Apple Silicon Homebrew lives in `/opt/homebrew`. If `pkg_check_modules` cannot find `pangocairo`, check
  `pkg-config --modversion pangocairo` and `PKG_CONFIG_PATH` before touching `CMakeLists.txt`.
- Everything in `CLAUDE.md` under "Build and run (Windows, this machine)" (vcpkg, `.vcpkg/`, the triplet, `LNK1104`,
  the UTF-8 manifest, `python` being 3.14) is about the Windows machine and does not apply here.
- Optional: `latex` and `dvisvgm` on `PATH` (MacTeX or BasicTeX) for `MathTex` / `Tex`; `pip install manim` for
  "Render with Python Manim", `tools/sync_manim.py` and `tools/compare_manim.py`. The default Python command here is
  `python3` (`Settings::python` in `src/app/tasks.h`); macOS' own `python3` (3.9) is too old for Manim.

## Compile errors to expect after a change made on Windows

MSVC is lenient where Clang is not. Typical cases:

- A standard header that MSVC pulls in through another one: `<cstdint>` (`uintptr_t`, `uint64_t`), `<cstring>`,
  `<algorithm>`, `<functional>`, `<mutex>`, `<atomic>`, `<chrono>`, `<climits>` (`INT_MAX`). Add the include in the file
  that needs it.
- `r.get<double>()` on a value whose type depends on a template or on a generic lambda's `auto` parameter: Clang wants
  `r.template get<double>()` (MSVC accepts both).
- OpenGL is deprecated on macOS: warnings only, silenced by `GL_SILENCE_DEPRECATION` in `CMakeLists.txt` under
  `if(APPLE)`.
- Warnings are not errors in this project; do not start cleaning up warnings.

Fix what stops the build with the smallest change, and keep it building on Windows: no Clang- or GCC-only extensions,
platform code inside `#ifdef _WIN32` / `#ifdef __APPLE__`, and system calls in `src/app/dialogs.cpp` (that file exists so
that system headers stay out of `gui.cpp`). You cannot test the Windows build from the Mac, so say in your report which
shared files you changed.

## What is Windows-only today

All of these compile on macOS; those not written for it return "not available" and the editor uses the fallback. They
are in `src/app/dialogs.cpp`; what needs Cocoa is in `src/app/dialogs_mac.mm` (Objective-C++, built on macOS only) and
called from there.

| Function | Windows | macOS today |
|---|---|---|
| `physical_memory()` | the machine's RAM | the machine's RAM (`sysconf`) |
| `watch_folder()` / `watch_poke()` | the system reports a write to the source file's folder | false: the editor looks at the file ten times a second |
| `pick_folder()` | the system's folder dialog | the system's folder dialog (`NSOpenPanel`, in `dialogs_mac.mm`) |
| `window_own_titlebar()` and friends | menus drawn in the title bar, the editor's own window buttons at the right | the same bar, with the system's three round buttons kept at its left (`src/app/dialogs_mac.mm`) |
| `window_fullscreen()` | borderless window over the monitor | false: GLFW's full screen |

The first one changes results (the preview's frame memory is `clamp(physical_memory() / 4, 1.5 GB, 12 GB)`, `kCacheLimit`
in `gui.cpp`) and is done. The others are comfort; ask the user before spending time on them.

Already handled for macOS in `gui.cpp`: an OpenGL 3.2 core context with `#version 150`, no extra UI scaling (macOS scales
the framebuffer), the system font `/System/Library/Fonts/SFNS.ttf` for the interface. On macOS the video encoder setting "auto" is
libx264 (`pick_video_encoder` in `src/app/tasks.cpp`); Apple's hardware encoder is chosen by name.

Why: measured on an M1 (8 GB, ffmpeg 9.1, 25 December 2026), `--encoder cpu` against `--encoder h264_videotoolbox`:

| Scene | exact, hardware | exact, libx264 | `--fast`, hardware | `--fast`, libx264 |
|---|---|---|---|---|
| `examples/intro.py`, 1080p, 11 s | 2.3 s | 1.1 s | 1.9 s | 1.0 s |
| `examples/peak_fitting.py`, 1080p, 29 s | 5.1 s | 3.4 s | 4.7 s | 2.9 s |
| the same at 4K | 16.4 s | 10.3 s | 15.9 s | 9.7 s |

The hardware encoder's files were about three times the size (4K: 11.1 MB against 3.7 MB). It encodes 4K at about 50
frames a second whatever its speed options are and takes most of a second to start; the frames are drawn faster than
that. (Before the exact render played a scene once, the hardware encoder was a little ahead on a heavy exact render;
it no longer is.)

The title bar on macOS: the window keeps the system's title bar, made transparent and without a title, and the content
reaches under it (`NSWindowStyleMaskFullSizeContentView`). Clicks there then go to the editor, so the menus work, and the
bar no longer moves the window by itself: a click on the empty part of the menu bar is caught by an event monitor and
passed on with `performWindowDragWithEvent:`, a double click there zooms or minimizes as the system setting says. GLFW
drops that style when the frame is switched off and on (mini player, full screen): `window_titlebar_restore` puts it
back. A screenshot made with `--screenshot` does not show the three buttons (it reads the editor's own pixels).

`mac_app_menu` must also call `setActivationPolicy:NSApplicationActivationPolicyRegular`: GLFW does that only inside
its own menu bar code, and without it a program that is not a bundle (`build/manimcpp` from a terminal) is never the
active application, so no typed key reaches it. That was missing from 0.1.0 to 0.1.5, and the start-up times below
were measured on a program in that state. As a regular application it is 350-400 ms to the first frame, about what it
was before the menu bar change; the font thread is the part of the saving that is real.

Start-up (M1, `MANIMCPP_STARTUP=1`, `examples/intro.py`): the first frame is on screen about 220-280 ms after `main`,
down from 350-390 ms. Most of what is left is the system's (`glfwInit` 40-50 ms, the window 60-80 ms). Two things made the
difference: the application menu is built in `dialogs_mac.mm` (`mac_app_menu`) instead of by GLFW, whose own costs about
70 ms at the first poll of events, and the first use of Pango (40-90 ms, it reads the system's fonts) happens on a thread
while the window is made (`Warm` in `run_gui`; this one is for every system).

## Check that it draws correctly

Pictures need not match the Windows build pixel for pixel: Pango uses another font backend on macOS and the installed
fonts differ, so text outlines can differ (a font named in a script that is not installed is replaced by a relative, see
`available_family` in `src/core/geometry.cpp`). What must hold is that the build agrees with itself. Three checks, in this
order:

```bash
B=./build/manimcpp
# 1. the engine tests
ctest --test-dir build --output-on-failure

# 2. the kept strokes give the same pixels as Cairo's own stroking: every pair of files must be identical
for p in examples/*.py; do n=$(basename "$p" .py)
  for t in 1 2.5 4; do
    MANIMCPP_STROKE_CACHE=0   $B frame "$p" $t /tmp/off_${n}_$t.png >/dev/null 2>&1
    MANIMCPP_STROKE_CACHE=all $B frame "$p" $t /tmp/all_${n}_$t.png >/dev/null 2>&1
    cmp -s /tmp/off_${n}_$t.png /tmp/all_${n}_$t.png || echo "DIFFERENT $n t=$t"
  done
done

# 3. the fast render gives the same video as the exact one (libx264 is deterministic; a hardware encoder is not)
for p in examples/*.py; do n=$(basename "$p" .py)
  $B render "$p" /tmp/exact_$n.mp4 --encoder cpu        >/dev/null 2>&1
  $B render "$p" /tmp/fast_$n.mp4  --encoder cpu --fast >/dev/null 2>&1
  cmp -s /tmp/exact_$n.mp4 /tmp/fast_$n.mp4 || echo "DIFFERENT $n"
done
```

Check 2 matters most on a new machine. The stroke cache (`stroke_path` in `src/core/renderer.cpp`, described in
[engine.md](engine.md) under "What is not drawn again") blends an opaque colour with a copy of the arithmetic that Cairo
uses internally. That was matched against the Cairo that vcpkg builds on Windows; Homebrew's Cairo may be another version.
If check 2 reports differences, do not ship them: set the default to off (`mode` in `StrokeMasks`) for macOS, report it,
and look at how large the differences are before trying to fix the arithmetic.

Check 3 has known exceptions that are not macOS problems: a scene without updaters that contains an animation whose frame
depends on the frame before (Wiggle; `examples/intro.py` is one) differs slightly during and after that step, and a
`TracedPath` is sampled differently. The reasons are in [engine.md](engine.md) under "The fast render: one pass".

For the editor: `$B --screenshot /tmp/editor.png examples/intro.py` writes a picture of the window and exits, and
`--render-cache fast` (or `on`) added to that renders the preview frames first and prints
`cache: N of M frames, ... MB`. Look at the screenshot: the window layout was only ever seen at Windows scaling.

## "Release version"

The `unix` preset is a Release build that runs from the build folder and uses Homebrew's libraries. What users install
is made from it by `packaging/macos/make_dmg.py`:

```bash
cmake --preset unix && cmake --build --preset unix -j
python3 packaging/macos/make_dmg.py        # -> dist/ManimCpp.app and dist/ManimCpp-macOS-arm64.dmg
```

- `ManimCpp.app` holds the program, ffmpeg (the one on `PATH`, Homebrew's GPL build), every non-system library both
  need in `Contents/Frameworks` (their references rewritten to `@loader_path` / `@executable_path`, so nothing of
  Homebrew is needed on the user's Mac), and `data/`, `tools/`, `examples/` in `Contents/Resources`
  (`find_data_file` looks there).
- It is signed ad hoc (Apple Silicon runs nothing unsigned), not with a Developer ID, and not notarized: macOS refuses
  the first start of a downloaded copy until the user allows it in System Settings > Privacy & Security. The steps are
  in `README.md` and in the note inside the .dmg. With a Developer ID this would be `codesign` with that identity plus
  `notarytool` in the script, and the certificate as secrets of the GitHub repository.
- GLFW makes `Contents/Resources` the working folder of an application bundle at `glfwInit`
  (`GLFW_COCOA_CHDIR_RESOURCES`); `run_gui` switches that off. With it on, the editor (not the command line) wrote
  `media/`, the LaTeX cache and its settings into the application, which is read-only when it runs from the .dmg or
  from where the system moved a downloaded copy ("translocation"). Test the editor from a read-only mount, not only
  the command line: `hdiutil attach -readonly` the .dmg and run `--screenshot` from it.
- A program started from the Finder has `/` as its working folder and a `PATH` without Homebrew or LaTeX.
  `prepare_environment` (`src/app/tasks.cpp`, called first in `main`) puts the application's own ffmpeg and the usual
  folders on `PATH` and, for the installed application, works in `~/ManimCpp` (examples are copied there once).
- The application needs the macOS version it was built on or newer (Homebrew's libraries are built for the system they
  are installed on). The script prints that version; the GitHub job therefore builds on the oldest runner there is.
- The job `dmg` in `.github/workflows/build.yml` runs the script on every push to `main` and replaces the release
  called `latest`; `README.md` links to it. The .dmg is not kept in the repository (`dist/` is ignored).
- The icon is `packaging/macos/icon/icon.png` (1024 px, the manim++ mark, drawn by `make_icon.swift` in that folder).
  The script makes the `.icns` from it.
- Not there: opening a file by dropping it on the application, an Intel build, a check for updates.

## Keeping it working

After a change made on the Mac, the Windows build is checked by the `windows` job of `.github/workflows/build.yml`
(and the other way round by its `macos` job). `build/`, `build-debug/` and the files in `/tmp` do not belong in a commit.
