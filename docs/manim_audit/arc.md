# arc: mobject/geometry/arc.py

The second reader compared all 13 findings of the first reader with Manim 0.22.1's `arc.py` (and `Mobject.surround`, `replace`, `put_start_and_end_on`, `line.py` for overrides of `get_start` / `get_end`) and with `src/core/geometry.cpp`, `src/model/registry.cpp` and the importer. Result: 13 confirmed, 0 uncertain, 0 refuted, 0 added. Seven of them were reproduced with `manimcpp import`, `info` and `frame` (files in the scratchpad `audit/arc-verify/`); the others are read from both sources. Python Manim is not installed, so Manim's side is from its source only.

## Confirmed

### Circle.surround is not ported (high)
**Manim** (`arc.py:673-723`): `Circle.surround` does `replace(mobject, dim_to_match, stretch)`, sets `self.width = sqrt(w**2 + h**2)` of the mobject, then `scale(buffer_factor)` with default 1.2. `Mobject.surround` (buff 0.25) is overridden.
**Ours** (`registry.cpp:2374-2390`): one `surround` method for all types, with the `Mobject.surround` formula and parameter `buff`. `buffer_factor` is unknown.
**Example**
```python
sq = Square(side_length=2)
c1 = Circle().surround(sq)
c2 = Circle().surround(sq, buffer_factor=2.0)
```
**How it was checked**: read both; importer reproduced: "surround has no parameter 'buffer_factor'", `c2` kept as Python and later statements fail with "no object named 'c2'".
**Fix**: in the `surround` method, when the target `type_name` is Circle or derived from it (Circle, Dot, Ellipse, Annulus, Sector...), take `buffer_factor` (default 1.2) instead of `buff`: replace, set width to `hypot(w, h)` of the other object (scale uniformly), then `scale(buffer_factor)`.
**Status**: fixed (surround takes buffer_factor for Circle, Dot, Ellipse, Annulus...: width = hypot(w, h), then scale)

### get_start() / get_end() of a mobject with a tip return the stem, not the tip (high)
**Manim** (`arc.py:288-298`): `get_end()` is `self.tip.get_start()` when there is a tip, `get_start()` likewise with `start_tip`. `line.py` only overrides them in `DashedLine`, so Arrow, Line, CurvedArrow all inherit this.
**Ours** (`registry.cpp:1927, 1939`, `mobject.cpp:124-125`, `project.cpp:576`): `m.start_point()` / `m.end_point()`, the stem's anchors, which `add_tip` has shortened.
**Example**
```python
a = Arrow(LEFT*3, RIGHT*3, buff=0)
d = Dot(a.get_end(), color=RED)     # Manim: (3, 0, 0)
```
**How it was checked**: rendered `frame`: the dot sits at x about 2.65, the arrow head ends at 3.0.
**Fix**: in `live_value` (and the `project.cpp:576` use), for `get_start` / `get_end` look for a tip child (`is_arrow_tip`) at the end / start and return its tip point (first point of the tip); fall back to the stem point. `get_length` already goes through `line_ends`.
**Status**: fixed (get_start / get_end / get_start_and_end use line_ends; traced_point_func too)

### arc_center is silently ignored for Circle, Sector, AnnularSector, Annulus, Ellipse (medium)
**Manim** (`arc.py:320-343, 1016-1031, 1100-1108`): `Arc.__init__` takes `arc_center`; `generate_points` shifts by it; Circle, Ellipse, Sector pass `**kwargs` on; AnnularSector builds both arcs around it; Annulus shifts by it.
**Ours** (`registry.cpp:431-444, 657-659`; `geometry.cpp:56-95, 939-949`): only `Arc` has the parameter. For the others the importer stores `arc_center=[...]` in `extra_kwargs` without a note and the builder never reads it.
**Example**
```python
c = Circle(arc_center=[4, 2, 0], radius=0.5)
s = Sector(radius=1, arc_center=[-5, 2, 0], angle=60*DEGREES)
```
**How it was checked**: imported and rendered: both shapes appear at the origin; no warning from `import` or `info`.
**Fix**: add `Pv("arc_center", V(ORIGIN))` to these registry entries, pass it to `Arc` (it already has the `c` argument) / shift the result (Annulus, Sector, AnnularSector). Impact lowered from high: an uncommon keyword, but the result is silently wrong.
**Status**: fixed (arc_center parameter on Circle, Ellipse, Annulus, Sector and AnnularSector)

### CurvedArrow / CurvedDoubleArrow ignore radius, tip_length, tip_shape, tip_shape_start / tip_shape_end, tip_style (high)
**Manim** (`arc.py:610-631`, `465-489`, `100-176`): kwargs go to `ArcBetweenPoints` (radius overrides angle, negative radius flips the side) and to `add_tip(tip_shape=...)`; `tip_length` and `tip_style` come from `TipableVMobject`.
**Ours** (`registry.cpp:650-653`, `geometry.cpp:896-918`): only `start_point`, `end_point`, `angle`; tip length fixed at 0.35, filled triangle.
**Example**
```python
m4 = CurvedArrow(2*LEFT, 2*RIGHT, radius=-5)      # Manim's own docs example
m5 = CurvedArrow(2*LEFT+UP, 2*RIGHT+UP, tip_length=0.8)
m6 = CurvedDoubleArrow(ORIGIN, 2*RIGHT, tip_shape_start=ArrowCircleTip)
```
**How it was checked**: imported and rendered: `radius=-5` is drawn as the default quarter arc (kept in `extra_kwargs`, no note); `tip_shape_start` gets "CurvedDoubleArrow has no parameter 'tip_shape_start'".
**Fix**: add `radius` (reuse `arc_angle_for_radius`), `tip_length`, `tip_shape`, `tip_shape_start`, `tip_shape_end` to both registry entries; give `CurvedArrow` (geometry.cpp) a tip length and the tip builder the same shape choice as `Arrow`.
**Status**: fixed (radius, tip_length, tip_shape, tip_shape_start / tip_shape_end, tip_style; built with the generic add_tip)

### add_tip() is not a native method (medium)
**Manim** (`arc.py:114-224`): `add_tip` works on any Arc or Line, and shortens the curve to the tip base.
**Ours**: no `Mth("add_tip")`; the logic exists only inside the constructors (`geometry.cpp:249-255, 896-918`).
**Example**
```python
arc = Arc(angle=PI).add_tip()
line = Line(LEFT, RIGHT)
line.add_tip(at_start=True, tip_length=0.2)
```
**How it was checked**: importer: "kept as Python: arc = Arc(angle=PI).add_tip()  (.add_tip() is not available in the editor)"; every later use of `arc` is kept as Python.
**Fix**: add a method `add_tip(tip_shape, tip_length, tip_width, at_start)` in `native_methods()` that calls the existing tip placement and `put_start_and_end_on`; `get_tip` / `get_tips` / `pop_tips` can follow.
**Status**: fixed (native method add_tip(tip_shape, tip_length, tip_width, at_start))

### ArcPolygon ignores arc_config (medium)
**Manim** (`arc.py:1229-1256`): `arc_config` is a dict or a list of dicts handed to each `ArcBetweenPoints` (radius, angle, colour...).
**Ours** (`registry.cpp:669-671`, `geometry.cpp:967-980`): not a parameter; goes to `extra_kwargs` silently.
**Example**
```python
ap = ArcPolygon([0,0,0],[2,0,0],[0,2,0], arc_config={'radius': 1.7, 'color': RED})
```
**How it was checked**: imported and rendered: all arcs use angle PI/4 and are white; no note.
**Fix**: add an `arc_config` parameter (Python text) and read per-arc `radius` / `angle` / colour in the builder, or at least warn when it is given.
**Status**: fixed (arc_config as a dict or a list of dicts: radius, angle (default TAU / 4 when a config is given), colour and stroke keys)

### Sector has another point order and curve count (medium)
**Manim** (`arc.py:1016-1031, 1055-1056`): `Sector` is `AnnularSector(inner_radius=0)`: inner arc (8 degenerate curves at the centre), line to the end of the outer arc, reversed outer arc (8 curves), line back: 18 curves, starting at the centre.
**Ours** (`geometry.cpp:88-95`): outer arc forwards (8), line to ORIGIN, line back to the start: 10 curves, starting on the rim.
**Example**
```python
s = Sector(radius=2, angle=120*DEGREES, fill_opacity=0.5)
self.play(Create(s), run_time=2)
```
**How it was checked**: read both. The still picture is the same; `Create`, `Transform`, `point_from_proportion`, dashes walk the path and differ.
**Fix**: build `Sector` as `AnnularSector(0, radius, angle, start_angle)` (the function already exists, `geometry.cpp:939`) and set `type_name`.
**Status**: fixed (Sector is AnnularSector(0, radius): 18 curves starting at the centre)

### LabeledDot only takes a string label (medium)
**Manim** (`arc.py:894-914`): `label` may be `str`, `Tex`, `MathTex` or `Text`; a mobject is used as is.
**Ours** (`registry.cpp:903-907`): `label` is `PK::String`.
**Example**
```python
ld = LabeledDot(Tex("42", color=RED))
ld2 = LabeledDot(Text("ii", color=BLUE))
```
**How it was checked**: importer: "kept as Python ... (cannot read Tex("42", color=RED) for label)".
**Fix**: let `label` accept a nested constructor (as the importer already does for constructors inside calls: it creates an object and passes its name), and size the dot from that object.
**Status**: fixed (label accepts a Tex / MathTex / Text object, used as it is; a string is still a black MathTex)

### Circle.from_three_points, point_at_angle, get_arc_center, move_arc_center_to, pop_tips / get_tip(s), stop_angle missing (medium)
**Manim**: `arc.py:758-786, 725-756, 407-443, 236-269`.
**Ours**: not in `live_value` or the method table.
**Example**
```python
c = Circle(radius=2)
s = Square(side_length=0.25).move_to(c.point_at_angle(PI/2))
c4 = Circle.from_three_points(LEFT, LEFT + UP, UP * 2, color=RED)
d = Dot(Arc(radius=2, angle=PI/2).get_arc_center())
```
**How it was checked**: importer output "kept as Python" for `from_three_points`; `info`: "warning: s2: cannot evaluate c3.point_at_angle(PI/2)" (reproduced: the square is not placed).
**Fix**: add `point_at_angle` (`point_from_proportion((angle / TAU) % 1)`), `get_arc_center` (normals of the first two anchors) to `live_value`; `move_arc_center_to` as a method; `Circle.from_three_points` as an importer-recognised constructor.
**Status**: fixed (Circle.from_three_points as an importer-recognised constructor; point_at_angle, get_arc_center, stop_angle as live values; move_arc_center_to and pop_tips as methods; get_tip / get_tips as objects made by a method (copies of the tips))

### stroke_color on a CurvedArrow leaves the tip fill white (low)
**Manim** (`arc.py:172-173`): the tip takes `self.get_color()` for fill and stroke; for an unfilled arc that is the stroke colour, so `stroke_color=RED` gives a red tip.
**Ours** (`registry.cpp:228-238`, `geometry.cpp:209-216`): the tip is built white, `apply_common` sets only `stroke_color` on it (width 0).
**Example**
```python
m = CurvedArrow(2*LEFT, 2*RIGHT, stroke_color=RED)
```
**How it was checked**: read both (the first reader rendered it).
**Fix**: in `apply_common`, for arrow tips copy the resulting stroke colour of the parent into the tip's fill and stroke when the parent has no fill.
**Status**: fixed (apply_common gives the tips the shaft's get_color(); checked with a frame: red tip)

### Arc handles use d_theta / 3 instead of 4/3 * tan(d_theta / 4) (low)
**Manim** (`arc.py:396-405`): `factor = 4 / 3 * np.tan(d_theta / 4)`.
**Ours** (`geometry.cpp:39-54`): `dt / 3`. For a Circle: 0.26522 vs 0.26180; the curve middle is at 0.99902 of the radius.
**Example**
```python
c = Circle(radius=3.5)
a = Arc(radius=3, angle=TAU, num_components=5)
```
**How it was checked**: both formulas read; the numbers are computed.
**Fix**: replace `dt / 3` by `4.0 / 3.0 * std::tan(dt / 4)`. Note that Circle and Dot picture tests in `tools/compare_manim.py` may change by sub-pixel amounts.
**Status**: fixed (factor = 4 / 3 * tan(d_theta / 4))

### ArcBetweenPoints: too small a radius is accepted; points with different z are turned in the xy plane only (low)
**Manim** (`arc.py:473-492`; `mobject.py:2077-2099`): `radius < halfdist` raises `ValueError`; `put_start_and_end_on` rotates about the cross product of the vectors.
**Ours** (`geometry.cpp:932-937, 29-37`): `arc_angle_for_radius` returns the fallback angle; the local `put_start_and_end_on` uses `atan2` of x and y and rotates about OUT.
**Example**
```python
a = ArcBetweenPoints(LEFT, RIGHT, radius=0.5)      # Manim: ValueError
b = ArcBetweenPoints(ORIGIN, [1, 0, 1])             # in a ThreeDScene
```
**How it was checked**: radius case reproduced (drawn as a quarter arc, no warning); the z case read from the code.
**Fix**: throw (evaluation warning) when `radius < half`; in the local helper rotate about `normalize(cross(cv, tv))` by the angle between them (OUT when the cross is 0).
**Status**: fixed (radius < half the distance throws, as Manim raises ValueError; put_start_and_end_on rotates about cross(cv, tv) in 3D)

### A scene that only adds mobjects and calls self.wait() imports with 0 steps (low)
**Manim**: `self.wait()` is a 1 s wait.
**Ours** (`python_import.cpp:3549-3553`): a lone `Wait` step of 1.0 s whose script contains `self.wait()` is dropped on purpose ("what the exporter writes for an empty timeline"). `import` prints "1 objects, 0 steps", `info` "Total 0.00 s" (reproduced).
**Example**
```python
c = Circle()
self.add(c)
self.wait()
```
**How it was checked**: reproduced, then found the deliberate rule in the importer.
**Fix**: mark the exporter's own empty-timeline wait (a comment line in the export) and drop only that one; or keep as is and document it. Outside the arc unit.
**Status**: fixed (the exporter marks its placeholder with "manimcpp: empty timeline"; a plain self.wait() is a 1 s step)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Arc anchors, curve count (`num_components - 1`), scale-then-shift by `arc_center` (in `Arc`), negative radius; Circle (8 curves, RED, radius None becomes 1); Dot (WHITE, fill 1, stroke 0, radius 0.08); AnnotationDot defaults; LabeledDot with a string; Ellipse (stretch to width, then height); AnnularSector point order and defaults; Annulus (outer circle plus reversed inner circle); CubicBezier; ArcBetweenPoints radius to angle formula, negative radius, angle 0; ArcPolygon (arcs as submobjects plus their points, style on the polygon); ArcPolygonFromArcs; TangentialArc; CurvedArrow tip placement and the CurvedDoubleArrow second tip; tip stroke width 0 when `stroke_width` is passed; `scale()` of a CurvedArrow scales the tip; `get_length` with tips. `Line(path_arc)` builds its arc from a symmetric placeholder and `put_start_and_end_on`, which gives the same arc as Manim's `ArcBetweenPoints` (a similarity of the same curve).

## Not compared
Position_tip's second rotation for 3D (out-of-plane tips, `_init_positioning_axis`); tip shapes other than the filled triangle on arcs; `normal_vector`; `Annulus(mark_paths_closed)`; the OpenGL `init_points` path; `get_arc_length` sampling differences that could change `int()` truncation in ArcPolygonFromArcs; an ArcPolygonFromArcs member without points; `Line` / `Arrow` themselves (`line.py`); `fill_color` on a CurvedArrow (Manim's tip takes the stroke colour of an unfilled arc, ours gets the fill colour on the whole family); the exact version string of the unpacked Manim source.
