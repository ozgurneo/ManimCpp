# numberline-functions: mobject/graphing/number_line.py, functions.py, scale.py

The first reader listed 13 differences. All 13 were checked against both sources; 13 are confirmed (one with a corrected description), 0 are uncertain and 0 refuted. One more difference was added (a reversed `t_range` draws a curve in our code, nothing in Manim). Several were also reproduced with `manimcpp import` / `info` / `python` / `frame` (temporary files in `scratchpad/audit/numberline-functions-verify/`).

## Confirmed

### NumberLine() default x_range is [-8, 8, 1]; Manim's is [-7, 7, 1] (high)
**Manim** number_line.py:178-183: `[round(-frame_x_radius), round(frame_x_radius), 1]` = [-7, 7, 1] (7.11 rounds to 7).
**Ours** registry.cpp:508 default `{-8, 8, 1}`; geometry.h:45 default `-8, 8`. (`Axes` correctly uses -7..7.)
**Example**
```python
nl = NumberLine(include_numbers=True).scale(0.5)
```
**How it was checked** Read both sides. The export writes `NumberLine()` without x_range, so Python Manim and the preview disagree.
**Fix** registry.cpp:508 default `{-7, 7, 1}`; geometry.h default likewise.

**Status**: fixed (-7..7)

### NumberLine keyword arguments unit_size, rotation, tick_size, numbers_with_elongated_ticks, longer_tick_multiple, exclude_origin_tick, tip_width, tip_height, tip_shape, decimal_number_config, label_constructor, scaling are silently ignored (high)
**Manim** number_line.py:141-275 (unit_size 231-235, rotation 250, tip 239-245, decimal_number_config 188-191, scaling 198 and 252-268), add_ticks 287-303.
**Ours** registry.cpp:507-530 reads only x_range, length, include_tip, include_ticks, include_numbers, font_size, label_direction, line_to_number_buff, numbers_to_exclude, numbers_to_include. The C++ `NumberLine()` (geometry.cpp:302) already takes `unit_size`, `numbers_with_elongated_ticks`, `exclude_origin_tick` but the builder does not pass them; tick size 0.1 and tip 0.35 are hard-coded. The importer moves the rest to `extra_kwargs` (python_import.cpp:896-905) with no note.
**Example**
```python
l1 = NumberLine(x_range=[-10, 10, 2], unit_size=0.5, numbers_with_elongated_ticks=[-2, 4], include_numbers=True, font_size=24)
l3 = NumberLine(x_range=[-5, 6, 1], length=6, include_tip=True, include_numbers=True, rotation=10 * DEGREES)
```
**How it was checked** `import` of a script with unit_size, rotation, tick_size, scaling: no note, no warning; `python` export keeps them only inside extra_kwargs, so Python Manim shows the real result and the preview does not.
**Fix** Add parameters to the NumberLine schema (unit_size, tick_size, longer_tick_multiple, numbers_with_elongated_ticks, exclude_origin_tick, rotation, tip_width/height, decimal_number_config / num_decimal_places) and pass them on; apply `rotation` after the ticks and before the numbers. Until then give an importer/evaluation warning like Axes does for `scaling`. LogBase needs a scale.py port (see below).

**Status**: fixed (unit_size, tick_size, longer_tick_multiple, numbers_with_elongated_ticks, exclude_origin_tick, tip_width/height/shape, decimal_number_config; `rotation=` is now the constructor argument (rotate before the numbers are added, so they stay upright; it no longer doubles up with the generic post `rotation`); `scaling=LogBase(...)` / `LinearBase(...)` works; `label_constructor` gives a warning)

### UnitInterval accepts only unit_size (medium)
**Manim** number_line.py:698-726: `**kwargs` go to NumberLine; `decimal_number_config` default `{"num_decimal_places": 1}`; `numbers_with_elongated_ticks` default [0, 1].
**Ours** registry.cpp:531-532, geometry.cpp:331-336.
**Example**
```python
ui = UnitInterval(include_numbers=True, length=6)
```
**How it was checked** Source on both sides; `import` of this line gives `UnitInterval(include_numbers=True, length=6)` in the export with no note while the preview shows the default.
**Fix** Build UnitInterval in the registry on top of the NumberLine builder (x_range (0, 1, 0.1), unit_size 10, elongated [0, 1], 1 decimal) and forward the other parameters.

**Status**: fixed (all NumberLine keywords)

### color / stroke_width of a NumberLine reach only the line (high)
**Manim** number_line.py:305-326 `get_tick` ends in `result.match_style(self)`; 239-245 `tip.set_stroke(self.stroke_color, self.stroke_width)`; arc.py:172-173 the tip is filled / stroked with `self.get_color()`.
**Ours** registry.cpp:403-419: NumberLine / UnitInterval are in `containers`, so `apply_common` styles only the node; geometry.cpp:321-322 (tick width = default) and 327 (white tip).
**Example**
```python
nl = NumberLine(x_range=[-4, 4, 1], length=8, include_tip=True, color=RED, stroke_width=6)
```
**How it was checked** Read both sides (first reader rendered it; the container rule in registry.cpp is unambiguous). Numbers stay white in Manim too (labels are separate).
**Fix** In the NumberLine builder style ticks and tip from the node's colour / stroke after `apply_common` (or give the builder the colour and width); same for UnitInterval and the axes built from it.

**Status**: fixed (ticks and tip take the colour and width)

### NumberLine methods and attributes are not available (high)
**Manim** number_line.py:277-285 (rotate_about_zero / number), 287-329 (add_ticks, get_tick, get_tick_marks), 453-458 (get_unit_size, get_unit_vector), 460-524 (get_number_mobject(s), get_labels), 526-579 add_numbers, 581-644 add_labels, 686-695 `@`.
**Ours** none in `native_methods()`; only n2p / p2n are live values (registry.cpp ~1978).
**Example**
```python
nl = NumberLine(x_range=[0, 5, 1], length=5)
nl.add_numbers(font_size=24)
nl.add_labels({1: "one"})
d = Dot(nl @ 4)
```
**How it was checked** Reproduced: `import` keeps `nl2.add_numbers(font_size=24)`, `Dot(nl2 @ 4)` ("cannot read nl2 @ 4 for point") and `nl2.numbers[2].set_color(RED)` as Python; `Square(side_length=nl2.get_unit_size())` is imported and then warns "cannot evaluate nl2.get_unit_size()".
**Fix** Add methods `add_numbers`, `add_labels`, `add_ticks`, `rotate_about_zero/number` to `native_methods()`, live values `get_unit_size`, `get_unit_vector` and `@` in `live_values`, and `object_part` names `numbers`, `ticks`, `tip`, `labels` (store the group index in attrs when the line is built).

**Status**: fixed (`add_numbers`, `add_labels`, `add_ticks`, `rotate_about_zero/number`, `get_unit_size`, `get_unit_vector`, parts `ticks` / `numbers` / `tip` / `labels`; the `@` operator is now rewritten by the importer: `nl @ 4` -> `nl.n2p(4)`)

### Submobject order with a tip: Manim [tip, ticks, numbers], ours [ticks, tip, numbers] (medium)
**Manim** number_line.py:239-248: `add_tip` runs before `add_ticks`; arc.py:132 `add_tip` does `self.add(tip)`.
**Ours** geometry.cpp:325 (`m->add(tg)`) then 327 (`m->add(ArrowTip)`).
**Example**
```python
nl = NumberLine(x_range=[-4, 4, 1], length=8, include_tip=True)
nl[0].set_color(YELLOW)   # the tip in Manim
```
**How it was checked** Read both sides (ours is a plain two-line ordering). The same function builds the Axes axes.
**Fix** Move the tip `add` above the ticks block in geometry.cpp (check the Axes code and the axis_numbers index lookups that may rely on the order).

**Status**: fixed

### Export writes integer x_range as floats, changing Manim's label decimals (medium)
**Manim** number_line.py:679-684 `_decimal_places_from_step` looks at `str(step)`: `2` gives 0 places, `2.0` gives 1.
**Ours** FloatList values are stored as doubles; `to_python` prints `[-10.0, 10.0, 2.0]`. Reproduced: `x_range=[-10, 10, 2]` exported as `x_range=[-10.0, 10.0, 2.0]`. tex.cpp:440-444 uses the value, so a script that writes `2.0` shows no decimals in the preview.
**Example**
```python
nl = NumberLine(x_range=[-10, 10, 2], length=10, include_numbers=True)
```
**How it was checked** Ran `import` + `python`; source read.
**Fix** Keep whether the step was an integer literal (e.g. store the original text or an int in the JSON, print ints without `.0`) and derive the decimal places from that; a float literal `2.0` must give 1 place.

**Status**: fixed for the export and the stored project (integer literals of `*_range` parameters stay JSON integers and print without `.0`); not changed: a float literal `2.0` as the step still shows no label decimals in the preview, because a project saved by the editor holds integral values as doubles and would change

### ParametricFunction / FunctionGraph: scaling is silently ignored (low)
**Manim** functions.py:110, 160-166 (`scaling.function` on the t values); scale.py:93-173.
**Ours** registry.cpp:1110-1122 has no `scaling`; `LogBase` / `LinearBase` appear nowhere in src/ (grep).
**Example**
```python
f = ParametricFunction(lambda x: np.array([x, 0.1 * x, 0]), t_range=[0, 1, 0.5], scaling=LogBase(base=2))
```
**How it was checked** Source and grep.
**Fix** Port scale.py (`LinearBase(scale_factor)`, `LogBase(base, custom_labels)` with `function` / `inverse_function`) and apply it to the sample times in `ParametricCurve` and to NumberLine.

**Status**: fixed (`scale_function` / `scale_inverse` in geometry.cpp; NumberLine / Axes `scaling`, `ParametricFunction(scaling=...)` and `Axes.plot` on a scaled x axis; `FunctionGraph` has no `scaling` in Manim either)

### A scene method given by name (self.func) is not read, and the export drops the method (medium)
**Manim** functions.py:58-64, 117-121: any callable.
**Ours** the function stays the text `self.func`; reproduced: evaluation warns "expected a lambda ... (got `self.func`)", nothing is drawn, and the exported class has no `def func`.
**Example**
```python
class S(Scene):
    def func(self, t):
        return (np.sin(2 * t), np.sin(3 * t), 0)
    def construct(self):
        self.add(ParametricFunction(self.func, t_range=(0, TAU)))
```
**How it was checked** Ran `import`, `python`, `info`.
**Fix** In the importer resolve `self.method` for a scene helper with a single `return` to a lambda (the existing `symbolic` machinery for functions given by name), and keep the helper methods when exporting.

**Status**: fixed (`self.func` becomes the function `func`, then a lambda; a `self.add(ParametricFunction(self.func, ...))` written inline in self.add is still kept as Python, as every inline constructor with a lambda there is)

### get_function / get_point_from_function are not available (low)
**Manim** functions.py:135-139, 234-238.
**Ours** not implemented; reproduced: `Dot(g.get_point_from_function(1))` imports and then warns "cannot evaluate g.get_point_from_function(1)".
**Example**
```python
g = FunctionGraph(lambda t: np.cos(t))
p = Dot(g.get_point_from_function(1))
```
**How it was checked** Ran `info`.
**Fix** Add to `live_values`: evaluate `VMobject::curve` at t (for FunctionGraph the point is `(x, f(x), 0)`).

**Status**: fixed for `get_point_from_function(t)` (a live value: the curve at t); `get_function()` returns a Python callable and has no value in a project, so it is not available

### The tip of a NumberLine has no stroke (low)
**Manim** number_line.py:245 `self.tip.set_stroke(self.stroke_color, self.stroke_width)`.
**Ours** geometry.cpp:327 / 209-216: `ArrowTip` has stroke width 0 (the project note on tips is about `Arrow`).
**Example**
```python
nl = NumberLine(x_range=[0, 4, 1], length=6, include_tip=True, stroke_width=8)
```
**How it was checked** Read both sides.
**Fix** After creating the tip in `NumberLine()` set its stroke colour and width to the line's.

**Status**: fixed

### numbers_to_include=[] shows all numbers; numbers_to_exclude compares with a tolerance (low)
**Manim** number_line.py:251 (`is not None`), 553-554 (only `None` means the tick range), 567 (`x in excluding`, exact).
**Ours** tex.cpp:445 `a.include.empty() ? tick_range : a.include`; 447 `abs(x - e) < 1e-9`.
**Example**
```python
a = NumberLine(x_range=[0, 3, 1], numbers_to_include=[])
b = NumberLine(x_range=[0, 1, 0.1], length=8, include_numbers=True, numbers_to_exclude=[0.3])
```
**How it was checked** Read both sides (np.arange gives 0.30000000000000004 for the fourth value).
**Fix** Pass "given" separately from the list (`AxisNumbers::has_include`) and compare exactly (or accept that the tolerance is friendlier and document it).

**Status**: fixed (an empty `numbers_to_include` shows no numbers; `numbers_to_exclude` compares exactly, like `x in excluding`)

### np.arange length uses a 1e-12 fudge (low)
**Manim** functions.py:161-166; number_line.py:346, 353: numpy length is `ceil((stop - start) / step)`; `3 / 0.1` is 30.000000000000004, so 31 values.
**Ours** geometry.cpp:1420 and tex.cpp:420 `ceil(... - 1e-12)` gives 30.
**Example**
```python
f = ParametricFunction(lambda t: np.array([t, np.sin(t), 0]), t_range=[0, 3, 0.1])
nl = NumberLine(x_range=[0, 3, 0.1], length=9, include_tip=True)
```
**How it was checked** Read both sides; rendered `NumberLine(x_range=[0, 3, 0.1], include_tip=True)`: no tick at 3 (Manim has one under the tip, and a number with include_numbers). Without a tip the `+1e-6` hides the issue.
**Fix** Drop the `- 1e-12` in both places (numpy's own formula), keeping the sample `start + k * step`.

**Status**: fixed (numpy's `ceil((stop - start) / step)` in ParametricFunction, the tick range and the lambda `np.arange`; note that `3 / 0.1` is exactly 30.0 in doubles, the cases that changed are like `np.arange(1, 1.3, 0.1)`)

### ParametricFunction raises for a non-positive step (low; corrected)
**Manim** functions.py:160-177: `np.arange` with a wrong-signed step is empty, so the path is the single point f(t2); no error. ImplicitFunction has no range check.
**Ours** geometry.cpp:1410 throws "the step of t_range must be positive"; graphing.cpp:610 throws "empty range". (The first reader's text about t_min > t_max was confused; see the added finding for that case.)
**Example**
```python
f = ParametricFunction(lambda t: np.array([t, 1, 0]), t_range=[0, 1, -0.1])
```
**How it was checked** Reproduced the warning with `info`.
**Fix** Do not throw: produce no curve for a step <= 0 (n = 0) and keep only f(t2) as Manim does (a zero step would raise in numpy).

**Status**: fixed (a wrong-signed step is an empty arange and only f(t2) remains, so nothing is drawn; a step of 0 still raises like numpy's ZeroDivisionError)

### Added: ParametricFunction with t_min > t_max draws the curve (low)
**Manim** functions.py:150-166: `boundary_times = [t_min, t_max]` is sorted only in the `discontinuities` branch, so `t_range=[1, 0]` gives `np.arange(1, 0, 0.01)` = empty and one point: nothing is drawn.
**Ours** geometry.cpp:1411-1414 always sorts `bounds`, so the curve from 0 to 1 is drawn.
**Example**
```python
f = ParametricFunction(lambda t: np.array([t, t, 0]), t_range=[1, 0])
```
**How it was checked** Rendered: a diagonal line from the origin is visible.
**Fix** Sort only when discontinuities are present, as Manim does.

**Status**: fixed (the boundary times are sorted only with `discontinuities`)

## Uncertain
None.

## Refuted
None.

## Compared and equal
(as reported by the first reader, plus what was seen again here)
- NumberLine length vs unit scale, centring on the middle of the range; get_tick_range in all branches (positive / negative / containing 0, +1e-6 only without a tip, exclude_origin_tick); tick size 0.1 and elongated x2; tip size 0.35 and the shortened line; number_to_point / point_to_number; label placement, font_size, line_to_number_buff, numbers_to_include / exclude, decimal places from a fractional step; labels white under `color`; UnitInterval default geometry.
- ParametricFunction defaults (t_range, step 0.01, dt 1e-8, discontinuity boundaries, sub-paths, last sample t2, smoothing); FunctionGraph defaults (+-frame_x_radius, yellow, 3-element range); ImplicitFunction parameters and defaults (min_depth 5, max_quads 1500, tolerance).
- Axes with `scaling` in an axis config gives an explicit warning.

## Not compared
- The isosurfaces port (graphing.cpp:435-603): tree building, triangulation and curve tracing were not compared line by line (the package is not in the Manim tree).
- make_smooth, DecimalNumber / MathTex label rendering (other units).
- scale.py: `LogBase.get_custom_labels` and `inverse_function` error cases (nothing exists on our side).
- `use_vectorized` only for lambdas that also work per scalar.
- Axes / NumberPlane use of NumberLine (axis_config, add_coordinates, origin placement); the tip order, tip stroke and colour findings above apply to them as well.
- No pixel comparison against real Manim (not installed).
