# mobject-2: manim/mobject/mobject.py lines 1250-2500 (plus the Arrow / DashedLine / TipableVMobject overrides they depend on)

The 17 differences of the first reader were checked against the Manim 0.22.1 source and our code (src/core/mobject.cpp, native_methods and live_value in src/model/registry.cpp, the config handling in src/model/python_import.cpp). Nothing was built or edited. All 17 are confirmed, 0 uncertain, 0 refuted, and no extra differences were added. The tie to specific lines on both sides is the check, with the first reader's renderings as extra evidence for the high-impact ones. I did not re-render them myself.

## Confirmed

### Arrow.scale() and put_start_and_end_on() scale the arrow tip (high)
**Manim** (mobject/geometry/line.py:610-660, mobject/mobject.py:2077-2105): `Mobject.put_start_and_end_on` calls `self.scale`, which for an Arrow is `Arrow.scale`. It pops the tips, scales the shaft, calls `_set_stroke_width_from_length()` and adds the old tips back at their original size (unless `scale_tips=True`).
**Ours** (src/model/registry.cpp:2335-2336 and 2557-2568 -> VMobject::scale): the plain family scale, so the tip scales with the shaft and the stroke width is not re-limited.
**Example**
```python
ar = Arrow(LEFT, RIGHT, buff=0)
ar.put_start_and_end_on(LEFT * 5, RIGHT * 5)   # or ar.scale(5)
```
**How it was checked**: read both sides; first reader's frame shows a tip about 5x too large.
**Fix**: in the `scale` and `put_start_and_end_on` methods, when the object has `tip` / `start_tip` members (see `line_ends` in geometry.cpp:1096 for how tips are found), take them out of the family, scale the rest, call the arrow stroke-width limit, then re-attach them and reset the endpoints to the tip bases (as `add_tip` does). Add a `scale_tips` parameter to `scale`.

**Status**: fixed (arrow_scale in geometry.cpp: Arrow, DoubleArrow and Vector keep the tip size and re-limit the stroke width in scale, put_start_and_end_on, set_length and scale_to_fit_*; scale_tips parameter)

### arrow.get_end() returns the shaft end; DashedLine.get_start()/get_end() return ORIGIN (high)
**Manim** (arc.py:288-298, line.py:350-379): with a tip, `get_end()` is `tip.get_start()` (the tip point; likewise `get_start()` with a start tip). DashedLine returns the first dash's start / last dash's end.
**Ours** (registry.cpp:1927 and 1939): `start_point()` / `end_point()`, the object's own first / last point (mobject.cpp:124-125): the tip base for an Arrow, ORIGIN for a DashedLine (no own points).
**Example**
```python
arrow = Arrow(LEFT * 3, RIGHT * 3, buff=0)
d1 = Dot(arrow.get_end())
dl = DashedLine(LEFT * 3 + UP, RIGHT * 3 + UP)
d2 = Dot(dl.get_start())
```
**How it was checked**: read both sides; first reader's rendering (Dot at x = 2.65, and at the origin).
**Fix**: in `live_value` use `line_ends(m, s, e)` for `get_start` / `get_end` (it already handles tips; add the DashedLine case: first / last family member with points).

**Status**: fixed (live_value uses line_ends: tip points, first / last dash; Line3D / Arrow3D / Cone too)

### config.background_color = ... is ignored by the importer (high)
**Manim**: `config.background_color` is the scene background and the default colour of `BackgroundRectangle` (shape_matchers.py:119).
**Ours** (python_import.cpp:3454-3467): only numeric `pixel_width`, `pixel_height`, `frame_rate` are applied; a colour value is neither stored nor reported. `BackgroundRectangle` is always black (geometry.cpp:877).
**Example**
```python
config.background_color = WHITE
class T(Scene):
    def construct(self):
        t = Text("Hello", color=BLACK)
        t.add_background_rectangle()
        self.add(t); self.wait(1)
```
**How it was checked**: read the code (the `v.kind == Value::Num` branch is the only one that sets anything); first reader imported and rendered it (black on black).
**Fix**: handle `key == "background_color"` the same way as `self.camera.background_color` (python_import.cpp:3201-3206) and give `BackgroundRectangle` the project's background as default colour.

**Status**: fixed by the mobject-core area (importer reads config.background_color); not touched here

### to_edge / to_corner / shift_onto_screen use a fixed 14.22 x 8 frame (medium)
**Manim** (mobject.py:1733-1748, 1862-1881): the border is `config["frame_x_radius"]` / `["frame_y_radius"]`.
**Ours** (mobject.cpp:246-254): `fx = 8 * 16 / 9 / 2, fy = 4`; the importer drops `frame_width` / `frame_height` (python_import.cpp:3454-3467).
**Example**
```python
config.pixel_width = 1080; config.pixel_height = 1920
config.frame_width = 9; config.frame_height = 16
c = Circle().to_edge(LEFT)
```
**How it was checked**: read both sides; first reader's frame (circle outside the picture).
**Fix**: keep the frame size in the project (the renderer has `cam.frame_width()` / `frame_height`) and use it in `to_edge`, `to_corner`, `shift_onto_screen`, `is_off_screen`.
**Status**: fixed (the frame follows config.frame_width / frame_height: frame_config() is set by evaluate(), the importer reads the config lines; checked with a 9 x 16 frame)

### Mobject.replace() is not a native method (medium)
**Manim** (mobject.py:2048-2063): scale (or stretch both dims) to the other mobject's size, then `move_to` its centre.
**Ours**: no `replace` in native_methods; the same logic sits inline in `surround` (registry.cpp:2374-2390), so a call is kept as a Python-code step.
**Example**
```python
g = Rectangle()
g.replace(a, stretch=True)
```
**How it was checked**: grep for the method in registry.cpp (only `surround`); first reader's importer output.
**Fix**: add `Mth("replace", {mobject, dim_to_match=0, stretch=False}, ...)` and make `surround` call it, then scale by `(length + buff) / length`.
**Status**: fixed (native method replace(mobject, dim_to_match, stretch); surround uses the same code)

### shift() with several vectors is kept as Python (medium)
**Manim** (mobject.py:1391-1414): `shift(*vectors)` adds all of them.
**Ours** (registry.cpp:2290): one positional `vector`.
**Example**
```python
c = Circle()
c.shift(UP, RIGHT)
```
**How it was checked**: read both sides; importer output from first reader.
**Fix**: make `vector` variadic (a variadic positional parameter exists for `VGroup`-like entries) and sum.
**Status**: fixed (shift(*vectors): further vectors are a variadic parameter and are added to the first)

### about_edge / about_point missing on rotate, flip, stretch, apply_matrix, scale_to_fit_* (medium)
**Manim** (mobject.py:1473-1634, 1698-1714, 1886-1896): all go through `apply_points_function_about_point` and take `about_point` / `about_edge`.
**Ours** (registry.cpp:2337-2345, 2350-2356, 2581-2591): `rotate` has `about_point` only; `flip` and `stretch` have neither; `apply_matrix` and `scale_to_fit_*` lack some. The importer reports the missing parameter and keeps the whole call as Python.
**Example**
```python
b = Square()
b.rotate(PI / 4, about_edge=LEFT)
e = Square()
e.stretch(2, 0, about_edge=LEFT)
```
**How it was checked**: read the declarations; importer output from first reader.
**Fix**: reuse the `about(t, p)` helper that `scale` uses (registry.cpp:2335) in rotate, flip, stretch, apply_matrix and the fit methods, and add the `about_point` / `about_edge` parameters.
**Status**: fixed (rotate, flip, stretch and apply_matrix take about_point / about_edge through the about() helper; apply_matrix defaults to the origin like Manim; scale_to_fit_* already had them)

### put_start_and_end_on on a zero-length line or a closed shape throws (medium)
**Manim** (line.py:206-240, mobject.py:2077-2087): a Line with start == end is regenerated between the new points; any other mobject with coinciding first / last points is only shifted so its start is at `start`, with a warning.
**Ours** (registry.cpp:2561): `throw std::runtime_error("put_start_and_end_on: the object has no length")`; the object is then not drawn.
**Example**
```python
ln = Line(ORIGIN, ORIGIN)
ln.put_start_and_end_on(LEFT * 2 + UP * 2, RIGHT * 2 + UP * 3)
c = Circle(radius=0.3)
c.put_start_and_end_on(LEFT * 5, RIGHT)
```
**How it was checked**: read both sides; first reader's frame shows both objects missing.
**Fix**: replace the throw by `t.shift(start - cs)` (add a warning), and for a `Line` rebuild its points between start and end first.
**Status**: fixed (a zero-length Line is rebuilt between the new ends first, any other mobject is shifted to the start point with a warning instead of throwing)

### Getters not readable from the scene: get_boundary_point, get_x/y/z(direction), get_zenith, get_nadir (medium)
**Manim** (mobject.py:2439-2442, 2483-2489, 2499-2513).
**Ours** (registry.cpp:1904-1976): `live_value` has an `edges` map of five names, and `get_x` etc. only without an argument; the others give "cannot evaluate" and the objects built from them are dropped.
**Example**
```python
sq = Square()
d3 = Dot(sq.get_boundary_point(UR))
d4 = Dot([sq.get_x(LEFT), sq.get_y(UP), 0])
```
**How it was checked**: read `live_value`; first reader's warnings.
**Fix**: in `live_value` add `get_boundary_point` (the point of all points with the largest dot product), `get_x/y/z(dir)` (`get_critical_point(dir)[dim]`), `get_zenith` / `get_nadir` (`get_critical_point(OUT / IN)`).
**Status**: fixed (live_value: get_boundary_point, get_x / get_y / get_z(direction), get_zenith, get_nadir)

### next_to / move_to: submobject_to_align, index_of_submobject_to_align, coor_mask missing; move_to's first parameter is named `point` (low)
**Manim** (mobject.py:1808-1860, 2033-2046): `move_to(point_or_mobject, aligned_edge, coor_mask)`.
**Ours** (registry.cpp:2291-2310): none of the three, and `point` instead of `point_or_mobject`.
**Example**
```python
i.next_to(a, RIGHT, index_of_submobject_to_align=0)
j.move_to(UP * 2, coor_mask=np.array([0, 1, 0]))
```
**How it was checked**: read both sides.
**Fix**: add the parameters, rename `point` to `point_or_mobject` (keep `point` as an alias for old project files), multiply the shift by the mask.
**Status**: fixed (next_to: submobject_to_align, index_of_submobject_to_align, coor_mask; move_to: coor_mask and point_or_mobject as a keyword alias of `point`, which stays the stored name for old project files)

### align_to defaults to UP; Manim's default is ORIGIN (low)
**Manim** (mobject.py:2603-2625): `direction=ORIGIN`, nothing moves.
**Ours** (registry.cpp:2316): `V(UP)`.
**Example**
```python
a.align_to(b)
```
**How it was checked**: read both sides.
**Fix**: change the default to `V(ORIGIN)`.
**Status**: fixed (default direction is ORIGIN)

### Colour methods not ported (low)
`fade_to`, `set_color` with a list, `set_colors_by_radial_gradient`, `set_submobject_colors_by_(radial_)gradient`, `to_original_color` (mobject.py:2196-2257, vectorized_mobject.py:473). Ours: `set_color` takes one colour (registry.cpp:2607); only `set_color_by_gradient` exists. They are kept as Python, so the native render shows no change.
**Example**
```python
n = Square(); n.fade_to(BLACK, 0.5)
m = Square(); m.set_color([RED, BLUE])
```
**How it was checked**: grep of registry.cpp (no entries); importer output from first reader.
**Fix**: add `fade_to` (per family member `interpolate_color`), and let `set_color` accept a list by calling the gradient code.
**Status**: fixed (fade_to, set_colors_by_radial_gradient, set_submobject_colors_by_gradient / _radial_gradient, to_original_color (the constructor colour is kept in attrs orig_color_*); set_color with a list was already there)

### Other transforming methods of this range not ported (low)
`apply_complex_function`, `space_out_submobjects`, `scale_to_fit_depth` / `stretch_to_fit_depth`, `stretch_about_point`, `pose_at_angle`, `add_background_rectangle_to_submobjects` / `_to_family_members_with_points`, `match_updaters`, `repeat`, `reverse_points`, `align_on_border`, `apply_function_to_position` / `_to_submobject_positions` (mobject.py:1284-2161). None is in native_methods; each is a Python-code step. `apply_complex_function` and `add_background_rectangle_to_submobjects` are the most used.
**Example**
```python
o = NumberPlane(); o.apply_complex_function(lambda z: z**2)
x = Text("ab"); x.add_background_rectangle_to_submobjects()
```
**How it was checked**: grep of native_methods; importer output from first reader.
**Fix**: add them to native_methods; `apply_complex_function` can reuse the `ApplyComplexFunction` animation's function application.
**Status**: fixed (apply_complex_function, space_out_submobjects, stretch_about_point, pose_at_angle, add_background_rectangle_to_submobjects / _to_family_members_with_points, match_updaters, repeat, reverse_points, align_on_border, apply_function_to_position / _to_submobject_positions; scale_to_fit_depth / stretch_to_fit_depth were already there)

### resume_updating() does not run the updaters once with dt = 0; no `recursive` parameter (low)
**Manim** (mobject.py:1339-1363): clears the flag (recursively), then `self.update(dt=0, recursive=recursive)`.
**Ours** (registry.cpp:2503): only sets `updating_suspended = false` on the family.
**Example**
```python
m.suspend_updating()
self.play(dot.animate.shift(RIGHT * 3))
m.resume_updating()
c = m.copy()
```
**How it was checked**: read both sides.
**Fix**: after clearing the flag, run the updater pass with dt = 0 for that family (the code `evaluate` uses for the first frame of a play), add `recursive` to the three methods.
**Status**: fixed (resume_updating / suspend_updating take recursive; resume runs the updaters once with dt = 0)

### get_midpoint / point_from_proportion use 12 segments per curve; Manim 10 sample points (low)
**Manim** (vectorized_mobject.py:1500-1523, 1623-1683): `sample_points = 10` (9 segments); alpha outside [0, 1] and a mobject without points raise ValueError.
**Ours** (mobject.cpp:127-136, 154-170): 12 segments, alpha clamped, centre returned for no curves.
**Example**
```python
g = FunctionGraph(lambda x: x**3, x_range=[-2, 2])
d = Dot(g.point_from_proportion(0.3))
```
**How it was checked**: read both sides. Identical for straight lines, only slightly different for uneven curves.
**Fix**: `curve_length(p, 9)` computed over `linspace(0, 1, 10)`, i.e. 9 segments; throw on alpha outside [0, 1].
**Status**: fixed (9 chords per curve; live_value rejects alpha outside [0, 1] and a mobject without points; the internal calls keep clamping)

### get_color() looks at the family's fill opacity but returns the mobject's own fill colour (low)
**Manim** (vectorized_mobject.py:639-643): only the object's own fill opacities decide.
**Ours** (mobject.cpp:294-297): loops over the whole family.
**Example**
```python
g = VGroup(Dot(), Dot())
g.set_stroke(BLUE)
sq.match_color(g)
```
**How it was checked**: read both sides. Manim gives the group's stroke colour (BLUE); we give the group's untouched fill colour.
**Fix**: test only `fill_opacity > 0` of `this`.
**Status**: fixed (VMobject::get_color tests the own fill opacity only)

### A scene whose only step is self.wait() is imported with an empty timeline (low)
**Manim**: `Scene.wait()` waits 1 s, so the video is 1 s long.
**Ours** (python_import.cpp:3549-3553): a lone `Wait` of 1.0 s whose source contains `self.wait()` is removed as the exporter's placeholder; `info` shows 0 s.
**Example**
```python
c = Circle()
self.add(c)
self.wait()
```
**How it was checked**: read the code.
**Fix**: mark the exporter's placeholder with a label or comment and test that, not the step shape.
**Status**: fixed (the exporter marks its placeholder with "manimcpp: empty timeline"; a plain self.wait() is a 1 s step)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Taken from the first reader and not rechecked, except where noted above: shift (single vector); scale incl. about_point / about_edge; rotate about centre / about_point; rotate_about_origin; flip about centre; stretch about centre; apply_function and apply_matrix about the origin; center; to_edge / to_corner / shift_onto_screen for the default 16:9 frame; next_to; move_to; rescale_to_fit and the scale_to_fit / stretch_to_fit methods; set_coord / set_x / set_y / set_z; surround; put_start_and_end_on for plain non-degenerate lines; add_background_rectangle; set_color; set_color_by_gradient; fade; save_state / restore; get_critical_point and the edge / corner getters; width / height / length_over_dim; get_center_of_mass; clear_updaters; remove_updater; positional-argument acceptance in the importer.

## Not compared
ImageMobject / non-VMobject overrides of set_color, fade and the bounding box (images keep 3 corner points, Manim 4); get_extremum_along_dim / reduce_across_dimension / get_merged_array / get_all_points / nonempty_submobjects called directly; is_off_screen and depth as live values; apply_matrix with non-literal entries; Call steps and animate.<method> (assumed to share native_methods); numeric equality of rotations; set_color_by_gradient on Text / MathTex; the Python export of these methods; code after line 2500 apart from align_to and get_start/get_end.
