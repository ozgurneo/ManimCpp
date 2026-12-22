# ManimCpp

C++17 rewrite of Manim Community Edition with a Dear ImGui editor. Scenes are projects (JSON files, or a
Manim script such as `examples/intro.py`, which is imported into one): a list of objects plus a timeline of steps. The native engine previews and
renders them; anything not ported yet is exported as Python and rendered by Python Manim.
`README.md` is the user-facing description; this file is the working notes.

**On a machine that has not pulled since 22 December 2026** (the Windows PC): read `private/HANDOVER.md` first. The
repository became private, a second public one was added, the examples and `.vscode/` moved, and the code changed on the
Mac has not been compiled with MSVC yet. That file has the steps for the first pull and what to check.

## One source, three systems

The same source tree builds on Windows (MSVC), macOS (Apple Clang) and Linux (GCC or Clang). There are no per-system
branches or forks: a change made on one machine is pulled and built on the others.

| | Windows | macOS / Linux |
|---|---|---|
| Libraries (Cairo, Pango, GLFW) | vcpkg, from `vcpkg.json` | Homebrew / the distribution's packages, through pkg-config |
| Configure | `cmake --preset windows` | `cmake --preset unix` |
| Build | `cmake --build --preset release` | `cmake --build --preset unix -j` |
| Test | `ctest --preset release` | `ctest --preset unix` |
| Program | `build/Release/manimcpp.exe` | `build/manimcpp` |
| Debug build | `cmake --build --preset debug` -> `build/Debug/` | `cmake --preset unix-debug`, `cmake --build --preset unix-debug` -> `build-debug/` |

`.vscode/` is not in the repository (ignored by git): each machine keeps its own tasks and launch entries, so the
Windows and the Mac setup can differ. The CMake Tools buttons need nothing from it, only `CMakePresets.json`.

Rules that keep it that way:

- **Only standard C++17 in shared code.** MSVC and Clang each accept things the other rejects, so a change is only known
  to be good once both have compiled it. What MSVC lets through and Clang does not: a standard header that is only
  included through another one (`<cstdint>`, `<cstring>`, `<algorithm>`, `<functional>`, `<mutex>`, `<climits>`), and
  `x.get<T>()` inside a generic lambda or template where `x` depends on the template (`x.template get<T>()` is the
  standard spelling; `registry.cpp` has these). What Clang/GCC let through and MSVC does not: GCC extensions
  (`__attribute__`, statement expressions, variable-length arrays, `__builtin_*`), `M_PI` without `_USE_MATH_DEFINES`
  (use `PI` / `TAU` from `core/math.h`), POSIX headers and functions (`<unistd.h>`, `popen`, `strcasecmp`).
- **System calls live in few places**, each with a branch for both sides: `src/app/dialogs.cpp` (dialogs, window, folder
  watching, memory; its Cocoa part is `src/app/dialogs_mac.mm`, Objective-C++, compiled on macOS only),
  `src/app/tasks.cpp` (starting ffmpeg / Python), `src/core/tex.cpp` (starting LaTeX). Elsewhere, no
  `#include <windows.h>` and no POSIX header. A new system feature gets a function in `dialogs.cpp` that returns
  "not available" on the systems where it is not written yet, and `gui.cpp` keeps a fallback for that.
- **`#ifdef _WIN32` ... `#else`** is the usual split (the `#else` is macOS and Linux together); `#ifdef __APPLE__` only
  for what is really macOS-only. Never leave a system without a branch.
- **Paths**: `std::filesystem` and `/` in code; nothing may assume a drive letter, a backslash or `.exe`. File names are
  case-sensitive on Linux (and in `#include`), so spell them exactly as on disk.
- **Build script**: a change in `CMakeLists.txt` for one system goes inside `if(WIN32)` / `if(MSVC)` / `if(APPLE)` /
  `if(UNIX AND NOT APPLE)`. New libraries must be added to `vcpkg.json` **and** to the `brew` / `apt` lines in
  `README.md`, `docs/macos.md` and `.github/workflows/build.yml`.
- **Tests must not depend on the machine**: the default font, the installed fonts and whether LaTeX is there differ.
  Compare against a tolerance that covers the systems. The formulas the tests use are kept compiled in
  `tests/cache/Tex` (GitHub's machines have no LaTeX): a test with a new formula writes its `.svg` there when run on a
  machine with LaTeX, and that file is committed with the test.
- **Checking the other systems**: `.github/workflows/build.yml` builds and tests on all three on every push to `main`
  and every pull request. That is the only check of the systems you are not sitting at, so after a push look at the
  result on GitHub, and in a report say which shared files you changed and on which system you built.

## Build and run (Windows)

Toolchain: Visual Studio 2026 Build Tools (MSVC), its bundled CMake and vcpkg. No MSYS2.
Cairo, Pango, GLFW and pkgconf come from `vcpkg.json`; nlohmann/json and Dear ImGui are fetched by
CMake (`FetchContent`, or `third_party/<name>` if present).

```powershell
cmake --preset windows            # configure; the FIRST run builds the vcpkg libraries (20-40 min)
cmake --build --preset release    # -> build/Release/manimcpp.exe (+ DLLs, data/, tools/, examples/)
cmake --build --preset debug      # -> build/Debug/
ctest --preset release            # engine tests (tests/test_core.cpp)
build/Release/manimcpp.exe examples/intro.py     # editor
```

VS Code (with this machine's own `.vscode/`, which is not in the repository):

- **Ctrl+Shift+B** runs the `build` task (configures first if `build/` is missing).
- **F5** / the Run and Debug button: `Run editor (Release)`, `Debug editor`, `Debug tests`
  (`.vscode/launch.json`; each builds first).
- The CMake Tools status-bar Build / Debug / Run buttons use `CMakePresets.json`
  (configure preset `windows`, build preset `release` or `debug`, target `manimcpp`).
- Other tasks: `run editor`, `test`, `render example video`, `configure`.

Things that bite:

- The Windows user folder has non-ASCII characters, which breaks vcpkg's download scripts.
  `CMakeLists.txt` therefore points `VCPKG_DOWNLOADS` and the binary cache at `.vcpkg/` in the
  project. Do not delete `.vcpkg/` casually: it is what makes a re-configure take seconds
  instead of half an hour after `build/` is removed.
- The vcpkg triplet is `x64-windows-release` (release libraries only), used by both the Release and
  the Debug configuration.
- `python` on this machine is 3.14 **without Manim** (and without the `typst` package that `Typst` / `MathTypst` need). "Render with Python Manim" and
  `tools/sync_manim.py` need `pip install manim` first. `data/manim_api.json` was generated from
  Manim 0.22.1.
- FFmpeg must be on `PATH` (or set in Render > ffmpeg) for MP4 export.
- The executables carry `src/app/utf8.manifest` (UTF-8 process code page), which is what makes paths with
  non-ASCII characters work in `fopen`, `std::fstream`, `_popen` and `argv`. Keep it on every new executable.
- `LNK1104 cannot open manimcpp.exe` means the editor is still running. Close it (or rename the locked exe) and rebuild.
- vcpkg: the toolchain is the copy bundled with the Build Tools; the libraries are per project in
  `build/vcpkg_installed`. `C:\src\vcpkg` (the user's standalone clone) is older than the `builtin-baseline` in
  `vcpkg.json`, so using it means either updating that clone or pinning an older baseline, and in both cases
  rebuilding the libraries (over an hour). Ask before doing either.

## Build and run (macOS, Linux)

```bash
brew install cmake pkgconf pango cairo glfw ffmpeg       # macOS; the apt line for Linux is in README.md
cmake --preset unix                                      # Release, into build/
cmake --build --preset unix -j                           # -> build/manimcpp (+ data/, tools/, examples/)
ctest --preset unix
./build/manimcpp examples/intro.py                     # editor
```

Built and tested on macOS 27 (Apple Silicon, Apple Clang 21, Homebrew Pango 1.59 / Cairo 1.18 / GLFW 3.5) in December
2026. Linux has not been built by hand; the CI job is its only check. [docs/macos.md](docs/macos.md) has the details:
which editor features are Windows-only today and how to check that the build draws correctly.

- The default Python command is `python3`; the system one on macOS is too old for Manim, so "Render with Python Manim"
  needs a newer Python with `pip install manim` (`Settings::python` in `src/app/tasks.h`).
- `Text` without a font uses the system's default (Verdana here, another one on Windows), exactly as Manim does, so text
  sizes differ a little between machines. Name a font that is installed on both when it has to match.

`-DMANIMCPP_BUILD_GUI=OFF` gives a command-line-only build on every system.

The macOS application users download (`ManimCpp.app` in a .dmg, with its libraries and ffmpeg inside) is made by
`python3 packaging/macos/make_dmg.py` from the `unix` build and published by the `dmg` job of the GitHub workflow on every
push to `main`; see "Release version" in [docs/macos.md](docs/macos.md).

## Command line

```
manimcpp [project.json | scene.py | folder]  editor (a folder opens in the Explorer; also --folder dir)
manimcpp scene.py --follow                   editor locked, the scene refreshes whenever the file is saved
manimcpp scene.py --player                   mini player: a small 16:9 window on top, follows the file
manimcpp render  p.json out.mp4 [--encoder auto|cpu|h264_qsv|...] [--threads N] [--fast]   (--fast: one pass, docs/engine.md)
manimcpp frame   p.json <t> out.png [--all]  one frame; compare against `manim -s`
manimcpp python  p.json [out.py]             Manim Python export
manimcpp import  scene.py [out.json]         Manim Python -> project (prints typo warnings and notes)
manimcpp info    p.json                      timeline, warnings
manimcpp classes                             every Manim class, native or python
manimcpp coverage                            native classes vs. the Manim API, parameter by parameter
manimcpp --screenshot out.png [p.json]       editor screenshot (testing)
manimcpp value script.py name ...            (for tools/flatten_manim.py) the number of each ValueTracker named, after the timeline
manimcpp trackers script.py                  (for tools/flatten_manim.py) every value each ValueTracker has at a frame
```

Wherever a `p.json` is read, a Manim script (`.py`) can be given instead; it is imported first (`load` in `main.cpp`).
`examples/` holds only `intro.py`, the one example that is published.

## Two repositories: private for working, public for users

- **This repository (`origin`, `ozgurneo/Manim-Cpp`, with the hyphen) is private** and has everything, including `private/` (the author's own scenes; not
  copied into the build or the application). Commit and push here as usual, from Windows and from the Mac.
- **The public repository** (git remote `public`, `ozgurneo/ManimCpp`, without the hyphen) is what users see and download from. It only ever changes through
  `python3 packaging/publish.py`, which takes the last commit here, leaves out what `packaging/publish-exclude.txt`
  lists (`private/` at least) and pushes the rest as one new commit. It gets neither this history nor these commit
  messages. Never `git push public` by hand: that would send the private history.
- Before a publish: add what changed for users to the top of `CHANGELOG.md` (a new `## x.y.z (date)` section) and
  raise `VERSION` in `CMakeLists.txt` to match. The newest section becomes the text of the release on GitHub. (Not
  `vcpkg.json`: changing that file makes the Windows job build its libraries again.)
- Publish only when asked to. Before: tests pass here, and for a change in shared code the Windows build was checked
  (on the Windows machine, or with "Run workflow" on the private repository's Actions tab).
- The GitHub workflow runs by itself only on the public repository (every push; a push to `main` also replaces the
  .dmg on its Releases page). On the private one it only runs when started by hand.
- Something that must not become public goes into `private/`, or its path into `packaging/publish-exclude.txt`.

The Windows downloads are made by `python packaging/windows/make_zip.py --installer` from the Release build: the folder as
a `.zip`, and `ManimCpp-Windows-x64-Setup.exe` (Inno Setup, `packaging/windows/installer.iss`; per user, the program works in
`Documents\ManimCpp`). Both carry `ffmpeg.exe` (the one on PATH, or `--ffmpeg`; `prepare_environment` puts the program's
folder first on PATH when it is there). The `windows` job of the workflow makes them on every push to `main` of the public
repository, with the newest gyan.dev "essentials" FFmpeg.

`MANIMCPP_STARTUP=1` in the environment prints, for the editor, the time of every step from `main` to the first frames
on screen (`startup_mark` in `src/app/tasks.cpp`). PowerShell: `$env:MANIMCPP_STARTUP=1; build/Release/manimcpp.exe examples/intro.py`.

## Layout

| Path | What |
|---|---|
| `src/core/math.h`, `color.cpp` | `Vec3`, constants (`UP`, `TAU`...), Manim colour names |
| `src/core/mobject.*` | `VMobject`: cubic Bezier points (4 per curve, like Manim), family, transforms, style, `align_data` / `interpolate` |
| `src/core/geometry.*` | Mobject constructors as free functions returning `MobPtr` (`Circle()`, `Arrow()`, `Text()`, `Axes()`...). `Text` uses Pango; outlines are cached |
| `src/core/rate_functions.*` | All 45 Manim rate functions, looked up by name |
| `src/core/animation.*` | `Animation` base (`begin` / `interpolate` / `finish` / scene hooks), `Create`, `Write`, `Transform` family, `AnimationGroup` |
| `src/core/svg.*` | Small SVG reader (`parse_svg`, `SVGMobject`): enough for dvisvgm's output and ordinary drawings |
| `src/core/tex.*` | `MathTex`, `Tex` and what is built from them (`DecimalNumber`, `Variable`, `BraceLabel`, `Label`...): `latex` -> `dvisvgm` -> outlines, cached in `media/Tex` and in memory |
| `src/core/graphing.*` | `Graph` / `DiGraph`, `PolarPlane`, `BarChart`, `SampleSpace`, `ArrowVectorField`, `StreamLines` (numpy's PCG64 for the start points), `ImplicitFunction` (port of the `isosurfaces` package), boolean operations on Bezier outlines, `polylabel` / `LabeledPolygram` |
| `src/core/expr.*` | `Lambda`: evaluates the Python lambdas Manim takes as parameters (numbers and 3-vectors, `np.` / `math.` functions) |
| `src/core/renderer.*` | Cairo image-surface renderer (`render_mobjects`), `Frame` = BGRA pixels |
| `src/model/manim_api.*` | Loads `data/manim_api.json` (every Manim class, parameter, default) |
| `src/model/registry.*` | Parameter schemas. Native classes registered with `M(...)` / `A(...)` / `Animate(...)`; all other Manim classes generated from the API as Python-only entries |
| `src/model/project.*` | `Project` (objects + steps), JSON load/save, `evaluate(project, t)`, `to_python()` |
| `src/model/python_import.cpp` | `Project::from_python()` (the inverse of `to_python`), the typo check ("did you mean"), `python_completions()` for the editor's autocomplete |
| `src/app/gui.cpp` | The whole editor (one file, global `g` app state) |
| `src/app/tasks.*` | Video export, PNG export, `BackgroundJob`, shell helpers, `import_script` (a script, with Python once when it computes) |
| `src/main.cpp` | CLI dispatch, then `run_gui` |
| `tools/sync_manim.py` | Introspects the installed Manim and writes `data/manim_api.json` |
| `tools/flatten_manim.py` | Runs a script against a stand-in `manim` module and writes it as plain statements (objects, method calls, `self.play`), with tables for the updaters that compute. Started by `import_script`; asks `manimcpp value` / `manimcpp trackers` for what only the engine knows |
| `src/core/three_d.*` | `Surface`, `Sphere`, `Cube`, `Cone`, `Cylinder`, `Line3D`, `Arrow3D`, `Torus`, polyhedra, `ConvexHull3D`, `ThreeDAxes` |
| `tools/compare_video.py` | `script.py video.mp4`: imports the script and compares `manimcpp frame` with frames of a video Manim rendered from it (side-by-side images in `media/compare_video/`). Thin lines in a compressed video make the percentage large; look at the images |
| `tools/compare_manim.py` | Renders ~610 frames (every native mobject and animation) with Manim and with `manimcpp frame`, reports the pixel difference, writes side-by-side images to `media/compare/` |

## Rules most changes need

- **Stateless evaluation.** `evaluate(project, t)` rebuilds every object from its parameters and replays the timeline up to
  `t`. Nothing is carried between frames (scrubbing, preview, export and the render threads all rely on it). Keep `evaluate`
  free of shared mutable state.
- **Manim's exact names.** Parameter, method and class names must be Manim's: the Python export, the default sync from
  `manim_api.json` and the coverage report all match on the name. A `null` parameter value means "Manim's default".
- **Follow Manim's source, quirks included.** Defaults, order of operations and odd behaviour are copied on purpose; the list of
  things that were wrong once is in [docs/engine.md](docs/engine.md#matching-manim). Read it before touching geometry, styles,
  animations or the renderer, and run `tools/compare_manim.py` afterwards (needs a Python with Manim; `--skip-manim` reuses
  the reference images).
- **Native vs Python-only.** `MobjectDef::native` / `AnimationDef::native`; the preview skips Python-only entries.
- **The importer does not run Python**, it unrolls the script. What it can and cannot convert: [docs/importer.md](docs/importer.md).
  One exception, outside the importer: a script the importer leaves Python code in (it computes its objects: NumPy fits,
  helpers with `**kwargs`, comprehensions over data) is run once by the user's Python through `tools/flatten_manim.py`
  (`import_script` in `src/app/tasks.cpp`), and the plain statements that writes are imported instead. Python needs what the
  script imports, not Manim; without Python the first result stays. See "Scripts that compute" in docs/importer.md.
- **Editor changes** go in `src/app/gui.cpp`; test them with `manimcpp --screenshot out.png ...` (switches per feature in
  [docs/editor.md](docs/editor.md)).

## Detailed notes

- [docs/engine.md](docs/engine.md): parameters, methods, composite animations, LaTeX, lambdas, cameras, 3D, updaters,
  coordinate systems, mobjects made by methods, parts of objects, the "Matching Manim" list, thin native classes.
- [docs/importer.md](docs/importer.md): Python import (unrolling, helper functions, classes, NumPy arrays, ManimGL) and what stays
  a Python-code step.
- [docs/editor.md](docs/editor.md): preview editing, Explorer, Follow file, Mini player, Value trackers, the playback cache,
  video export and encoders.

## Porting a Manim class

1. Implement it in `src/core/geometry.cpp` (mobject) or `src/core/animation.cpp` (animation),
   following Manim's source and defaults.
2. Register it in `src/model/registry.cpp` with `M(...)` or `A(...)`, using Manim's parameter names.
3. Add a check to `tests/test_core.cpp` and a case to `tools/compare_manim.py`; run it.
4. `manimcpp coverage` shows what is still missing: nothing, every class of the Manim API has a native entry (249 of 249).
   Some are thin on purpose (they only raise in Manim, or are Manim's broken classes): see
   [docs/engine.md](docs/engine.md#thin-native-classes).
5. What the importer still keeps as Python code: [docs/importer.md](docs/importer.md#not-converted).

## Conventions

- Namespace `mc`. 4-space indent, 120 columns, compact one-line bodies as in the existing code.
- Mobjects are `MobPtr` (`std::shared_ptr<VMobject>`); there are no per-class C++ types, the class
  name lives in `type_name`.
- The code is compiled by MSVC, Clang and GCC: standard C++17 only, `<cmath>` constants come from `math.h` (`PI`, `TAU`).
  See "One source, three systems" above.
