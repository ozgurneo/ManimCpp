# coords-2: mobject/graphing/coordinate_systems.py lines 1200-2400

Compared Manim 0.22.1 `CoordinateSystem` (graph helpers: get_area, riemann rectangles, derivative graphs, secant slope group, T label, graph label) and `Axes` (init, `_create_axis`, `coords_to_point`, `plot_line_graph`) with `src/core/graphing.*` and the Axes / graph-helper entries of `src/model/registry.cpp`. Eleven differences were reported by the first reader. 9 are confirmed, 2 are uncertain (one of them is the second half of a combined finding), 0 are refuted. Manim's side is from the source only; our side was reproduced with `manimcpp import` / `info` for the importer and builder warnings, and read in the code for the geometry. Test scripts: `C:/Users/Özgür Eroglu/AppData/Local/Temp/claude/s/651214373286/scratchpad/audit/coords-2-verify/` (a.py, b.py, c.py).

## Confirmed

### Axes: every axis_config / x_axis_config / y_axis_config key except eight raises (high)
**Manim** (`coordinate_systems.py:1946-1993`, `2068-2069`): the merged dicts are passed whole to `NumberLine`, so any NumberLine keyword (include_ticks, tip_shape, scaling=LogBase, decimal_number_config, ...) works per axis.
**Ours** (`src/model/registry.cpp:563-572`): the loop over `cfg` handles include_numbers, font_size, line_to_number_buff, numbers_to_exclude, numbers_to_include, color, stroke_width (and include_tip, taken out before) and throws for the rest. The evaluation warning replaces the whole Axes, so every graph made from it is lost too. No log scale exists (`number_to_point` / `point_to_number`, `graphing.cpp:1109-1122`, are linear).
**Example**
```python
ax = Axes(axis_config={'tip_shape': StealthTip, 'include_ticks': False})
ax = Axes(x_range=[0, 10, 1], y_range=[-2, 6, 1], tips=False, y_axis_config={'scaling': LogBase(custom_labels=True)})
```
**How it was checked** read both sides (the throw at registry.cpp:572 is unconditional for unknown keys).
**Fix** in the Axes builder: do not throw; apply the keys that the NumberLine builder supports (include_ticks, tick_size, tip_width/length, numbers_with_elongated_ticks, label_direction, stroke_color, decimal_number_config, rotation, unit_size) by building the axis through the same parameters as `NumberLine`, and put unknown ones into an evaluation warning that leaves the Axes standing. Log scaling needs a `scaling` attribute on the axis line and `number_to_point` / `point_to_number` to go through it.

**Status**: fixed (every NumberLine keyword works per axis; `label_constructor` gives an evaluation warning and the Axes stays; `scaling=LogBase(...)` / `LinearBase(...)` is ported: n2p / p2n / ticks / numbers / custom labels / plot / origin shift follow scale.py)

### Graph helpers use the axes frame frozen at plot time (high)
**Manim** (`coordinate_systems.py:739` `plot` builds `lambda t: self.coords_to_point(t, function(t))`; `1063-1064` `input_to_graph_point` returns `graph.function(x)`; `1423-1433` `get_area` uses `graph.function(a)`): the function asks the axes as they are now, so after `VGroup(ax, g).shift().scale()` all helpers land on the moved curve.
**Ours** (`src/core/graphing.cpp:1140-1158`, `VMobject::curve` in `src/core/mobject.h:71`): `CoordFrame` takes origin and unit vectors once, when the graph is built, and `curve` is not updated by shift / scale / rotate of the graph. `coords_to_point` on the other hand reads the moved axes, so the two disagree.
**Example**
```python
ax = Axes(x_range=[0, 5], y_range=[0, 5], x_length=5, y_length=5)
g = ax.plot(lambda x: 0.2 * x ** 2 + 1, color=RED)
VGroup(ax, g).shift(LEFT * 3).scale(0.6)
area = ax.get_area(g, x_range=[1, 4])
d = Dot(ax.i2gp(2, g))
```
**How it was checked** read both sides; the first reader's renders (Riemann boxes far right of the axes, skewed area polygon) agree with the code.
**Fix** make `curve` recompute through the current axes: store the owner axes object id / pointer in the graph and have `input_to_graph_point`, `axes_get_area` and the rectangle code call `coords_to_point(cs, x, f(x))` on the live `cs` instead of `graph.curve`. Only when the graph is moved on its own (without the axes) would Manim's `function` still follow the axes, so the live call is also the correct one there.

**Status**: fixed (same change as in coords-1: graphs ask the live axes)

### axis_config / vertex_dot_style written as dict(key=value) are silently ignored (medium)
**Manim** (`coordinate_systems.py:1956-1959`, `2384-2389`): `dict(...)` is an ordinary dict.
**Ours** (`registry.cpp:320-323`): `dict_of` returns an empty map when there is no `{`. The importer keeps the text `dict(include_numbers=True, color=BLUE)` (b.json lines 10 and 56) and no option or warning follows.
**Example**
```python
ax = Axes(axis_config=dict(include_numbers=True, color=BLUE), tips=False)
lg = ax.plot_line_graph([0, 1, 2], [1, 2, 0.5], vertex_dot_style=dict(stroke_width=3, fill_color=PURPLE))
```
**How it was checked** import of b.py (stored text) plus the code at registry.cpp:320.
**Fix** convert `dict(a=b, ...)` to `{"a": b, ...}` in the importer (where arguments are stored) or teach `dict_of` the `dict(` form.

**Status**: fixed (`dict_of` reads `dict(a=b)`)

### get_area: base of the area is at y = 0, not on the x axis, when the y range excludes 0 (medium)
**Manim** (`1423-1428`, `2175-2185`): `self.c2p(a)` with one coordinate is `x_axis.number_to_point(a)`, a point on the drawn x axis.
**Ours** (`graphing.cpp:1281,1283`, `coords_to_point` at `1125-1130`): `y` defaults to 0 and `number_to_point(ya, 0) - origin` is always added, so the base lies at y = 0 extrapolated.
**Example**
```python
ax = Axes(x_range=[0, 5], y_range=[1, 5], x_length=5, y_length=4)
g = ax.plot(lambda x: 0.1 * x ** 2 + 2)
area = ax.get_area(g, x_range=[1, 4], opacity=1)
```
**How it was checked** read both sides; a.py imports cleanly and the arithmetic of the two functions differs exactly as described.
**Fix** in `axes_get_area` (and wherever a single-coordinate c2p is mirrored) use `number_to_point(*axis_of(cs,0), a)` directly instead of `coords_to_point(cs, a)`.

**Status**: fixed (c2p with one coordinate stays on the x axis)

### angle_of_tangent, slope_of_tangent, i2gc and the @ operator are not evaluated (medium)
**Manim** (`1439-1503`, `1081-1101`, `1864-1870`).
**Ours**: `registry.cpp:1978-1979` lists c2p, n2p, p2n, i2gp, pr2pt, p2c only. c.py: "kept as Python: d = Dot(ax @ (1, 2))  (cannot read ax @ (1, 2) for point)" and the following `self.add` goes with it.
**Example**
```python
line = Line(LEFT, RIGHT).rotate(ax.angle_of_tangent(2, g)).move_to(ax.i2gp(2, g))
d = Dot(ax @ (1, 2))
```
**How it was checked** import of c.py.
**Fix** add `angle_of_tangent`, `slope_of_tangent`, `i2gc` next to `i2gp` in the live-value evaluator (dx = 1e-8 on the graph function), and `a @ b` to the expression parser as `c2p`, `b @ a` as `p2c`.

**Status**: fixed (`@` as before; `angle_of_tangent`, `slope_of_tangent`, `i2gc` / `input_to_graph_coords` are live values, `plot_derivative_graph` uses the same angle)

### plot_derivative_graph / plot_antiderivative_graph drop x_range and other plot keywords (medium)
**Manim** (`1550`, `1610`): `**kwargs` goes to `plot`.
**Ours** (`registry.cpp:1619-1624`): parameters are `graph` (plus y_intercept, samples), nothing else; `graphing.cpp:1235-1256` builds over the whole range.
**Example**
```python
d = ax.plot_derivative_graph(curve, color=RED, x_range=[1, 5])
```
**How it was checked** read both sides (the parameter lists contain no x_range / use_smoothing / discontinuities / dt / use_vectorized).
**Fix** add the plot parameters (x_range, use_smoothing, discontinuities, dt) to both entries and pass them to the shared plot builder.

**Status**: fixed (`x_range`, `use_smoothing`, `discontinuities`, `dt` are passed to plot)

### Labels of get_secant_slope_group and get_T_label must be strings (medium)
**Manim** (`1694-1701`, `1849-1852`): `x_axis._create_label_tex(label)` accepts a mobject, or a number (MathTex of `str`).
**Ours** (`registry.cpp:1575-1579`): `label_text` throws "expected a string". c.py reproduces it: "warning: l: label: expected a string"; the whole group is lost. `label_of` (get_graph_label) also rejects a number.
**Example**
```python
slopes = ax.get_secant_slope_group(x=2.0, graph=graph, dx=1.0, dx_label=Tex("dx = 1.0"), dy_label="dy")
t_label = ax.get_T_label(x_val=4, graph=graph, label=Tex("x-value"))
```
**How it was checked** import and info of c.py.
**Fix** make `label_text` / `label_of` return a mobject: a looked-up object, a string as MathTex, a number as `MathTex(str(n))`.

**Status**: fixed (strings, numbers or mobjects)

### Axes(x_length=None / y_length=None) gives 12 x 6 (medium)
**Manim** (`1935-1936`, `2068-2069`; the `NumberLine` default for `length=None` is `unit_size` 1).
**Ours** (`registry.cpp:535`, `551`): null means "default", so 12 / 6. b.json has `"x_length": null`.
**Example**
```python
ax = Axes(x_range=[0, 5], y_range=[0, 3], x_length=None, y_length=None)
```
**How it was checked** import of b.py, code at registry.cpp:535.
**Fix** the importer should keep an explicit `None` for these two parameters as a distinct value (e.g. `0`, "unit size") and the builder should use `length = (max - min)` for it.

**Status**: fixed (an explicit None gives the unit size; the export writes `x_length=None`)

### The parts of a plot_line_graph cannot be addressed (medium)
**Manim** (`2373-2393`): VDict with keys "line_graph" and "vertex_dots".
**Ours** (`graphing.cpp:1222-1232`): two unnamed submobjects; the importer cannot read `lg["line_graph"]` (b.py: "kept as Python: self.play(Create(lg["line_graph"]))").
**Example**
```python
self.play(Create(lg["line_graph"]))
self.play(lg["vertex_dots"].animate.set_color(RED))
```
**How it was checked** import of b.py.
**Fix** in `object_part`, resolve a string key on a VDict by the key (the VDict keeps keys, see `VDict(show_keys=True)`), and register the two keys when building.

**Status**: fixed (VDict keys `line_graph` and `vertex_dots`)

### axis_config stroke_width is also put on the arrow tip (low)
**Manim** (`mobject/geometry/tips.py:280-282`): the filled tip has stroke width 0 and is not touched by the line's stroke width.
**Ours** (`registry.cpp:570`): sets `stroke_width` for every member of `line->family()`, tip included (the tip is added at `geometry.cpp:327`).
**Example** `ax = Axes(axis_config={"stroke_width": 8})`
**How it was checked** read both sides.
**Fix** skip the tip (and ticks keep their own width) in that loop: set it on the line and the tick group only.

**Status**: not changed - number_line.py:245 sets the tip's stroke to the axis colour and width (numberline-functions.md), which is what is implemented now

### get_riemann_rectangles: one rectangle fewer than numpy's arange (low)
**Manim** (`1291-1294`): `np.arange(1, 1.3, 0.1)` has `ceil(0.30000000000000004 / 0.1) = 4` items.
**Ours** (`graphing.cpp:1302`): `ceil((hi - lo) / dx - 1e-12)` gives 3.
**Example** `ax.get_riemann_rectangles(curve, x_range=[1, 1.3], dx=0.1)`
**How it was checked** arithmetic on the double values (ceil(3.0000000000000004) = 4) against the code.
**Fix** drop the `- 1e-12`: `ceil((hi - lo) / dx)` in doubles is numpy's length formula.

**Status**: fixed (numpy's arange length)

## Uncertain

### Smaller unsupported arguments (low)
- `get_graph_label(dot_config=...)` is not a parameter in `registry.cpp:1658-1660` and the importer notes it: confirmed missing (Manim `1116`, `1182` pass it to `Dot`). A default white dot is drawn.
- `plot_antiderivative_graph(use_vectorized=...)` is missing; it has no effect on results, so only the importer note matters.
- Negative `dx` in `get_riemann_rectangles` throws (`graphing.cpp:1297`); numpy's arange accepts it. Rare.
- `get_T_label(triangle_color=None)`: Manim's default is WHITE (`1797`) and `set_fill(color=None)` is passed straight on. Whether None leaves the polygon's own colour (the first reader says BLUE) depends on `VMobject.set_fill` / `Mobject` colour parsing of None, which was not followed to the end. What would settle it: read `VMobject.set_fill` (`color=None` keeps the previous fill) in `vmobject.py`; if it keeps the previous fill, the triangle keeps RegularPolygon's default colour (BLUE). Ours gives white.

**Status**: fixed: `get_T_label(triangle_color=None)` keeps the polygon's own colour (set_fill(color=None) does not change the colour, RegularPolygon is BLUE); `get_graph_label(dot_config=...)` is a parameter; a negative `dx` in `get_riemann_rectangles` is numpy's arange (empty, or reversed when x_range is reversed), only 0 raises; `plot_antiderivative_graph(use_vectorized=...)` not added (no effect on the result)

## Refuted
None. Every finding of the first reader matched the sources, except that the `triangle_color=None` detail above is not decided.

## Compared and equal
_origin_shift (graphing.cpp:1104, geometry.cpp:338); Axes.__init__ defaults (ranges, 12 x 6, tips, numbers_to_exclude [0], exclude_origin_tick, y axis rotation and LEFT labels) and the final centring shift; _create_axis placement for ranges not containing 0; Axes.coords_to_point with 2-3 coordinates and point_to_coords (linear); merging of axis_config with x/y_axis_config for the supported keys including include_tip per axis; get_riemann_rectangles (x_range defaults with / without bounded_graph, left / right / center samples, y_point, Rectangle replace(stretch), signed-area colour inversion, blend, stroke / fill defaults, color_gradient); get_area (x_range defaults, clamping to bounded_graph, point filter over graph points, reversed bounded points, set_opacity then colours, default (BLUE, GREEN)); plot_derivative_graph formula (dx 1e-8) and default GREEN; plot_antiderivative_graph (trapezoid, y_intercept); get_secant_slope_group (dx default, interim point, colours, label scaling, next_to, secant scaled to length, group order); get_vertical_lines_to_graph; get_T_label geometry (size, placement, label below, line kinds, group order); get_graph_label (colour, search, next_to, shift_onto_screen, dot); plot_line_graph (line colour, radius, z_values, dot style keys in `{}` form); get_line_from_axis_to_point defaults.

## Not compared
NumberLine internals that Axes relies on (tick placement, tip shortening, number labels, number_to_point with tips); `coords_to_point` with arrays / lists of points and `point_to_coords` with several points; `get_axis_labels` / `get_x_axis_label` (defined before line 1200); the binary-search branch of `input_to_graph_point` for graphs not made by plot; 3D use of these helpers on ThreeDAxes; kwargs forwarded to Polygon in get_area beyond stroke_width; the statement `VGroup(ax, g).shift(...)` being kept as a Python-code step (importer audit). No Manim renders were available.
