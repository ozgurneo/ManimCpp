# vmobject-2: mobject/types/vectorized_mobject.py lines 1050-2100 (and utils/bezier.py as used there)

Compared against src/core/mobject.* (plus registry.cpp native_methods, live_value and the importer). The first reader listed 8 differences. After re-reading both sides and re-running the importer, `info` and `frame`: 8 confirmed, 0 uncertain, 0 refuted. The last finding was widened by one detail (the empty-source case of pointwise_become_partial). Reproduction scripts and output are in the audit scratch folder `vmobject-2-verify/` (t1.py, t3.py).

## Confirmed

### Path-building methods are not native (high)
**Manim** (vectorized_mobject.py:883 start_new_path, 929/961/987/1009 add_*_to, 1064 close_path, 1069 add_points_as_corners, 1205 add_subpath, 1210 append_vectorized_mobject, 796 set_points, 859 append_points): a VMobject built point by point has that path.
**Ours** (registry.cpp native_methods, only set_points_as_corners :2574 and set_points_smoothly :2577; helpers exist in mobject.cpp:79-107 but are not registered): every such call is a Python-code step; the object stays empty in the native preview and render.
**Example**
```python
b = VMobject(stroke_color=GREEN)
b.start_new_path(LEFT * 3)
b.add_line_to(LEFT * 3 + UP)
b.add_line_to(LEFT * 2 + UP)
b.close_path()
self.add(b)
```
**How it was checked**: `manimcpp import` prints "kept as Python: b.start_new_path(...)", ... for each call; the object is empty. A chained form `h = VMobject().set_points(...).shift(UP)` is kept whole, the name is unknown, and later statements that mention it are kept as Python too.
**Fix**: register `start_new_path`, `add_line_to`, `add_cubic_bezier_curve_to`, `add_quadratic_bezier_curve_to`, `add_smooth_curve_to`, `add_points_as_corners`, `close_path`, `set_points`, `append_points` as `Mth(...)` in native_methods, calling the mobject.cpp helpers (add the missing quadratic and smooth variants following Manim :961 and :1009). Also make them work as constructor chains.
**Status**: fixed (start_new_path, add_line_to, add_cubic_bezier_curve(_to), add_quadratic_bezier_curve_to, add_smooth_curve_to, add_points_as_corners, close_path, set_points, append_points, clear_points, add_subpath registered; start_new_path pads the dangling point like Manim)

### make_smooth / make_jagged / change_anchor_mode are not native (medium)
**Manim** (:1165-1203): recomputes the handles of every family member and subpath (smooth: spline handles; jagged: 1/3 and 2/3 between anchors).
**Ours**: VMobject::make_smooth (mobject.cpp:410) is internal only; make_jagged does not exist; neither is in native_methods.
**Example**
```python
f = Square().make_smooth()
g = Circle().make_jagged().shift(LEFT * 3)
self.add(f, g)
```
**How it was checked**: import notes "kept as Python: f = Square().make_smooth() (.make_smooth() is not available in the editor)", and "no object named 'f'" for the later self.add (reproduced).
**Fix**: add `Mth("make_smooth")`, `Mth("make_jagged")`, `Mth("change_anchor_mode", mode)` in native_methods; implement make_jagged as handles at 1/3, 2/3 per curve of each subpath over the family.

**Status**: fixed (make_smooth, make_jagged, change_anchor_mode are native)

### Point and curve getters cannot be read from the scene (medium)
**Manim**: get_anchors, get_start_anchors, get_end_anchors, get_last_point, points[i], get_num_curves, get_arc_length, proportion_from_point, get_nth_curve_points (:1057, 1467, 1577, 1685, 1741-1797).
**Ours**: registry.cpp live_value (~:1904-1976) knows get_start, get_end, get_vertices, get_midpoint, point_from_proportion only.
**Example**
```python
c = Circle(radius=2)
sq = Square()
d3 = Dot(c.get_anchors()[2])
d5 = Dot(sq.get_last_point())
self.add(c, sq, d3, d5)
```
**How it was checked**: `manimcpp info` gives "warning: d3: cannot evaluate c.get_anchors()[2]" and the same for d5 (reproduced).
**Fix**: add these names to live_value (anchors = points at index % 4 in {0, 3}; arc_length and num_curves exist in VMobject; proportion_from_point needs a port of proportions_along_bezier_curve_for_point).

**Status**: fixed (get_anchors, get_start/end_anchors, get_all_points, get_first/last_point, get_num_curves, get_arc_length, get_nth_curve_points, proportion_from_point readable)

### insert_n_curves, pointwise_become_partial, get_subcurve are not available to scripts (medium)
**Manim**: :1895, :1990, :2088.
**Ours**: mobject.cpp:308 / :428 and geometry.cpp:1289 are internal; no native_methods or mobject_method entry.
**Example**
```python
sq = Square()
sq.insert_n_curves(20)
self.add(sq)
self.play(sq.animate.apply_function(lambda p: p + 0.3 * np.sin(3 * p[1]) * RIGHT))
```
**How it was checked**: import notes "kept as Python: sq2.insert_n_curves(20)" (reproduced); the later apply_function then bends a 4-curve square instead of a 24-curve one.
**Fix**: add `insert_n_curves(n)` as a method calling VMobject::insert_n_curves; add `pointwise_become_partial` and `get_subcurve` as mobject_method entries (get_subcurve = subcurve_points of geometry.cpp:1289 with Manim's a > b wrap-around for closed paths).

**Status**: fixed (insert_n_curves, pointwise_become_partial and get_subcurve are native)

### A lambda rate_func on an animation is silently dropped (medium; outside this unit)
**Manim**: Animation.__init__(rate_func=...) is called on alpha, also in finish() (interpolate(1) gives alpha = rate_func(1)).
**Ours**: python_import.cpp:896-905 moves a rate_func that is no known name into `extra_kwargs`; the JSON has "rate_func": null and "extra_kwargs": "rate_func=lambda t: 0.5 * t"; evaluate never reads it.
**Example**
```python
half = Circle()
self.play(Create(half, rate_func=lambda t: 0.5 * t))
self.wait()
```
**How it was checked**: imported t3.py, `manimcpp frame t3.json 1.2` shows a full circle (Manim leaves half a circle). No import warning is printed.
**Fix**: let the RateFunc parameter hold a lambda (evaluated with `Lambda` from expr.*) or at least print an importer note when a rate_func is only kept for export.

**Status**: fixed (rate_func accepts a lambda (Lambda evaluator) and is exported verbatim)

### Curve length uses 12 chords instead of Manim's 9 (low)
**Manim** (:1517-1521): sample_points = 10 -> `np.linspace(0, 1, 10)`, 9 chords per curve.
**Ours** (mobject.cpp:127-136): `curve_length(p, samples = 12)`, used by arc_length :148 and point_from_proportion :154.
**Example**
```python
e = Ellipse(width=6, height=1)
d = Dot(e.point_from_proportion(0.3))
```
**How it was checked**: read both; the sample counts are unambiguous. The effect is about 1e-4 relative on curved pieces, sub-pixel.
**Fix**: default `samples = 9` in curve_length (the polyline Manim measures has 9 chords).

**Status**: fixed (9 chords like Manim)

### pointwise_become_partial pads and clears differently (low)
**Manim** (:2030-2084): returns self unchanged when the source has no curves; otherwise self.points has only the curves from lower_index to upper_index.
**Ours** (mobject.cpp:311-312, 328-331): clears points when the source has no curves; always pads with copies of the last point up to the source's point count.
**Example**
```python
half = Circle()
self.play(Create(half, rate_func=lambda t: 0.5 * t))
self.play(Transform(half, Square()))
```
**How it was checked**: read both sides. The picture of the partial is the same; only a following Transform / align_points sees a different curve count. Rare (needs an animation ending at 0 < alpha < 1); could not be shown with the program because of the dropped lambda above.
**Fix**: drop the padding (DashedVMobject's subcurve_points already strips it) and `return` without clearing when `n == 0`; check Transform / ShowPassingFlash still align.

**Status**: fixed (exact mode without padding; empty source returns early)

### point_from_proportion accepts what Manim rejects (low)
**Manim** (:1659-1664): ValueError for alpha < 0 or > 1; raises for a mobject without points (groups, Text).
**Ours** (mobject.cpp:154-170): clamps alpha; returns get_center() for a mobject without curves.
**Example**
```python
g = VGroup(Circle(), Square())
d = Dot(g.point_from_proportion(0.5))
```
**How it was checked**: read both sides.
**Fix**: throw from point_from_proportion (the evaluation then reports a warning) with Manim's messages; keep the clamp only for internal callers that need it.

**Status**: fixed (as a value in an expression it fails for alpha outside [0, 1] and for a mobject without points; internal callers keep the clamp)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- set_points_as_corners (handles at 1/3, 2/3; one point gives no curve); set_points_smoothly = corners + make_smooth.
- make_smooth as used internally: family-wide, per subpath, open and closed spline systems (closed case compared numerically by the first reader, max difference 1e-15); get_smooth handles for two anchors.
- add_line_to / add_cubic bookkeeping of the dangling start point; integer_interpolate.
- pointwise_become_partial index and residue logic, the a <= 0 / b >= 1 shortcut, single- and multi-curve branches.
- insert_n_curves_to_point_list against bezier_remap; align_points (equal-count shortcut, empty mobject, missing subpath, trailing degenerate curves).
- get_point_mobject, apply_function (handles pulled to 0.01), anchors-only bounding box, get_subpaths splitting, point_from_proportion walk (>= comparison, zero length, alpha == 1), get_start / get_end / get_midpoint / get_vertices live values, ParametricFunction path building, DashedVMobject subcurve_points.

## Not compared
- rotate's rotate_sheen_direction, interpolate_color / align_rgbas (style part, another unit).
- get_subcurve's wrap-around branch for a > b on closed paths; DashedVMobject's use of it (past line 2100).
- proportions_along_bezier_curve_for_point (no counterpart).
- consider_points_equals_2d / gen_subpaths_from_points_2d in the Cairo camera (renderer unit).
- Callers of point_from_proportion in animations (MoveAlongPath, TracedPath, tangent helpers).
- The Python export of the kept Python-code steps.
- No pixel comparison against Manim (not installed).
- Small differences not reachable from a script: close_path tests the last subpath where Manim compares points[0] with points[-1]; start_new_path replaces a dangling point where Manim pads it into a null curve; add_line_to on an empty mobject starts at ORIGIN where Manim raises.
