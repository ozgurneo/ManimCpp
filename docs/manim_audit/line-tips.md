# line-tips: mobject/geometry/line.py and mobject/geometry/tips.py (with TipableVMobject from arc.py)

The first reader's 11 findings were re-checked against Manim 0.22.1 (`line.py`, `tips.py`, `arc.py` TipableVMobject, `mobject.py` `put_start_and_end_on`, `vectorized_mobject.py` `get_color`) and against `src/core/geometry.cpp` and `src/model/registry.cpp`. Result: 11 confirmed, 0 uncertain, 0 refuted. Seven were also reproduced with `manimcpp import` / `frame` / `info` (importer output, pictures), the rest were settled by reading both sources. The second reader found no additional differences in the part. Manim's behaviour is established from its source only (Python Manim is not installed), so no reference pictures exist.

Temporary files: `scratchpad/audit/line-tips-verify/` (t1..t8 .py / .json / .png).

## Confirmed

### Line / Arrow / DashedLine / DoubleArrow with a mobject as start or end is not imported (high)
**Manim** `line.py:163-199` (`_set_start_and_end_attrs`, `_pointify`): start / end may be mobjects; the end points are `mob.get_boundary_point(direction)`, direction = unit vector between the two centres, then `buff` is applied.
**Ours** `registry.cpp:462-484`: `start` / `end` are `Pv` point parameters; `ParamReader::vec` reads only arrays, so the importer cannot store an object reference. `geometry.cpp:176` `Line(Vec3, Vec3, ...)`. A boundary-point helper already exists as a lambda in `graphing.cpp:781` (DiGraph edges).
**Example**
```python
sq = Square().shift(LEFT*3)
c = Circle().shift(RIGHT*3)
a = Arrow(sq, c)
self.add(sq, c, a)
```
**How it was checked** Reproduced: `manimcpp import` prints "kept as Python: a = Arrow(sq, c) (cannot read sq for start)" and keeps `self.add(sq, c, a)` as Python too, so `a` never exists natively.
**Fix** Allow `PK::Mobject` with `or_point` (as `Pmp(...)` is used for `Flash.point`) for `start` / `end` of Line, DashedLine, Arrow, DoubleArrow; resolve it in the builders with `point_of` plus a shared `get_boundary_point(mob, dir)` (farthest anchor, as in graphing.cpp:781), computing the direction from the two centres first. Must stay live (follow the objects when they move), so resolve in `evaluate`, not at import.
**Status**: fixed (start / end are mobject-or-point parameters, resolved at build time with boundary_point)

### Arrow.scale / put_start_and_end_on / set_length / scale_to_fit_* scale the tip (high)
**Manim** `line.py:610-660` `Arrow.scale(factor, scale_tips=False)`: `pop_tips`, scale, `_set_stroke_width_from_length` (family=False), put the unchanged tips back with `add_tip(tip=old)`. `Mobject.put_start_and_end_on` (`mobject.py:2077-2099`) and `Line.set_length` (`line.py:277`) call `self.scale`, so they keep the tip size too. `scale_tips=True` scales them.
**Ours** `registry.cpp:2335` (`scale` method: `t.scale` on the whole family), `2557-2573` (`put_start_and_end_on`, `set_length`: `t.scale`); nothing in `mobject.cpp` treats arrows specially. The tip is scaled, the stroke width is kept.
**Example**
```python
a = Arrow(LEFT, RIGHT)
a.scale(3)
b = Arrow(LEFT, RIGHT)
b.put_start_and_end_on(LEFT*4, RIGHT*4)
self.add(a, b)
```
**How it was checked** Reproduced (t2.png): the `put_start_and_end_on` arrow has a tip about 1.85 long (Manim: 0.35); Manim's source is unambiguous (`Mobject.put_start_and_end_on` ends in `self.scale(...)`, dispatching to `Arrow.scale`).
**Fix** Add an arrow-aware scale used by the `scale` method, `put_start_and_end_on`, `set_length`, `scale_to_fit_*` and `animate.scale`: for objects of type Arrow / DoubleArrow / Vector with tips, remove the tips, scale the shaft about the point, re-set `stroke_width = min(initial, max_ratio * length)` on the shaft only, and re-place the tips with `place_tip` at the new ends (tip size unchanged). Add a `scale_tips` parameter (default false). `initial_stroke_width` must be stored on the object (an attr). A group of arrows scaled as a group still scales tips (family points), which is already what we do.
**Status**: fixed (arrow_scale, see mobject-2)

### arrow.get_end() / get_start() return the shaft end, not the tip point; DashedLine.get_start() / get_end() return ORIGIN (high)
**Manim** `arc.py` `TipableVMobject.get_end` = `self.tip.get_start()` when there is a tip (the tip's first point is `tip_point`, `tips.py:137-153`), `get_start` likewise with `start_tip`; `line.py:350-378` `DashedLine.get_start` / `get_end` = first dash start / last dash end.
**Ours** `registry.cpp:1927` and `1939` (`live_value`): `m.start_point()` / `m.end_point()`, which for a parent without points give ORIGIN and for an arrow give the shaft end (tip base). `line_ends` (`geometry.cpp:1096`) has the correct logic but is used only by `get_length` (registry.cpp:1949).
**Example**
```python
a = Arrow(LEFT*2, RIGHT*2, buff=0)
d1 = Dot(a.get_end(), color=RED)
dl = DashedLine(LEFT*2, RIGHT*2).shift(DOWN)
d2 = Dot(dl.get_start(), color=GREEN)
self.add(a, d1, dl, d2)
```
**How it was checked** Reproduced (t3.png): the red dot sits at the tip base (x = 1.65 instead of 2), the green dot at the origin instead of (-2, -1, 0).
**Fix** In `live_value`, use `line_ends(m, s, e)` for `get_start`, `get_end` and `get_start_and_end` (it already handles tips and dashes). Check `get_start_and_end` and the importer's use of `end_point()` for Arc with tips as well (`Arc` is also a TipableVMobject).
**Status**: fixed (live_value uses line_ends)

### Arrow(path_arc=...) is silently drawn straight; DoubleArrow / Vector ignore tip_length, tip_shape, the max ratios; DashedLine ignores buff and path_arc (high)
**Manim** `line.py:591-608` Arrow, `744-754` Vector, `864-869` DoubleArrow, `316-332` DashedLine all pass `**kwargs` to `Line` / `Arrow` (path_arc, buff, tip_length, ratios, stroke_width ...). `Vector(direction, buff=0, **kwargs)`.
**Ours** `registry.cpp:465-484`: Arrow has no `path_arc`; DoubleArrow has no `tip_length`, `stroke_width`, ratios; Vector only `direction` / `buff`; DashedLine has no `buff` / `path_arc`. `geometry.cpp:289-301` use the constants 6, 0.25, 5, 0.35. The unknown keyword lands in `extra_kwargs` (kept in the JSON, e.g. `"extra_kwargs": "path_arc=PI/2"`) and is neither used nor reported.
**Example**
```python
a = Arrow(LEFT, RIGHT, path_arc=PI/2)
d = DoubleArrow(LEFT, RIGHT, buff=0, tip_length=0.2)
v = Vector([1, 2], tip_length=0.6, max_tip_length_to_length_ratio=0.5)
dl = DashedLine(LEFT*4, RIGHT*4, buff=1)
self.add(a, d, v, dl)
```
**How it was checked** Reproduced the import (t5.json): each keyword is stored in `extra_kwargs` and no note or warning is printed; the registry builders and `geometry.cpp` have no code that reads them.
**Fix** Give DoubleArrow and Vector the full Arrow parameter list (`tip_length`, `stroke_width`, both ratios, `buff`, `tip_shape`), DashedLine `buff` / `path_arc` (build the base `Line` with them, derive dashes from it), and Arrow `path_arc` (the tip follows the last handle, `place_tip` must use the arc's end tangent). Also make unknown keywords of a native class an importer note, so silent ignoring cannot happen.
**Status**: fixed (Arrow, DoubleArrow, Vector take path_arc, tip_length, tip_shape, tip_style, stroke_width, both ratios; DashedLine takes buff and path_arc)

### buff: not skipped when the line is shorter than 2*buff (or buff negative), and wrong on a curved line (medium)
**Manim** `line.py:154-161` `_account_for_buff`: return if `buff <= 0` or `length < 2*buff`; otherwise `pointwise_become_partial(self, buff/length, 1 - buff/length)` (arc length for `path_arc != 0`).
**Ours** `geometry.cpp:178-183` (Line), `262-263` and `282-283` (Arrow): always `s = s0 + d*buff`, `e = e0 - d*buff`, then the arc is built between the shortened ends.
**Example**
```python
a = Arrow(ORIGIN, 0.3*RIGHT)
l = Line(ORIGIN, 0.3*RIGHT, buff=0.5).shift(DOWN)
c = Line(LEFT*2, RIGHT*2, path_arc=PI, buff=1).shift(LEFT*4)
self.add(a, l, c)
```
**How it was checked** Reproduced (t4.png): the short arrow is a 0.2 shaft pointing the wrong way with a tiny tip at the wrong end; the line is 0.7 long instead of 0.3.
**Fix** In `Line` / `Arrow` builders: build the full line first (corners or `ArcBetweenPoints`), then if `buff > 0 && length >= 2*buff` cut it with the existing partial-curve helper (`pointwise_become_partial` equivalent) at `buff/length`, `1 - buff/length`; otherwise leave it whole. For `Arrow`, the tip length uses the length after this step.
**Status**: fixed (Line applies buff like _account_for_buff: partial curve, skipped when the line is shorter than 2 * buff)

### Line getters are not evaluated: get_angle, get_slope, get_vector, get_unit_vector, get_projection; Angle.get_value() is wrong (medium)
**Manim** `line.py:241-264` (the getters), `1115-1146` `Angle.get_value(degrees=False)`.
**Ours** `registry.cpp:1904-1976` `live_value` has none of them (only `get_length` at 1949); `get_value` (1958-1964) falls back to `points[0].x`, and with arguments (`degrees=True`) returns false. `Angle()` (`geometry.cpp:1118`) does not store its angle.
**Example**
```python
l1 = Line(LEFT, RIGHT); l2 = Line(DOWN, UP)
ang = Angle(l1, l2)
num = DecimalNumber(ang.get_value(degrees=True))
d = Dot(l1.get_unit_vector())
self.add(l1, l2, ang, num, d)
```
**How it was checked** Reproduced with `manimcpp info`: "cannot evaluate ang.get_value(degrees=True)" and "cannot evaluate l1.get_unit_vector()"; the plain `get_value()` reads the arc's first x silently (code, registry.cpp:1961).
**Fix** In `live_value`, add `get_vector`, `get_unit_vector`, `get_angle` (`atan2` of the vector), `get_slope` (tan of it), `get_projection(point)` from `line_ends`; store the Angle value in `attrs["number"]`-like attr (`angle`) when `Angle` is built and answer `get_value(degrees=...)` from it (do not use the `number` attr, which DecimalNumber uses).
**Status**: fixed (live_value: get_vector, get_unit_vector, get_angle, get_slope, get_projection; Angle stores angle_value and answers get_value(degrees=...))

### Line methods missing: add_tip, set_angle, set_path_arc, set_points_by_ends, Vector.coordinate_label, Angle.from_three_points, Angle.get_lines (medium)
**Manim** `arc.py` `add_tip`; `line.py:118` `set_points_by_ends`, `201` `set_path_arc`, `266` `set_angle`, `756` `coordinate_label`, `1096` `get_lines`, `1149` `from_three_points`.
**Ours** none in `native_methods()`; the importer keeps the statements as Python and every later statement that names the result as well.
**Example**
```python
l = Line(LEFT, RIGHT); l.add_tip()
l4 = Line(LEFT, RIGHT).set_angle(PI/4)
ang2 = Angle.from_three_points(UP, ORIGIN, LEFT, radius=2)
self.play(l.animate.set_angle(PI/3))
```
**How it was checked** Reproduced (t6): "kept as Python: l3.add_tip()", "no method 'set_angle'", "no object named 'l4'".
**Fix** `set_angle` is simple (`rotate(angle - angle_of(line_ends), about start)`); `add_tip` needs the tip machinery (`place_tip`) as a method on Line / Arc; `from_three_points` is `Angle(Line(B, A), Line(B, C))` in the importer; `set_path_arc` rebuilds the line (needs `path_arc` stored on the object).
**Status**: fixed (set_angle, set_path_arc, set_points_by_ends, add_tip as methods; Line keeps ln_* attrs for its start / end / buff / path_arc; Angle.from_three_points as a constructor; Angle.get_lines and Vector.coordinate_label as objects made by a method)

### Constructor style keywords reach the tip differently: stroke_color / fill_color / fill_opacity (medium)
**Manim** `arc.py` `get_unpositioned_tip`: `color = self.get_color()` and the tip gets `fill_color = stroke_color = color`; `get_color` (`vectorized_mobject.py:639-642`) is the stroke colour when all fill opacities are 0 (always for a line). So `Arrow(stroke_color=RED)` has a red tip, `Arrow(fill_color=RED)` a white one, `Arrow(color=BLUE, stroke_color=RED)` a red one; constructor `fill_opacity` does not reach the tip.
**Ours** `registry.cpp:228-238` `apply_common` writes `fill_color`, `stroke_color`, `fill_opacity` to every family member, tips included.
**Example**
```python
a = Arrow(LEFT, RIGHT, stroke_color=RED)
c = Arrow(LEFT, RIGHT, fill_color=RED)
```
**How it was checked** Reproduced (t7.png): `stroke_color=RED` gives a red shaft with a white tip; `color=BLUE, stroke_color=RED` a blue tip; `fill_color=RED` a white shaft with a RED tip (Manim: white tip).
**Fix** In `apply_common` (or in the Arrow / DoubleArrow / Vector builders), apply `fill_color`, `stroke_color`, `fill_opacity` to the shaft only, then set the tip(s) fill and stroke colour to the shaft's `get_color()` rule (stroke colour when fill opacity is 0). `color=` keeps going to the family (Manim passes it to the tip through `get_color()` as well, so the result is the same).
**Status**: fixed (apply_common leaves the tips of an arrow out and sets their fill and stroke colour to the shaft's get_color() when color / fill_color / stroke_color / fill_opacity is given; stroke_opacity and fill_opacity no longer reach the tips)

### DoubleArrow stroke width: Manim ends with min(stroke_width, ratio * (length - 2 * tip_length)) (low)
**Manim** `DoubleArrow.__init__` calls `add_tip(at_start=True)` after `Arrow.__init__`; `reset_endpoints_based_on_tip` -> `put_start_and_end_on` -> `Arrow.scale` pops the end tip, scales, and re-adds it; the re-add runs `put_start_and_end_on(start, tip.base)` -> `Arrow.scale` again with no tip attached, whose `_set_stroke_width_from_length` sees only the shaft (0.8 for the default). Nothing sets the width afterwards (DoubleArrow has no final call, unlike `Arrow.__init__`). Traced by hand: default `DoubleArrow()` has width min(6, 5 * 0.8) = 4.
**Ours** `geometry.cpp:289`: `min(stroke_width, ratio * full length)` = 6.
**Example**
```python
d = DoubleArrow()
```
**How it was checked** Read both sources and traced the call chain; not reproduced (no Manim to run). Shafts longer than about 1.9 units give 6 in both.
**Fix** In the double-ended branch use `max_stroke_ratio * (len - 2 * tl)` for the width.
**Status**: fixed (the width follows Manim's add_tip / Arrow.scale sequence)

### put_start_and_end_on on a zero-length Line raises instead of rebuilding the line (low)
**Manim** `line.py:206-239` `Line.put_start_and_end_on`: if the current length is close to 0, set `self.start` / `self.end` and `generate_points()` first, then the normal path.
**Ours** `registry.cpp:2561`: `throw "put_start_and_end_on: the object has no length"`.
**Example**
```python
z = Line(ORIGIN, ORIGIN)
z.put_start_and_end_on(LEFT, RIGHT)
self.add(z)
```
**How it was checked** Reproduced with `manimcpp info` (t4.json): evaluation warning, the line stays empty.
**Fix** For objects of type Line / DashedLine / Arrow with zero length, rebuild from the Line builder (`start`, `end`, `buff`, `path_arc`) before the scale/rotate/shift. For other mobjects Manim warns and shifts to start; do that instead of throwing.
**Status**: fixed (see mobject-2: rebuilt between the new ends / shifted with a warning)

### Tip of an Arrow with a z component is too narrow (low)
**Manim** `arc.py` `position_tip`: rotate by the azimuth, then rotate about the unit horizontal perpendicular `[sin t, -cos t, 0]` by `-phi + PI/2`: a rigid rotation, the tip keeps its full width.
**Ours** `geometry.cpp:209-216` `ArrowTip`: `p = {-u.y, u.x, 0}` with `u` the unit 3D direction, so `|p| = sqrt(1 - u.z^2)` and the width shrinks (0 for an arrow along z).
**Example**
```python
z2 = Arrow(ORIGIN, [1, 0, 2])
```
**How it was checked** Read both sources; the width factor follows from the arithmetic (the first reader also saw 0.157 in a frame). Only visible in a ThreeDScene.
**Fix** `p = Vec3{-u.y, u.x, 0}.normalized()`, and for `u` along z use Manim's azimuth 0 (`p = {0, 1, 0}`); the custom-tip path (`place_tip`) rotates in the xy plane only and needs the same tilt about the horizontal perpendicular.
**Status**: fixed in ArrowTip (the width vector stays horizontal and full width); the custom-tip path still rotates in the xy plane only

### tip_style, tip_width and scale_tips are not available (low)
**Manim** `TipableVMobject.__init__(tip_style=...)`, `get_unpositioned_tip` (`style.update(self.tip_style)`), `add_tip(tip_width=...)`, `Arrow.scale(factor, scale_tips=False)` (used in Manim's own ArrowTipsShowcase).
**Ours** not implemented: `tip_style` is stored in `extra_kwargs` and ignored; `scale` has no `scale_tips` parameter (registry.cpp:2335).
**Example**
```python
arr = Arrow(LEFT, RIGHT, tip_style={'fill_opacity': 0, 'stroke_width': 3})
```
**How it was checked** Reproduced the import (t5.json): `extra_kwargs: tip_style={...}`, nothing else; no code reads it.
**Fix** Add `tip_style` (a dict applied to the tips after the colour) to Arrow / DoubleArrow / Vector, and `scale_tips` to the `scale` method together with the Arrow.scale fix above.
**Status**: fixed (tip_style on Arrow / DoubleArrow / Vector / CurvedArrow, scale_tips on scale; add_tip(tip_width=...))

## Uncertain

None.

## Refuted

None.

## Compared and equal
(as listed by the first reader; spot checks by the second reader found nothing to contradict them)
- Line straight / `path_arc` shape without buff (ArcBetweenPoints, 9 components, sweep direction).
- DashedLine dash count `max(2, ceil(len / dash_length * ratio))` and dash / gap layout for a straight line.
- Defaults: Arrow buff 0.25, stroke 6, ratios 0.25 / 5, tip 0.35, Vector buff 0, DashedLine 0.05 / 0.5, Elbow 0.2, TangentLine length 1 / d_alpha 1e-6, Angle dot_distance 0.55, radius rule 0.4 or 2/3 of the shorter distance.
- Single Arrow tip length `min(tip_length, ratio * length)`, tip width, shaft ending at the tip base, tip vertex order, stroke `min(6, 5 * length)`; filled tips keep stroke width 0 when `stroke_width` is given.
- Custom tip shapes (circle, square with the diagonal along the line, StealthTip length and base, stroke 3); stand-alone tip classes.
- Elbow, TangentLine, Angle (intersection, quadrant, other_angle, arc, dot, elbow, parallel lines, lines with tips / dashes), RightAngle.
- `put_start_and_end_on` and `set_length` / `get_length` for a plain Line; 2D Vector direction `[x, y]`.

## Not compared
- DashedVMobject itself (`dash_offset`, `equal_lengths`, closed curves, dash style) and `point_from_proportion` accuracy (vectorized_mobject.py).
- Curved Line with `add_tip`, CurvedArrow tip placement (arc.py).
- `Arrow.get_normal_vector` / `reset_normal_vector`, `get_first_handle` / `get_last_handle` of DashedLine, Angle with lines out of the xy plane (Manim raises), LabeledLine / LabeledArrow, Arrow3D.
- Tips inside animations (Create / GrowArrow / Transform of arrows).
- Zero-length Arrow / Line construction (`Arrow(ORIGIN, ORIGIN)`): Manim's tip placement on a zero vector was not traced.
- No reference pictures: every Manim behaviour above is from reading the source.
