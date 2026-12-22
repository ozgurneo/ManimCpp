# coords-3: mobject/graphing/coordinate_systems.py lines 2400-3512 (ThreeDAxes, NumberPlane, PolarPlane, ComplexPlane)

The first reader listed 13 differences. The second reader read both sides for each and reproduced the main ones with `manimcpp import` / `frame` / `info` (files in the scratchpad `audit/coords-3-verify/`). 13 are confirmed, 0 uncertain, 0 refuted. Impact was lowered for one finding and left unchanged for the rest. No extra difference was added. Manim's behaviour comes from the 0.22.1 source only (no Manim on this machine).

## Confirmed

### NumberPlane is not centred and its axes are not put at the origin value (high)
**Manim** coordinate_systems.py:1985-2007, 2046-2074 (Axes.__init__ / _create_axis): each axis is shifted by `-number_to_point(origin value)`, then the whole plane by `-coords_to_point(middle of both ranges)`. Lines (2910-2943) are copies of the shifted axis line.
**Ours** src/core/geometry.cpp:358-385 builds lines at `v*ux` / `v*uy`, the axes at scene 0 and applies no centring shift (the 2D `Axes` builder at geometry.cpp:331-356 does shift by `-(lo+hi)/2`, `NumberPlane` does not).
**Example**
```python
plane = NumberPlane(x_range=[0, 10, 1], y_range=[0, 6, 1])
d = Dot(plane.c2p(1, 1), color=RED)
self.add(plane, d)
```
**How it was checked** Reproduced: a.png shows the plane in the upper right quadrant, running off the frame; Manim gives x -5..5, y -3..3. The default symmetric range is unaffected, which is why it went unnoticed. (Written inline as `Dot(plane.c2p(1, 1))` in `self.add`, the whole statement is kept as Python.)
**Fix** In `NumberPlane()` (geometry.cpp): place the x axis at `origin_value(yr)*uy`, the y axis at `origin_value(xr)*ux`, build lines relative to the shifted axes (span `min(x_max-x_min, x_max)` etc. as now), then `g->shift(-(lo+hi)/2)` like `Axes()`.

**Status**: fixed (`NumberPlane(NumberPlaneOptions)` builds on `Axes`: axes at the origin value, centred on the middle of the ranges)

### ComplexPlane.n2p / p2n with a complex number is wrong (high)
**Manim** 3411-3449: `n2p(z)` = `coords_to_point(z.real, z.imag)`; `p2n` returns `complex(x, y)`.
**Ours** registry.cpp:1993-1998 (and 60 inside lambdas): `n2p` is `number_to_point` of the x axis with one real number; `numbers(1)` rejects `2 + 1j` / `complex(1, 3)`.
**Example**
```python
plane = ComplexPlane()
d1 = Dot(plane.n2p(2 + 1j), color=YELLOW)
d2 = Dot(plane.n2p(complex(1, 3)), color=GREEN)
```
**How it was checked** Reproduced (b.png): d1 is not drawn, d2 is at about (0, 4) instead of (1, 3). `import` and `info` print no warning.
**Fix** In the live-value code (registry.cpp:1993) and the lambda version (line 60): when the owner is a ComplexPlane, evaluate the argument as a complex number (`complex(a, b)`, `a + bj`, `Nj`) and call `coords_to_point(re, im)`; `p2n` should return a complex text.

**Status**: fixed (`n2p(2 + 1j)`, `complex(1, 3)`; `p2n` gives `complex(x, y)`)

### ComplexPlane.add_coordinates(): the imaginary axis labels have no "i" (high)
**Manim** 3451-3512: y tick values (0 left out) are made with `get_number_mobject(value, unit="i")`, so `1i`, `2i`, `-1i`.
**Ours** graphing.cpp:1436-1457 treats ComplexPlane like NumberPlane (`type_name` alias only, registry.cpp:605).
**Example**
```python
plane = ComplexPlane().add_coordinates()
```
**How it was checked** Reproduced (b.png): y labels read 1, 2, 3, -1, -2, -3.
**Fix** In `axes_add_coordinates`, when `cs.type_name == "ComplexPlane"` and `dim == 1`, set the number unit to `i` (the `DecimalNumber` unit option that `AxisNumbers` needs), keeping 0 excluded.

**Status**: fixed (unit `i`)

### NumberPlane / ComplexPlane ignore background_line_style, faded_line_style, faded_line_ratio, axis_config, x/y_axis_config (high)
**Manim** 2762-2847: `background_line_style` merged over `{BLUE_D, 2, 1}`; faded style is that with numbers halved; `faded_line_ratio=n` puts the lines with `(k+1) % n != 0` in the faded group; the axis configs go to the NumberLines.
**Ours** registry.cpp:581-587 has only x_range, y_range, x_length, y_length; geometry.cpp:362-372 hard-codes BLUE_D / width 2 and has no faded lines. The arguments land in `extra_kwargs` with no note.
**Example**
```python
plane = NumberPlane(background_line_style={"stroke_color": TEAL, "stroke_width": 4, "stroke_opacity": 0.6}, faded_line_ratio=2)
```
**How it was checked** Imported (c.json): `extra_kwargs` holds `background_line_style=...`, no importer warning; the builder never reads it (registry.cpp:585).
**Fix** Add the parameters (PK::Python dicts, `faded_line_ratio` int) to the `NumberPlane` entry and pass them to `NumberPlane()`: apply the merged style to the background group, the halved style to a new faded group, and axis configs the way the `Axes` entry does (registry.cpp:536-578). `PolarPlane` already has the faded-line logic in graphing.cpp to copy.

**Status**: fixed (`background_line_style`, `faded_line_style`, `faded_line_ratio`, `axis_config`, `x_axis_config`, `y_axis_config`)

### ThreeDAxes ignores axis_config, x/y/z_axis_config, z_normal, light_source (medium)
**Manim** 2447-2513 (`**kwargs` to Axes, `z_axis_config` merged over `axis_config`, `z_normal` rotates the z axis), 2526-2538 (light source).
**Ours** registry.cpp:1351-1358 has only ranges, lengths, `tips`, `num_axis_pieces`; three_d.cpp:328 fixes `z_normal = DOWN`, 344-349 fixes the light direction. The 2D `Axes` entry handles the configs.
**Example**
```python
ax = ThreeDAxes(axis_config={"include_tip": False}, z_axis_config={"include_numbers": True})
```
**How it was checked** Imported (c.json): kept in `extra_kwargs`; the first reader's render still has three tips and no numbers. Source read on both sides.
**Fix** Reuse the `Axes` config handling in the `ThreeDAxes` builder (include_tip, include_numbers, color, stroke_width, ...), merge `z_axis_config` over `axis_config`, and take `z_normal` / `light_source` as parameters in `ThreeDAxes()`.

**Status**: fixed (`ThreeDAxes(NumberLineOptions x, y, z, pieces, z_normal, light_source)`; `axis_config`, `x/y/z_axis_config` (z merged over axis_config), `z_normal`, `light_source`)

### ThreeDAxes.add_coordinates(): z numbers are on the wrong side (medium)
**Manim** 2475-2480: the z axis config is `axis_config` merged with `z_axis_config`; only `y_axis_config` sets `label_direction=LEFT` (1960-1967), so the z axis keeps NumberLine's default `DOWN` (number_line.py:163). `get_number_mobject` (number_line.py:513) then shifts negative numbers left by half the minus sign.
**Ours** graphing.cpp:1449: `label_direction = dim == 0 ? DOWN : LEFT`, so z is LEFT.
**Example**
```python
ax = ThreeDAxes()
ax.add_coordinates()
```
**How it was checked** Read both sides; the minus-sign shift exists in tex.cpp:452 and is skipped only because the direction is LEFT.
**Fix** graphing.cpp:1449: `dim == 1 ? LEFT : DOWN` (for `Axes`, dim 2 does not exist; for `ThreeDAxes` the z axis gets DOWN).

**Status**: fixed (the z axis keeps the NumberLine default direction DOWN, 0 excluded)

### NumberPlane submobject structure and line order differ (medium)
**Manim** 2836-2847, 2858-2882, 2929-2943: family is `[faded_lines, background_lines, x_axis, y_axis]` (`faded_lines` is an empty group when the ratio is 1); lines parallel to the x axis come first, per direction `[0]`, then the positive ones, then the negative ones. `x_lines`, `y_lines`, `background_lines`, `faded_lines`, `axes` are attributes.
**Ours** geometry.cpp:362-383: `VGroup({bg, xa, ya})`, vertical lines first, no line at 0, no faded group; `object_part` (registry.cpp:1829-1837) knows only x_axis / y_axis / z_axis / target / display_frame.
**Example**
```python
plane = NumberPlane()
self.play(Create(plane), run_time=2)
plane.background_lines.set_color(GREEN)
```
**How it was checked** Reproduced (first reader, u4.png) and read both sides; `plane.background_lines.set_color` is kept as Python. The static final picture is the same (the line at 0 lies under the axis), so only animations and indexing differ.
**Fix** Build `[faded, background, x_axis, y_axis]` in `NumberPlane()`, horizontal lines before vertical, each as 0, positive, negative; add `background_lines`, `faded_lines`, `axes`, `x_lines`, `y_lines` to `object_part`.

**Status**: fixed (`[faded_lines, background_lines, x_axis, y_axis]`, horizontal lines first, line at 0 included; `background_lines`, `faded_lines`, `x_lines`, `y_lines`, `axes` parts)

### prepare_for_nonlinear_transform and get_vector are missing (medium)
**Manim** 2945-2956 (NumberPlane) and 3202-3213 (PolarPlane): `insert_n_curves` up to 50 curves on each family member with points; `get_vector(coords)` = `Arrow(c2p(0,0), c2p(*coords), buff=0)`.
**Ours** no entry in `native_methods` or `mobject_method` (grep of src finds neither name).
**Example**
```python
plane = NumberPlane()
plane.prepare_for_nonlinear_transform()
self.play(plane.animate.apply_function(lambda p: p + np.array([np.sin(p[1]), np.sin(p[0]), 0])))
```
**How it was checked** Imported (c.json): "kept as Python: plane.prepare_for_nonlinear_transform()".
**Fix** Add a method in `native_methods()` calling the existing `insert_n_curves` on every family member that has points (target 50), and a `get_vector` mobject method returning an `Arrow` with `buff=0`.

**Status**: fixed (`prepare_for_nonlinear_transform(n=50)` method; `plane.get_vector(coords)` mobject method for NumberPlane / ComplexPlane / PolarPlane)

### PolarPlane ignores radius_config, background_line_style, faded_line_style (medium)
**Manim** 3066-3118: `radius_config` is passed as `axis_config` (font_size, include_numbers, ...), the styles set the rays and circles.
**Ours** registry.cpp:1125-1139 has no such parameters; graphing.cpp:97-98 and 149 hard-code them.
**Example**
```python
p = PolarPlane(azimuth_units="PI radians", size=6, azimuth_label_font_size=33.6, radius_config={"font_size": 33.6}).add_coordinates()
```
**How it was checked** Read both sides; the parameter list in registry.cpp confirms they are absent (they go to `extra_kwargs`).
**Fix** Add `radius_config`, `background_line_style`, `faded_line_style` to the entry and to `PolarConfig`; use them in graphing.cpp where the styles and the radius label size are fixed.

**Status**: fixed (`radius_config`, `background_line_style`, `faded_line_style`; the axes are built from `PolarConfig::radius`)

### add_coordinates with arguments is not imported (medium)
**Manim** 3318-3333 (`r_values`, `a_values`), 3499-3512 (`*numbers`).
**Ours** registry.cpp:2504-2506: `add_coordinates` has no parameters; graphing.cpp:140-170 uses the default values.
**Example**
```python
p = PolarPlane(radius_max=3).add_coordinates(r_values=[1, 3], a_values=[0, 0.25, 0.5])
```
**How it was checked** Reproduced (c.py): "add_coordinates has no parameter 'r_values'", and the whole assignment is kept as Python, so `p` is not an object.
**Fix** Give `add_coordinates` optional `r_values` / `a_values` (float lists) and, for ComplexPlane, variadic numbers; pass them to `polar_add_coordinates` / `axes_add_coordinates`.

**Status**: fixed (PolarPlane `r_values` / `a_values`, positional too; ComplexPlane `*numbers`)

### get_y_axis_label / get_z_axis_label: no rotation, rotation_axis; a constructor as the label is refused (medium)
**Manim** 2540-2638: `rotation=PI/2`, `rotation_axis=OUT` (y) / `RIGHT` (z); the label is any mobject.
**Ours** registry.cpp:1673-1681 takes label, edge, direction, buff; graphing.cpp:1353-1354 rotates by a fixed PI/2.
**Example**
```python
lab = ax.get_z_axis_label(Tex("$z$-label"), rotation=0)
```
**How it was checked** Reproduced (c.py): "get_z_axis_label has no parameter 'rotation'" and the evaluation warning `label: expected a string or an object, got Tex("$z$-label")`; the label is not drawn.
**Fix** Add `rotation` (float, default PI/2) and `rotation_axis` (vector) parameters; make `label_of` accept the `Tex(...)` / `Text(...)` text by creating an object, as the importer does for constructors in other calls.

**Status**: fixed (`rotation`, `rotation_axis` on the ThreeDAxes labels; constructor labels were fixed with `label_of`)

### get_coordinate_labels, get_radian_label, PolarPlane.get_axes, plane.axes are not available (low)
**Manim** 3192-3200, 3215-3316, 3335-3377, 3464-3497 return labels / axes as groups the script uses.
**Ours** only the static helper `radian_label` (graphing.cpp:122-138); grep of src finds no `get_coordinate_labels`, `get_radian_label` or `get_axes`.
**Example**
```python
labels = plane.get_coordinate_labels()
self.play(Write(labels))
```
**How it was checked** grep of src plus the first reader's importer output ("no method 'get_axes'", statement kept as Python); Manim read. Less common than add_coordinates, hence low.
**Fix** Add them as `mobject_method` entries returning the label group (the same code as `add_coordinates` without adding).

**Status**: fixed (`plane.get_coordinate_labels(...)` for PolarPlane (VGroup(radius numbers, angle labels)) and ComplexPlane, `plane.get_radian_label(number, font_size)`, `get_axes()` / `get_x_axis()` / `axes` / `background_lines` / `numbers` ... are parts the importer reads in statements; the labels are made on a copy, so the plane itself is not changed as it is in Manim, where the radius numbers also land on the x axis)

### ThreeDAxes sheen gradient end points are fixed at construction (low)
**Manim** 2526-2538: `get_gradient_start_and_end_points` returns `axis.get_edge_center(-vect)` / `get_edge_center(vect)` at draw time.
**Ours** three_d.cpp:344-349 stores two points once; mobject.cpp:176 transforms them with the points.
**Example**
```python
ax = ThreeDAxes()
ax.add_coordinates()
ax.rotate(PI / 4, axis=UP)
```
**How it was checked** Read both sides only. After add_coordinates (bigger box) or a rotation (new box) the end points differ; the effect is a small brightness change (sheen 0.2).
**Fix** Compute the end points in the renderer from the axis' current bounding box (store the light direction on the axis instead of two points).

**Status**: fixed (the axis keeps the light direction as attrs `sheen_light_*`; the renderer asks the axis for its edge centres at draw time)

### Axis submobject order: tip before ticks in Manim (low)
**Manim** number_line.py:240-248: `add_tip()` then `add_ticks()`, so `axis[0]` is the tip.
**Ours** geometry.cpp:313-327 adds the ticks, then the tip.
**Example**
```python
ax = Axes()
ax.x_axis[0].set_color(RED)
```
**How it was checked** Read both sides. Only indexing and the order in lagged animations are affected.
**Fix** Swap the two `m->add` blocks in `NumberLine()` (check `tick_range`/tip users that index `submobjects`).

**Status**: fixed (`[tip, ticks, numbers]`)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- ThreeDAxes: default ranges and lengths (10.5, 10.5, 6.5), z axis construction and placement, `_add_3d_pieces`, `_set_axis_shading` corners for the default light, `get_y_axis_label` / `get_z_axis_label` defaults, `get_axis_labels` defaults.
- NumberPlane: default ranges, unit size 1 without a length, which lines exist for ranges containing 0, default style, axes width 2 without ticks and tips, `add_coordinates` font, buff, direction, 0 excluded.
- PolarPlane: argument validation, default steps, size -> unit, circles and rays, faded split, family order, `add_coordinates` defaults and label strings, `polar_to_point`.
- Create's per-submobject rate function on a plane.

## Not compared
- Pixel comparison with Manim (not installed).
- Log scaling of axes (LogBase branches), custom label dictionaries in `add_coordinates`, the non-functional `depth` / `gloss` / `make_smooth_after_applying_functions`.
- The shading maths (`get_unit_normal`, `get_shaded_rgb`), only the gradient end points.
- NumberPlane after `apply_function` / `ApplyMatrix` beyond the missing `prepare_for_nonlinear_transform`.
- The mechanism that sends unknown keyword arguments silently to `extra_kwargs`.
- 2D parts of coordinate_systems.py before line 2400.
