# ManimCpp

A C++ rewrite of [Manim Community Edition](https://www.manim.community/) with a graphical editor
(Dear ImGui). You build scenes by clicking instead of writing Python: pick objects and animations from
a library, edit every parameter in an auto-generated inspector, arrange steps on a timeline, scrub and
play a live preview, and export an MP4 video or a ready-to-run Manim `.py` file.

ManimCpp is an independent project. It is not affiliated with, or endorsed by, the Manim Community project or 3Blue1Brown.

![Editor](docs/editor.png)

**Does it draw the same as Manim?** Of 648 compared frames, 624 are identical in every byte. The largest differences are scenes that
Manim itself draws differently each time it is started: [see them, with the reasons](docs/differences/README.md).

## How it relates to Manim

* **Native C++ engine.** Vectorised mobjects (cubic Bezier paths, like Manim's `VMobject`), the
  same alignment, interpolation, lag and timing rules as Manim, all 45 rate functions, and a Cairo +
  Pango renderer that draws exactly like Manim's Cairo camera (frame 8 units tall, the same stroke
  widths and text sizes). Side-by-side renders of `examples/intro.py` match Manim 0.22.1 frame for
  frame. The native engine needs no Python.
* **Every Manim class is available in the editor.** `tools/sync_manim.py` reads your installed Manim
  and writes `data/manim_api.json`, with all 218 Mobject and Animation classes, every constructor
  parameter, and its type and default. Classes not yet ported to C++ still show up in the library (in
  orange), with an editor for each of their parameters. The C++ preview skips them; **Render with
  Python Manim** renders them.
* **Staying current with Manim.** Choose **Manim > Upgrade Manim (pip) and sync** (or run
  `python tools/sync_manim.py --upgrade`). New classes and parameters appear in the library right
  away. Changed defaults reach the native C++ classes too. The **Sync & coverage** window lists what
  changed since the last sync and which Manim parameters the C++ classes don't support yet.
  Behaviour that Manim changes inside its own code can't be picked up this way. That still needs
  porting by hand: see *Porting a class* below.

Native today: 138 of Manim's 144 mobjects and 71 of its 74 animations (and `always_redraw`, `banner.expand()`) (`manimcpp coverage` lists them and what is still missing), plus the `.animate` methods (also chained: `sq.animate.scale(2).shift(UP)`) and all rate functions.

| | Native C++ |
|---|---|
| Mobjects | Circle, Dot, Ellipse, Arc, Annulus, Sector, Square, Rectangle, RoundedRectangle, Triangle, RegularPolygon, Star, Polygon, Line, DashedLine, Arrow, DoubleArrow, Vector, ArcBetweenPoints, CurvedArrow, CurvedDoubleArrow, Text, NumberLine, Axes, NumberPlane, VGroup, SurroundingRectangle, BackgroundRectangle, Underline, Cross |
| Animations | Create, Uncreate, Write, Unwrite, DrawBorderThenFill, FadeIn, FadeOut, GrowFromCenter, GrowFromPoint, GrowFromEdge, GrowArrow, SpinInFromNothing, Transform, ReplacementTransform, TransformFromCopy, FadeToColor, ScaleInPlace, ShrinkToCenter, Indicate, Wiggle, ShowPassingFlash, Circumscribe, Rotate, MoveAlongPath, LaggedStart (per step) |
| `.animate` | shift, move_to, scale, rotate, set_color, set_fill, set_stroke, set_opacity, next_to, to_edge, stretch, flip |

The table shows the core set. Also native: `MathTex`, `Tex`, `Title`, `BulletedList`, `DecimalNumber`, `Integer`, `Variable`,
`BraceLabel`, `Label`, `LabeledLine` / `LabeledArrow` / `LabeledDot` (these need `latex` and `dvisvgm` on `PATH`, e.g. MiKTeX or
TeX Live; compiled formulas are cached in `media/Tex`), `SVGMobject`, `FunctionGraph` and `ParametricFunction` (the function is a
Python lambda, evaluated natively), every arrow tip class and `tip_shape`, `AnimationGroup` / `LaggedStart` / `Succession` /
`LaggedStartMap` with animations inside, `TransformMatchingShapes` / `TransformMatchingTex`, `ApplyPointwiseFunction`, `Homotopy`,
`ComplexHomotopy`, `ApplyComplexFunction`, `PhaseFlow`; `Paragraph`, `Matrix` and `Table` with their variants, numbers on `NumberLine`
and `Axes`; saved state (`save_state` / `Restore`, `generate_target` / `MoveToTarget`), `ChangeDecimalToValue` / `ChangingDecimal`,
`TypeWithCursor`; `PolarPlane` (with `add_coordinates()`), `BarChart`, `SampleSpace`, `ArrowVectorField`, `StreamLines`,
`ImplicitFunction`, `Union` / `Intersection` / `Difference` / `Exclusion`, `LabeledPolygram`, `VDict`; `ApplyMethod`, `ApplyFunction`,
`UpdateFromFunc` / `UpdateFromAlphaFunc` (lambdas that call methods on their argument: `lambda m, a: m.set_opacity(a)`), `ChangeSpeed`;
`MarkupText` (Pango markup and Manim's `<gradient>` tag), `ImageMobject` (PNG files), `Graph` / `DiGraph` (layouts `"spring"`,
`"circular"`, `"shell"` or a dict of positions; Manim's spring layout is random, here it is the same algorithm with a fixed start).

3D scenes are native too: a project can be a `ThreeDScene` (scene settings, or `class X(ThreeDScene)` in imported code) with
camera steps on the timeline (`set_camera_orientation`, `move_camera`, ambient and "3D illusion" rotation,
`add_fixed_in_frame_mobjects`, `add_fixed_orientation_mobjects`). `Surface`, `Sphere`, `Cube`, `Prism`, `Cone`, `Cylinder`,
`Line3D`, `Arrow3D`, `Torus`, the polyhedra, `ConvexHull3D` and `ThreeDAxes` are projected, sorted by depth and shaded the way
Manim's Cairo `ThreeDCamera` does it. `AnimatedBoundary` and `TracedPath` follow the time they have been in the scene
(`TracedPath(dot.get_center)`; a traced frame re-evaluates the earlier frames, so long traces preview slowly).

The methods of coordinate systems are native: `graph = ax.plot(lambda x: x**2)`, `plot_parametric_curve`, `plot_polar_graph`,
`plot_implicit_curve`, `plot_line_graph`, `plot_derivative_graph`, `plot_antiderivative_graph`, `plot_surface`, `get_area`,
`get_riemann_rectangles`, `get_graph_label`, `get_axis_labels`, `get_vertical_line`, `get_horizontal_line`, `get_lines_to_point`,
`get_vertical_lines_to_graph`, `get_T_label`, `get_secant_slope_group`, `add_coordinates`. Arguments may read the scene
(`Dot(ax.c2p(2, 1))`, `Line(a.get_center(), b.get_center())`, `ax.i2gp(3, graph)`), objects can be copied (`d2 = dot.copy()`), parts can be
used wherever an object is (`tex[0]`, `group[1:3]`, `ax.x_axis`), and a constructor may be written inside a call (`VGroup(Circle(), Square())`).
A script that computes what it draws (a fit with NumPy or SciPy, helper functions, objects made in comprehensions over
data, updaters that redraw a curve from arrays) is run when it is opened. ManimCpp does that
itself for Python and NumPy as scenes use them. With other libraries or data files your Python is started once, which needs Python with the packages the script imports, not Manim; the editor says "Importing ..."
while it runs.

To need that Python only once, use File > Manimize (or `manimcpp manimize scene.py`). It writes `scene_manimized.py`, the same
script with the computed values written in, which needs only Manim and opens here without Python, and `scene_value_updater.py`,
which computes the values again and changes nothing else in the scene. Give a library call its own line (`z = zscore(data)`):
one inside a drawing statement stays as it is.

Other scripts are read without Python:

`for` / `while` loops, `if` / `else`, variables, list comprehensions, f-strings and one-line functions are unrolled when a script is
imported: a loop becomes its body once per item (`d = Dot()` in a loop makes `d_0`, `d_1`, ...). What the importer still keeps as
Python: blocks whose condition or items depend on something only Python knows (`random`, a mobject's size), loops with
`break` / `continue`, and functions that keep state from one frame to the next.

Helper functions are followed: one that builds objects is unrolled at each call, and one that is called at every frame
(`always_redraw(get_dot)`, `mob.add_updater(update_cover)`, `axes.plot(signal)`, a function called inside a lambda) becomes a single
lambda, with `if` / `else` turned into `a if c else b`. NumPy arrays work as parameters
(`axes.plot_line_graph(x_values=np.linspace(...), y_values=2 * np.abs(np.cos(PI * d / x)))`, masks, `np.unique`, `np.sort`,
`np.concatenate`), also when they depend on a tracker. ManimGL scripts (`from manimlib import *`) are read with their names
translated (`ShowCreation`, `TexText`, `frame.set_euler_angles`...). `tools/compare_video.py script.py video.mp4` compares an
imported script with a video Manim rendered from it. A font that is not installed (`font="Menlo"` on Windows) is replaced by the
closest installed one instead of Pango's proportional fallback.

Updaters are native when they are a lambda calling methods on its argument: `label.add_updater(lambda m: m.next_to(dot, UP))`,
`sq.add_updater(lambda m, dt: m.rotate(dt))`, `always_redraw(lambda: Line(ORIGIN, dot.get_center()))`. Their arguments may read
the scene (`tracker.get_value()`, `dot.get_center()`, `get_x()`, `get_corner(UL)`, `sq.width`...), so a `ValueTracker` drives
whatever follows it. A method call between two steps (`sq.set_color(GREEN)` after a `self.play`) is a *Call* step on the
timeline. A project with updaters is evaluated frame by frame, so its preview gets slower towards the end of a long scene.
`ManimBanner` has its animations: `Create(banner)`, `banner.expand()`, `Unwrite(banner)`.

`MovingCameraScene` and `ZoomedScene` are native: `self.camera.frame`, `self.zoomed_camera.frame` and `self.zoomed_display` are
objects of the project (animate them to pan and zoom), with `self.camera.auto_zoom(...)`, `self.activate_zooming()` and the two
zoom animations. `Code` is native as well; its colours come from Pygments, so a `python` with Pygments must be on `PATH`
(`pip install pygments`, or set `MANIMCPP_PYTHON`). Without it a small built-in highlighter is used and a warning says so.

`Typst` and `MathTypst` are native too and need the `typst` Python package (`pip install typst`) for that same `python`;
their `select()` is not ported.

Still through Python Manim: images that are not PNG, the other graph layouts, and Python the importer cannot unroll
(blocks that depend on `random` or on a mobject's size, functions that keep state between frames, custom mobject classes).

## Download (macOS)

For a Mac with Apple Silicon (M1 or newer) there is a ready application, rebuilt from every change:

**[ManimCpp-macOS-arm64.dmg](https://github.com/ozgurneo/ManimCpp/releases/latest/download/ManimCpp-macOS-arm64.dmg)**
(all downloads: [Releases](https://github.com/ozgurneo/ManimCpp/releases))

1. Open the .dmg and drag **ManimCpp** onto **Applications**. To update later, download it again, do the same and choose
   Replace.
2. The first start: the application is not signed with an Apple Developer ID, so macOS refuses to open it once. Open
   System Settings > Privacy & Security, scroll down and click **Open Anyway** (or run
   `xattr -dr com.apple.quarantine /Applications/ManimCpp.app` in the Terminal).

Ordinary Manim scripts open with nothing else installed. A script that computes what it draws (NumPy, SciPy ...) is
run once with Python, so it needs Python with the packages it imports: on a new Mac, `xcode-select --install`, then
`python3 -m pip install numpy scipy` (the editor shows the exact commands when something is missing).

FFmpeg is inside the application, so video export works as it is. Formulas (`MathTex`, `Tex`) need LaTeX on the Mac
(MacTeX), "Render with Python Manim" needs Python with Manim. Started from the Finder, ManimCpp works in the folder
`ManimCpp` in your home folder: videos go to `ManimCpp/media`, the example scenes are in `ManimCpp/examples`.

## Download (Windows)

For 64-bit Windows 10 or 11 there is an installer, rebuilt from every change:

**[ManimCpp-Windows-x64-Setup.exe](https://github.com/ozgurneo/ManimCpp/releases/latest/download/ManimCpp-Windows-x64-Setup.exe)**

1. Start it. ManimCpp is then in the Start menu; no administrator rights are needed. To update later, run a newer one.
2. The program is not signed, so Windows may show "Windows protected your PC". Click **More info**, then **Run anyway**.

Installed, ManimCpp works in `Documents\ManimCpp`: videos go to its folder `media`, the examples are in `examples`.
Uninstalling (Windows Settings > Apps) leaves that folder alone.

Without installing: **[ManimCpp-Windows-x64.zip](https://github.com/ozgurneo/ManimCpp/releases/latest/download/ManimCpp-Windows-x64.zip)**
is the same program as a folder. Unpack it anywhere and start `manimcpp.exe`; it works in the folder it is started from.

Both have FFmpeg inside, so video export works as it is. Not inside: LaTeX, which formulas (`MathTex`, `Tex`) need (MiKTeX
or TeX Live), and Python, which scripts that compute and "Render with Python Manim" need.

## Building

The same source builds on Windows, macOS and Linux; `.github/workflows/build.yml` builds and tests all three.

You need a C++17 compiler, CMake 3.21 or newer (for the presets), pkg-config, Cairo, Pango and FFmpeg (for video).
GLFW, Dear ImGui and nlohmann/json are downloaded automatically by CMake. For Python Manim features
you also need Python with `pip install manim`.

**Linux (Debian/Ubuntu)**

```bash
sudo apt install build-essential cmake pkg-config libpango1.0-dev libcairo2-dev libglfw3-dev ffmpeg
cmake --preset unix && cmake --build --preset unix -j
./build/manimcpp examples/intro.py
```

**macOS (Homebrew)**

```bash
brew install cmake pkgconf pango cairo glfw ffmpeg
cmake --preset unix && cmake --build --preset unix -j
./build/manimcpp examples/intro.py
```

**Windows (Visual Studio 2026 Build Tools: MSVC, CMake and vcpkg)**

```powershell
cmake --preset windows            # the first run builds Cairo, Pango and GLFW with vcpkg (20-40 minutes)
cmake --build --preset release
build/Release/manimcpp.exe examples/intro.py
```

**Windows (MSYS2, UCRT64 shell)**

```bash
pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,pkgconf,pango,cairo,glfw,ffmpeg}
cmake -S . -B build -G "MinGW Makefiles" && cmake --build build -j
./build/manimcpp.exe examples/intro.py
```

The build copies `data/`, `tools/` and `examples/` next to the executable. Use
`-DMANIMCPP_BUILD_GUI=OFF` for a command-line-only build (for servers).

## Using the editor

| Area | What it does |
|---|---|
| **Explorer** (far left, Ctrl+B) | *File > Open folder*: the folder's Manim scripts with their scenes, and its projects. Click a scene to open it in the editor. *Hide* / Ctrl+B / *View > Explorer* hides and shows it; the folder is remembered. |
| **Library** (left) | Every Manim class, by category. Green = native C++, orange = Python Manim. Click a mobject to add it (with an automatic Create/Write step), click an animation to add it to the selected play step or as a new step. |
| **Objects** | Scene objects. Drag rows to reorder; **start** = visible from the beginning (`self.add`). |
| **Preview** | Live render at the playhead. Click to select, drag to move (Shift snaps to 0.25). *Editor view* shows every object at once for layout work. *Render* (next to Play) renders the preview's frames in the background so that playing is smooth; the line above the timeline's steps is green where frames are rendered and red where they are not, or where an edit made them out of date. Right click: where the object moves (before / after outlines, both can be dragged), edit a group's members one by one (also double click; Enter closes), edit the function of an `always_redraw` object or an updater. *Links* outlines what moves with the selected object (green) and what it follows (purple). *Guide*: point at a position or direction in the Inspector and the preview shows what it is measured from: ORIGIN and the scene's axes, another object, a side of the object or of the picture. |
| **Inspector** (right) | Every parameter of the selection: sliders, angle fields in degrees, colour pickers with Manim's named colours, direction presets (UP, DL, ...), object pickers, rate functions with curve previews. Unchecked = Manim's default (left out of the exported code). `extra_kwargs` passes any other Python keyword argument. |
| **Timeline** (bottom) | `self.play` / `self.wait` / `self.add` / `self.remove` / camera / raw Python steps. Click to select and jump, drag blocks to reorder, click the ruler to scrub. A play step can stagger its animations (LaggedStart). |
| **Value trackers** (F7, *View > Value trackers*) | Every `ValueTracker` of the scene: its value at the playhead, its value over the whole timeline as a curve (click or drag it to scrub; the steps that change it are shaded), **Changed by** (the animations and calls that set it, with the value before and after) and **Read by** (the `always_redraw` objects, updaters and animations that use it, with the expression). Click a row to go to the step or select the object; *Edit function* opens the lambda. |

Menus: **File** (open/save `.json` projects, view and export the Python code, render), **Manim**
(sync, upgrade, coverage, render with Python Manim). Shortcuts: Space play/pause, Left/Right step a
frame, Ctrl+Z / Ctrl+Y undo/redo, Del delete, Ctrl+S save, F5 code, F6 render, F7 value trackers.

## Command line

```bash
manimcpp render  examples/intro.py out.mp4     # C++ engine -> ffmpeg
manimcpp frame   examples/intro.py 4.5 f.png    # one frame (add --all for editor view)
manimcpp python  examples/intro.py scene.py     # Manim code; then: manim -qh scene.py IntroScene
manimcpp info    examples/intro.py              # timeline and warnings
manimcpp classes                                  # every Manim class and whether it is native
```

## Project layout

```
src/core/     engine: math, colours, VMobject, geometry + text, rate functions, animations, Cairo renderer
src/model/    manim_api (reads manim_api.json), registry (parameter schemas), project (timeline, evaluation, Python export)
src/app/      Dear ImGui editor, background jobs, video export
tools/        sync_manim.py - Manim introspection
data/         manim_api.json - generated, ship it or regenerate it
examples/     intro.py demo
tests/        engine checks against values measured in Manim
```

## Porting a class from Manim to C++

1. Implement it in `src/core/geometry.cpp` (mobjects) or `src/core/animation.cpp` (animations),
   following Manim's source. Keep Manim's defaults.
2. Register it in `src/model/registry.cpp` with `M(...)` or `A(...)`, using **Manim's exact
   parameter names**. Then the Python export, the defaults sync and the coverage report all work.
3. Add a check to `tests/test_core.cpp`, and compare a frame with Manim (`manimcpp frame` against
   `manim -s`).

The class turns green in the library and previews live.

## Changes

What is new in each version: [CHANGELOG.md](CHANGELOG.md).

## Licence

ManimCpp is released under the [MIT licence](LICENSE). It follows the design, the names and the behaviour of
[Manim Community](https://www.manim.community) (MIT licence), and `data/manim_api.json` is generated from it. It uses
Cairo, Pango and their dependencies (LGPL), GLFW (zlib), Dear ImGui and nlohmann/json (MIT). The macOS download also
contains FFmpeg as built by Homebrew (GPL version 3 or later), as a separate program. The Windows download contains the
libraries as DLLs, each with its licence in the folder `licenses`, and the Microsoft Visual C++ runtime.

## Roadmap

Value trackers that drive other objects and `add_updater`, function graphs on Axes (`plot`), `Code`,
an OpenGL renderer, and a native file dialog.
