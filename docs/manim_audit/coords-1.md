# coords-1: mobject/graphing/coordinate_systems.py lines 1-1200 (CoordinateSystem)

Second reading of the first reader's 17 differences against the Manim 0.22.1 source and our code (src/core/graphing.cpp, src/model/registry.cpp, python_import.cpp). Result: 17 confirmed, 0 uncertain, 0 refuted, plus 1 extra difference found while reading. Reproduced with `manimcpp import / info / frame` (scripts and PNGs in the scratchpad `audit/coords-1-verify/`, `audit/coords-1/`): the stale graph after moving the axes, the single-coordinate c2p, the missing `i2gp` dot on a closed parametric curve, the inline-constructor labels, the `ax @ (x, y)` cascade, `get_y_unit_size`, the VGroup chain, white `get_lines_to_point` lines and size-36 `add_coordinates` numbers. The rest was settled by reading both sources.

## Confirmed

### A graph made by ax.plot keeps the axes' position from plot time (high)
**Manim** (coordinate_systems.py:738-746, 1063-1064, 1423-1428): `plot` builds `ParametricFunction(lambda t: self.coords_to_point(t, function(t)))`; the lambda closes over the axes, so `graph.function(x)` is c2p of the axes as they are now. `input_to_graph_point` returns `graph.function(x)`; `get_area` uses `graph.function(a)` / `(b)`; so do Riemann rectangles, labels, vertical lines to graph.
**Ours** (graphing.cpp:1141-1150, 1157-1158, 1188-1189, 1274-1276, 1309): `CoordFrame` is taken once in `axes_plot`; `VMobject::curve` is a lambda over that frame and is not transformed with the mobject, so every reader of `graph.curve` uses the old axes.
**Example**
```python
ax = Axes(x_range=[-3, 3], y_range=[-2, 4], x_length=6, y_length=4)
graph = ax.plot(lambda x: x**2, x_range=[-2, 2])
self.add(ax, graph)
self.play(ax.animate.shift(RIGHT * 2))
dot = Dot(ax.i2gp(1, graph), color=RED)   # Manim: (3, 1); ours: (1, 1)
self.add(dot)
```
**How it was checked** Rendered (e.png): axes moved by 2, dot stays at x=1. Manim side by reading the lambda. (A shift written before the plot call does not show it, because the importer builds objects after their method list.)
**Fix** In `axes_plot` (and parametric / polar / implicit) keep a pointer to the axes object (or its id) and compute the frame when `curve` is called (a `CoordFrame(cs)` per call, `cs` resolved through the live scene as `LiveScope` does); alternatively apply the same transforms to the `curve` closure whenever `VMobject` transforms (store an extra affine on the mobject and compose it in `curve`). The first is closer to Manim, because Manim does not transform `function` with the graph either (only the axes matter).

**Status**: fixed (the graph's `curve` holds the axes object and calls `coords_to_point` on the live axes; `get_area`, `i2gp`, Riemann rectangles follow moved axes)

### Axis / graph labels given as an inline constructor fail (high)
**Manim** (coordinate_systems.py:352-385, 1167; number_line.py `_create_label_tex`): any mobject expression, or a str / float, is accepted: `ax.get_axis_labels(Tex("x-axis").scale(0.7), Text("y").scale(0.45))`.
**Ours** (registry.cpp:1569-1574 `label_of`, 1658-1681): only a string literal or the name of an existing object; the importer stores the constructor text in a `PK::Python` parameter and makes no object. Numbers (`get_x_axis_label(5)`) also fail.
**Example**
```python
ax = Axes()
labels = ax.get_axis_labels(Tex("time"), MathTex("f(t)"))
lab = ax.get_graph_label(ax.plot(lambda x: x**2), MathTex("x^2").scale(0.8), x_val=1)
```
**How it was checked** Import then `info`: `warning: labels: y_label: expected a string or an object, got MathTex("f(t)")`, nothing drawn.
**Fix** Use the "constructors inside calls" path of the importer (`objects_from_python`, as for `VGroup(Circle(), ...)`) for these parameters so that the label becomes an object and its name is passed; in `label_of` also accept a number (format like Manim's `MathTex(str(label))`).

**Status**: fixed (`label_of` accepts a number or builds any constructor expression, e.g. `Tex("t").scale(0.7)`)

### c2p with one coordinate leaves the x axis when y_range excludes 0 (medium)
**Manim** (coordinate_systems.py:2181-2184): `points = x_axis.number_to_point(coords[0])`; other axes are added only for the coordinates given. `get_area` uses `self.c2p(a)` / `self.c2p(b)`.
**Ours** (graphing.cpp:1124-1130, registry.cpp:1992, graphing.h:105): `coords_to_point(cs, x, y=0, z=0)` always adds `y_axis.n2p(y) - origin`, so a missing y is y=0, which is below the axis when the y range starts above 0.
**Example**
```python
ax = Axes(x_range=[0, 5], y_range=[1, 5], x_length=6, y_length=4)
area = ax.get_area(ax.plot(lambda x: 2 + 0.3 * x), x_range=[1, 4])
d = Dot(ax.c2p(2))
```
**How it was checked** Rendered (c.png): dot and area base are one unit under the x axis.
**Fix** Give `coords_to_point` an arity (or NaN defaults for y / z) and skip the y and z terms when they are absent; make `axes_get_area` and the live-value `c2p` pass the number of arguments given.

**Status**: fixed (a missing coordinate adds nothing)

### add_coordinates takes no arguments (medium)
**Manim** (coordinate_systems.py:390-461): `add_coordinates(*axes_numbers, **kwargs)`: per-axis value lists, `None`, dict labels (`axis.add_labels`), kwargs to `add_numbers` / `DecimalNumber`; also sets `self.coordinate_labels`.
**Ours** (registry.cpp:2504-2506 `Mth("add_coordinates", {})`, graphing.cpp:1436-1457): argument-less form only.
**Example**
```python
ax = Axes(x_range=[0, 7])
ax.add_coordinates({1: "Mon", 2: "Tue"})
ax2 = Axes().add_coordinates(font_size=24)
```
**How it was checked** Import: `kept as Python: ax.add_coordinates({1: "Mon"})`.
**Fix** Add variadic `PK::Python` parameters plus `font_size`, `color`, `num_decimal_places`; build `AxisNumbers.include` from the lists and Tex labels from the dicts (the tick-label code in tex.cpp for `add_labels`); allow the call as the tail of an `Axes(...)` expression.

**Status**: fixed (per-axis lists, `{x: label}` dicts, `font_size`, `num_decimal_places`)

### add_coordinates ignores the axis_config of the axes (medium)
**Manim** (number_line.py:526-579, 460-516): the numbers use `self.font_size`, `self.numbers_to_exclude`, `self.line_to_number_buff`, `self.label_direction`, `self.decimal_number_config`, i.e. what the axis was configured with (Axes defaults `numbers_to_exclude=[0]`, `label_direction` LEFT for y; planes DR / 24 / SMALL_BUFF).
**Ours** (graphing.cpp:1443-1451): fixed values (36, exclude 0, 0.25, DOWN/LEFT; plane 24 / 0.1 / DR); the `axis_config` values are read only when the constructor itself adds numbers (registry.cpp:556-577) and are not stored.
**Example**
```python
ax = Axes(x_range=[-3, 3], y_range=[-2, 4], axis_config={"font_size": 16})
ax.add_coordinates()
```
**How it was checked** Rendered (t5.png of the first reader, re-viewed): numbers are full size.
**Fix** Store `font_size`, `line_to_number_buff`, `numbers_to_exclude`, `label_direction`, `decimal_number_config` in `axis->attrs` (or a small struct) in the Axes / NumberPlane builders and read them in `axes_add_coordinates`.

**Status**: fixed (the axis options are stored on the axis and used by add_numbers)

### get_lines_to_point(point, color=...) has no effect (medium)
**Manim** (coordinate_systems.py:599-636, 521-531): kwargs go to both lines; `color`, `stroke_width`, `line_func`, `line_config` apply.
**Ours** (registry.cpp:1687-1691: only `point`; 412: the method is a container, so style parameters only reach the empty group node).
**Example**
```python
lines = ax.get_lines_to_point(ax.c2p(2, 3), color=GREEN)
```
**How it was checked** Rendered (t5.png): both lines white. Importer reports the parameter unknown.
**Fix** Give the method the same `line_func`, `color`, `stroke_width` parameters as `get_vertical_line` and pass them to both `axes_line_to_point` calls; add `line_config`.

**Status**: fixed (`color`, `stroke_width`, `line_func`)

### Axis getters and unit sizes are not available (medium)
**Manim** (coordinate_systems.py:231-261): `get_axis(i)`, `get_x_axis()`, `get_y_axis()`, `get_z_axis()`, `get_x_unit_size()`, `get_y_unit_size()`; `ax.get_axes()` is the group.
**Ours** (registry.cpp:1904-2018 `live_value` has none; 1829 `object_part` knows only the attributes `x_axis` / `y_axis` / `z_axis`).
**Example**
```python
ax.get_x_axis().set_color(YELLOW)
sq = Square(side_length=ax.get_y_unit_size())
```
**How it was checked** Import: `warning: sq: cannot evaluate ax.get_y_unit_size()`; the first reader saw the `get_x_axis()` statement kept as Python.
**Fix** In `object_part` map `get_x_axis()` etc. to the same parts as the attributes; in `live_value` add `get_x_unit_size` = axis length / (x_max - x_min).

**Status**: fixed (`get_x_axis()` etc. as parts, `get_x_unit_size()` / `get_y_unit_size()` / `get_unit_size()`)

### plot(colorscale=..., colorscale_axis=...) is ignored (medium)
**Manim** (coordinate_systems.py:748-794): builds a colour list by pivots over 0.01 samples, `graph.set_stroke(color_list)` and sheen direction RIGHT.
**Ours** (registry.cpp:1582-1587: no such parameter, goes to `extra_kwargs`; graphing.cpp:1182-1192). Note `VMobject::gradient_colors` exists.
**Example**
```python
g = ax.plot(lambda x: x**2, x_range=[-2, 2], colorscale=[BLUE, RED])
```
**How it was checked** Read both sides; the importer notes `plot has no parameter colorscale`.
**Fix** Add `colorscale` / `colorscale_axis` to `plot`; port the pivot code and store the list as the stroke gradient (the renderer already supports per-curve stroke colour lists for `color_field` / gradients; check that it samples by x like Manim's per-curve colours: Manim sets one colour per bezier curve, not a continuous gradient).

**Status**: fixed (`plot_colorscale` in registry.cpp: pivots by np.arange, one colour per sample, stroke gradient towards RIGHT; needs an x_range like Manim)

### plot_surface(colorscale=...) is not available (medium)
**Manim** (coordinate_systems.py:997-1009): `surface.set_fill_by_value(axes=self.copy(), colorscale=..., axis=...)`.
**Ours** (registry.cpp:1248-1260): parameters function, u_range, v_range, resolution, checkerboard_colors; `set_fill_by_value` exists separately (registry.cpp:2454-2498).
**Example**
```python
s = axes.plot_surface(lambda u, v: 2 * np.sin(u) + 2 * np.cos(v), u_range=(-3, 3), v_range=(-3, 3), colorscale=[BLUE, GREEN, YELLOW, ORANGE, RED])
```
**How it was checked** Read both sources.
**Fix** Add the two parameters and call the existing `set_fill_by_value` code at the end of the builder.

**Status**: fixed (`colorscale` / `colorscale_axis` on plot_surface call the shared `fill_by_value`)

### A method chain on an unnamed VGroup of existing objects is kept as Python (medium)
**Manim**: `VGroup(ax, graph).scale(0.6).to_edge(LEFT)` moves both.
**Ours** (python_import.cpp): the statement is not converted. (Outside this line range; kept because it is the usual way to hit the first finding.)
**Example**
```python
VGroup(ax, g).scale(0.6).to_edge(LEFT)
```
**How it was checked** Import (d.py): `kept as Python: VGroup(ax, g).scale(0.6).to_edge(LEFT)`.
**Fix** In the importer, hoist the `VGroup(...)` constructor of a statement into an anonymous group object (as "Constructors inside calls" does) and turn the chain into a Call step / method list on it.

**Status**: fixed (`VGroup(a, b).scale(0.6).to_edge(LEFT)` becomes an anonymous group object and the chain on it, when every member is an object of the script)

### i2gp on plot_parametric_curve / plot_polar_graph (medium -> low)
**Manim** (coordinate_systems.py:893, 932, 1063-1064): both set `graph.underlying_function`, so `input_to_graph_point(t, graph)` is `graph.function(t)`, the curve point at parameter t (theta for polar).
**Ours** (graphing.cpp:1194-1207, 1158-1163): `underlying_function` stays null, so a search by x runs; closed curves throw `x is not in the range of the graph`.
**Example**
```python
pc = ax.plot_parametric_curve(lambda t: np.array([np.cos(t) + 2, np.sin(t) + 2, 0]), t_range=[0, 2 * PI])
d = Dot(ax.i2gp(PI / 2, pc))
```
**How it was checked** Import (c.py): `warning: d2: x is not in the range of the graph`, dot missing.
**Fix** Set a marker on these graphs (the `curve` is already a function of the parameter) so `input_to_graph_point` takes the first branch; keep `need_function` (y = f(x)) separate, since `get_riemann_rectangles` / `i2gc` need a real y function. Impact lowered because i2gp on these graphs is uncommon.

**Status**: fixed (`parameter_curve` marker: the curve point at the parameter)

### ax @ (x, y) is not understood by the importer (low)
**Manim** (coordinate_systems.py:1864-1870): `ax @ (1, 1)` is `c2p(1, 1)`, `p @ ax` is `p2c`; `ax @ mobject` uses its centre.
**Ours**: `expr.cpp:243` reads `@` as a dot product; the importer has no case.
**Example**
```python
d = Dot(ax @ (1, 1))
self.add(ax, d)
```
**How it was checked** Import (b.py): `kept as Python: d = Dot(ax @ (1, 1))`, then `no object named 'd'` and the whole `self.add` becomes Python (the preview is empty: b.png).
**Fix** In `subst` / the expression reader rewrite `name @ (a, b)` to `name.c2p(a, b)` when `name` is a coordinate system and `p @ name` to `name.p2c(p)`. Impact lowered: the syntax is rare; the cascade into `self.add` is what hurts.

**Status**: fixed (`rewrite_matmul` in python_import.cpp, run at the end of `subst`: `ax @ (a, b)` -> `ax.c2p(a, b)`, `nl @ x` -> `nl.n2p(x)`, `p @ ax` -> `ax.p2c(p)`, `p @ nl` -> `nl.p2n(p)`; `ax @ mobject` is left as Python)

### get_line_from_axis_to_point and line_config (low)
**Manim** (coordinate_systems.py:485-531, 533-597): public method; `line_config` goes to the line class (`dashed_ratio` etc.).
**Ours** (registry.cpp:1682-1686, graphing.cpp:1364-1372): not a method; `get_vertical_line` has no `line_config`.
**Example**
```python
l = ax.get_vertical_line(ax.c2p(-3.5, 2), line_config={"dashed_ratio": 0.85})
```
**How it was checked** Importer notes `no method get_line_from_axis_to_point` / `no parameter line_config`.
**Fix** Register the method (index, point, line_func, color, stroke_width) on top of `axes_line_to_point`; add `dashed_ratio` / `dash_length` parameters.

**Status**: fixed (`get_line_from_axis_to_point(index, point, line_func, line_config, color, stroke_width)` method; `line_config` with `dash_length`, `dashed_ratio`, `buff`, `path_arc` on it and on `get_vertical_line` / `get_horizontal_line` / `get_lines_to_point`)

### input_to_graph_coords / i2gc and point_to_polar / pt2pr (low)
**Manim** (197-229, 1081-1101): `i2gc(x, graph)` = `(x, graph.underlying_function(x))`; `point_to_polar(p)` = (r, theta) of `p2c`.
**Ours** (registry.cpp:1978-1979): not in the set of readable coordinate members.
**Example**
```python
d = Dot(ax.c2p(*ax.i2gc(1, g)))
```
**How it was checked** Read both; the first reader saw `cannot evaluate`.
**Fix** Add both to `live_value` (they return tuples; check the tuple unpacking `*` in the expression reader).

**Status**: fixed (`i2gc` earlier; `point_to_polar` / `pt2pr` are live values now: `(sqrt(x**2 + y**2), arctan2(y, x))` of `p2c(point)`)

### get_graph_label(dot=True, dot_config=...) (low)
**Manim** (1163-1164, 1181-1184): `Dot(point=point, **dot_config)`.
**Ours** (graphing.cpp:1342 `m->add(Dot(point))`, registry.cpp:1658-1665): no `dot_config`.
**Example**
```python
lab = ax.get_graph_label(g, "x^2", x_val=1, dot=True, dot_config={"color": RED, "radius": 0.2})
```
**How it was checked** Read both.
**Fix** Add `dot_config` (a dict of Dot parameters) and apply it to the `Dot`.

**Status**: fixed (`dot_config` with radius, color, fill_color, stroke_color, stroke_width, fill_opacity, stroke_opacity)

### input_to_graph_point without a function: exact search vs tolerance 1e-4 (low)
**Manim** (utils/simple_functions.py:55-76): loop until `|rh - lh| <= 1e-4`, returns the last midpoint, `None` if the target loses its bracket at any step.
**Ours** (graphing.cpp:1160-1168): 60 bisections, bracket checked at the ends only.
**Example**
```python
d = Dot(ax.i2gp(0.37, Line(ax.c2p(-2, 1), ax.c2p(2, 3))))
```
**How it was checked** Read both. The difference in position is at most 1e-4 of the curve length (under a hundredth of a pixel), so it is correct but not worth fixing, except for the failure cases (non-monotonic curves where Manim returns `None` and raises).
**Fix** Port `binary_search` literally (tolerance 1e-4, swap branch) if the failure behaviour matters.

**Status**: fixed (`binary_search` ported literally: tolerance 1e-4, swap branch, `None` becomes the ValueError of Manim)

### plot_implicit_curve has no use_smoothing (low)
**Manim** (833-840; functions.py:242-250): kwargs reach `ImplicitFunction(use_smoothing=True)`.
**Ours** (registry.cpp:1594-1596, graphing.cpp:1209-1215): only `func`, `min_depth`, `max_quads`.
**Example**
```python
c = ax.plot_implicit_curve(lambda x, y: x**2 + y**2 - 4, use_smoothing=False)
```
**How it was checked** Read both sides (`ImplicitFunction` in graphing.cpp would need the flag).
**Fix** Add `use_smoothing` and pass it through.

**Status**: fixed (`use_smoothing` is passed to ImplicitFunction)

### Extra: a number as axis label (low)
**Manim** (352-385): `label: float | str | VMobject`; `_create_label_tex` makes `MathTex(str(label))` for a float.
**Ours** (registry.cpp:1569-1574): `get_x_axis_label(5)` is neither a string literal nor an object name, so it throws.
**Example**
```python
lab = ax.get_x_axis_label(5)
```
**How it was checked** Read both sides.
**Fix** Covered by the fix of the inline-constructor finding (accept numbers in `label_of`).

**Status**: fixed (`label_of` accepts a number)

## Uncertain
None. (Open detail: whether `plot_surface`'s `set_fill_by_value(axes=self.copy())` colours exactly like our existing `set_fill_by_value`; compare one frame with `compare_manim.py` once Manim is installed.)

## Refuted
None.

## Compared and equal
Taken from the first reader and spot-checked by reading: default ranges and the step added to a 2-item range; c2p / p2c with 2 or 3 numbers and a flat list, origin shift for ranges without 0, z ignored on 2D axes; `number_to_point` through the tip; `polar_to_point` / `pr2pt`; `get_origin`; `_get_axis_label` defaults (edge UR, direction, buff 0.1, `shift_onto_screen(buff=0.25)`); `get_axis_labels` order; `add_coordinates()` without arguments on default Axes and planes (tick range, directions, sizes); `get_vertical_line` / `get_horizontal_line` geometry and options `color`, `stroke_width`, `line_func`; `get_lines_to_point` order; `plot` t_range, step / 10 rule, sampling, smoothing, discontinuities, `underlying_function` for `plot`; `plot_parametric_curve` and `plot_polar_graph` defaults; `plot_implicit_curve` ranges and affine map for unrotated axes; `plot_surface` mapping; `input_to_graph_point` on unmoved axes; `get_graph_label` default label, colour, search order, buffers, dot added after colouring; `get_lines_to_point` / `get_area` base behaviour on unmoved axes with y_range containing 0.

## Not compared
Lines 1189-1200 onward (`get_riemann_rectangles` and the classes Axes, ThreeDAxes, NumberPlane, PolarPlane, ComplexPlane); non-linear scaling (LogBase; the Axes builder rejects a `scaling` axis option); c2p with arrays of coordinates; custom `label_constructor`; `add_coordinates` on ThreeDAxes and custom labels; rotated axes for `plot_implicit_curve`; the exact sample count of `np.arange` versus our `ceil(... - 1e-12)`; `get_z_axis_label` and 3D label variants; whether a label passed by name is drawn twice; the rendering of `colorscale` per bezier curve.
