# probability-numbers: mobject/graphing/probability.py, mobject/value_tracker.py, mobject/text/numbers.py

The second reader re-read the three Manim 0.22.1 files against src/core/graphing.cpp, src/core/tex.cpp and src/model/registry.cpp, and re-ran the importer on small scripts. Of the 15 differences the first reader listed, 15 are confirmed and none refuted or uncertain. One impact was corrected, and the cause of the `c2p` failure on a BarChart was traced (BarChart finding 6). No extra differences beyond that were added.

## Confirmed

### BarChart.change_bar_values / get_bar_labels are missing (high)
**Manim** (probability.py:435-557): `get_bar_labels` returns a VGroup of `Tex(str(value))` per bar; `change_bar_values` stretches each bar keeping its base, flips on sign change, rebuilds a zero bar, re-applies the colour gradient and updates `self.values`. Usable through `.animate`.
**Ours** (registry.cpp:1142-1150): only the constructor is registered; neither method exists.
**Example**
```python
chart = BarChart(values=[-5, 40, -10, 20, -3], y_range=[-20, 50, 10])
self.add(chart, chart.get_bar_labels(font_size=48))
self.play(chart.animate.change_bar_values([1, 2, 3, 4, 5]))
```
**How it was checked** Read both sides; grep of src/ finds no `change_bar_values` / `get_bar_labels`; the importer keeps them as Python steps.
**Fix** Add `change_bar_values` as a method and an `animate` target in the registry (needs `values` stored in attrs and bars addressable); add `get_bar_labels` as a `mobject_method` object.

**Status**: fixed (change_bar_values method and .animate form, get_bar_labels as an object method; the chart keeps its values in attrs; update_colors is accepted but the bar colours are left as they are)

### ValueTracker.increment_value and the in-place operators are missing (high)
**Manim** (value_tracker.py:93-193): `increment_value`, `+=`, `-=`, `*=`, ... change the tracker; the class docstring uses `increment_value` in an updater.
**Ours** (registry.cpp:2422-2426): only `set_value`; no `increment_value` (gui.cpp only scans for the text).
**Example**
```python
tracker = ValueTracker(0)
tracker.add_updater(lambda m, dt: m.increment_value(dt))
self.wait(2)
self.play(tracker.animate.increment_value(-2))
```
**How it was checked** Importer output reproduced: `t.increment_value(1)` and `t.animate.increment_value(-2)` "kept as Python (.animate.increment_value is not available in the editor)".
**Fix** Add `increment_value(d_value)` to `native_methods` (`points[0].x += d`); make the importer fold `t += x` / `t -= x` into `increment_value` calls (and `*=`, `/=` into `set_value` of the live value).

**Status**: fixed (increment_value on ValueTracker / DecimalNumber, also .animate and in updaters; the importer turns `t += x` and `t -= x` into increment_value; `*=`, `/=`, `//=`, `%=` and `**=` become the methods `__imul__`, `__itruediv__`, `__ifloordiv__`, `__imod__`, `__ipow__` with the tracker's own arithmetic, no Python needed)

### Variable: tracker, value, label not reachable; label cannot be a mobject; value does not follow a tracker (high)
**Manim** (numbers.py:448-476): `self.label`, `self.tracker = ValueTracker(var)`, `self.value` with an updater `set_value(tracker.get_value())`; the label may be a mobject.
**Ours** (tex.cpp:399-412, registry.cpp:883-887, object_part at registry.cpp:1795-1840): static label = number; label is `PK::String`; `object_part` knows no `tracker`/`value`/`label`.
**Example**
```python
v = Variable(10, "{a}_{i}", var_type=Integer)
v.value.set_color(GREEN)
self.play(v.tracker.animate.set_value(20))
```
**How it was checked** Importer reproduced: `v.tracker.animate.set_value is not a Manim animation class`; code read.
**Fix** Build Variable as label + hidden tracker child + value with a `set_value` updater; add `tracker` / `value` / `label` to `object_part`; accept an object for `label`.

**Status**: fixed (the tracker is a hidden part of the Variable, an updater makes the value follow it; v.tracker, v.value, v.label work as parts, the label may be an object)

### DecimalNumber.set_value erases attributes stored on the number (medium)
**Manim** (numbers.py:274-309): only submobjects / number are replaced; other instance attributes stay.
**Ours** (tex.cpp:388): `d.attrs = n->attrs;` replaces the whole map, deleting `@t` and friends.
**Example**
```python
num = DecimalNumber(0); num.t = 0
def tick(mob, dt):
    mob.t += dt
    mob.set_value(mob.t)
num.add_updater(tick)
```
**How it was checked** Read tex.cpp:364-390 (attrs is assigned wholesale) against numbers.py; first reader's frame at t=1.5 shows 0.00.
**Fix** Merge: copy only the keys `number` (and recomputed `initial_height` is not needed, keep the old one) into `d.attrs` instead of assigning.

**Status**: fixed (set_value merges the recomputed keys into attrs; attributes stored by a script stay)


### BarChart ignores x_axis_config / y_axis_config / axis_config / tips (medium)
**Manim** (probability.py:323-343, 380-387): configs are merged into the axes; `x_axis.font_size` and `line_to_number_buff` drive the bar names.
**Ours** (registry.cpp:1142-1150, graphing.cpp:188-225): no such parameters; 24/48 scale and 0.25 buff hard-coded, `Axes(..., false)`.
**Example**
```python
chart = BarChart(values=[-5, 40, -10, 20, -3], bar_names=list("abcde"), y_range=[-20, 50, 10], x_axis_config={"font_size": 36})
```
**How it was checked** Read both sides; the arguments land in `extra_kwargs` and the builder never reads them (graphing.cpp:177-225).
**Fix** Pass the Python dicts to the BarChart builder: read `font_size`, `decimal_number_config`, `tips`, and route the rest into `Axes` the way registry.cpp:537-546 does for Axes.

**Status**: fixed (axis_config / x_axis_config / y_axis_config / tips go through the same option reader as Axes; the bar names use the x axis font_size and line_to_number_buff; the axes are built from NumberLineOptions)


### BarChart is not usable as a coordinate system; chart.bars not reachable (medium)
**Manim** (probability.py:223, 330, 433): BarChart is an Axes; `self.bars` is an attribute.
**Ours**: graphing.cpp:215 inserts the `bars` group at `submobjects[0]`, but `axis_of` (graphing.cpp:1086-1093) looks for the axes at submobjects[0] / [1] (offset 0 for a type that is not NumberPlane / PolarPlane), finds the bars group and returns nullptr. That is the cause of the c2p failure. `object_part` has no `bars` member.
**Example**
```python
chart = BarChart(values=[3, 5, 2, 4])
self.add(chart, Dot(chart.c2p(1.5, 5)))
chart.bars[0].set_color(GREEN)
```
**How it was checked** Reproduced: `info` prints "warning: d: cannot evaluate c.c2p(1.5,5)". The cause was read in `axis_of`.
**Fix** In `axis_of` give `BarChart` `first = 1`; add `bars` to `object_part` (submobjects[0]); check that every user of `submobjects[0]` as x axis (e.g. the compare tool) agrees.

**Status**: fixed (c2p and friends, and chart.bars as a part: BarChart.bars, also in the importer as chart.bars[0].set_color(...))

### SampleSpace indexing: space[i] returns the group of parts (medium)
**Manim** (probability.py:215-220): `__getitem__` goes to `horizontal_parts`, then `vertical_parts`, then the submobjects.
**Ours** (registry.cpp:1798-1816, graphing.cpp:258): plain `submobjects[k]`, and the parts are one group.
**Example**
```python
b = SampleSpace(width=2, height=2)
b.divide_horizontally([0.3])
b[0].set_color(RED)
```
**How it was checked** Read both; first reader's frame shows the whole rectangle red.
**Fix** In `object_part`, for `type_name == "SampleSpace"` with a division group, index into that group (horizontal first); record which division in attrs.

**Status**: fixed (space[i] goes to horizontal_parts, then vertical_parts; .horizontal_parts / .vertical_parts / .title members)


### DecimalNumber edge_to_fix is ignored (medium)
**Manim** (numbers.py:95, 291, 296): `get_edge_center(edge_to_fix)` and `move_to(point, edge_to_fix)`.
**Ours** (tex.cpp:375-378): LEFT hard-coded; no parameter (registry.cpp:869-874).
**Example**
```python
d = DecimalNumber(5, edge_to_fix=RIGHT).to_edge(RIGHT)
self.add(d); d.set_value(12345.5)
```
**How it was checked** Read both sides; grep for `edge_to_fix` in src/ finds nothing.
**Fix** Add a vector parameter (store in attrs as three numbers) and use `get_critical_point(edge)` in `set_decimal_value`.

**Status**: fixed (edge_to_fix parameter, stored in attrs, used by set_value)


### ComplexValueTracker cannot hold complex values; DecimalNumber cannot show them (medium)
**Manim** (value_tracker.py:207-242; numbers.py:204-209, 265-272): value stored as (re, im) in `points[0]`.
**Ours** (registry.cpp:1481-1486, 2422-2424, 1958-1961): scalar in x only.
**Example**
```python
tracker = ComplexValueTracker(-2+1j)
dot = Dot().add_updater(lambda x: x.move_to(tracker.points))
self.play(tracker.animate.set_value(3+2j))
```
**How it was checked** Reproduced: `cannot read -2+1j for value`.
**Fix** Teach `Lambda`/the importer complex literals (`1j`), store (re, im) in `points[0]` and let `set_value` write both; `get_value` of this class returns a complex.

**Status**: fixed (complex literals are read as [re, im]; the tracker keeps (re, im) in points[0]; set_value / animate.set_value(3+2j); DecimalNumber(1+2j) and set_value show "1.0+2.0i"; exported as complex(re, im))


### SampleSpace p_list as float / np.array not imported; add_title and brace/label methods missing (medium)
**Manim** (probability.py:76-98, 122-213): `tuplify` accepts a float; `add_title`, `get_*_braces_and_labels`, `get_horizontal_division` exist.
**Ours** (registry.cpp:2597-2606): `p_list` is a FloatList, only `divide_horizontally` / `divide_vertically` exist.
**Example**
```python
s.divide_horizontally(0.3)
t.divide_vertically(p_list=np.array([0.37, 0.13, 0.5]), colors=[BLACK, WHITE, GRAY], vect=RIGHT)
t.add_title("x")
```
**How it was checked** Reproduced: all three kept as Python steps.
**Fix** Accept a scalar for `p_list` (wrap into a list) and `np.array([...])` through `array_value`; add `add_title` (Tex above, width clamp) and the brace methods as mobject methods.

**Status**: fixed (scalar and np.array p_list, add_title, add_label, add_braces_and_labels, get_side/top/bottom_braces_and_labels, get_horizontal_division / get_vertical_division; min_num_quads is accepted but the Brace always has the default curve count)


### DecimalNumber font_size setter, increment_value, include_background_rectangle, mob_class missing (medium)
**Manim** (numbers.py:137-153, 201-202, 217-230, 314-316).
**Ours** (registry.cpp:857-874): none of these parameters or methods; they go to `extra_kwargs`.
**Example**
```python
d = DecimalNumber(3.14159, include_background_rectangle=True)
d.font_size = 96
d.increment_value(2)
```
**How it was checked** Grep for `include_background_rectangle|mob_class` in src/ finds nothing; first reader's importer output (`set has no parameter 'font_size'`).
**Fix** `increment_value` as a method (see ValueTracker); a `font_size` setter as `scale(new / current)`; background rectangle via `add_background_rectangle`.

**Status**: fixed (`d.font_size = 96` scales by new / current font size, increment_value, include_background_rectangle, mob_class accepts MathTex only and raises for others so the line stays Python)


### DecimalNumber.set_value keeps per-digit styles (low)
**Manim** (numbers.py:297-308, vectorized_mobject.py:193-204): `init_colors()` at the end re-applies the parent's own fill and stroke to the family.
**Ours** (tex.cpp:379-386): old glyph styles copied, no final init_colors.
**Example**
```python
d = Integer(42).set_color_by_gradient(BLUE, YELLOW)
d.set_value(1234)
```
**How it was checked** Read both; `set_color_by_gradient` colours only members with points, so the parent keeps its default. The result was not rendered by Manim.
**Fix** After the match_style loop set `fill_color/opacity` and `stroke_*` of the whole family to the number's own.

**Status**: fixed (set_decimal_value ends with init_colors: fill, stroke, background stroke and sheen of the number on the whole family)

### BarChart with fewer bar_names than values throws (low)
**Manim** (probability.py:368-376): `zip(val_range, bar_names, strict=True)` where `val_range` is built from `len(bar_names)`, so fewer names label the first bars.
**Ours** (graphing.cpp:177-178): throws.
**Example**
```python
BarChart(values=[3, 5, 2, 4], bar_names=["a", "b"])
```
**How it was checked** Read both sides.
**Fix** Replace the check by `bar_names.size() > values.size()` throwing only.

**Status**: fixed (only more names than values is an error)

### Integer.get_value() is not rounded (low)
**Manim** (numbers.py:341-342): `int(np.round(number))`.
**Ours** (registry.cpp:1958-1961): returns `attrs["number"]` as is.
**Example**
```python
i = Integer(2.7)
j.add_updater(lambda d: d.set_value(i.get_value() * 2))
```
**How it was checked** Read both sides.
**Fix** In `live_value` for `get_value`, round when `type_name == "Integer"` (numpy rounds half to even: use `std::nearbyint`).

**Status**: fixed (Integer get_value and increment_value round half to even)

### SampleSpace remainder tolerance 1e-8 instead of 1e-4 (low)
**Manim** (probability.py:34, 92-98): `EPSILON = 0.0001`.
**Ours** (graphing.cpp:244): `1e-8`.
**Example**
```python
f = SampleSpace(); f.divide_horizontally([0.33333, 0.33333, 0.33333])
```
**How it was checked** Read both sides.
**Fix** Use `1e-4`.

**Status**: fixed (1e-4)

### A small negative number loses its minus in Manim, not here (low)
**Manim** (numbers.py:209-213): the sign is dropped when `np.round(number, places) == 0`.
**Ours** (tex.cpp:309-318): dropped only when the formatted digits are all zero.
**Example**
```python
self.add(DecimalNumber(-0.005))
```
**How it was checked** Ran numpy here: `np.round(-0.005, 2)` is `-0.0` (the format gives `-0.01`), so Manim shows "0.01". The first reader's confidence was low; it is now confirmed.
**Fix** Decide the sign from `std::nearbyint(number * 10^places) == 0` (half to even) instead of the formatted digits.

**Status**: fixed (sign decided by nearbyint(number * 10^places) == 0)

## Uncertain
None.

## Refuted
None.

## Compared and equal
BarChart y_range / step default, y_length, x_length, bar size and placement, bar colours and gradient, bars behind the axes, bar-name labels in the normal case, y numbers, no tips by default. SampleSpace defaults, division geometry and colours, a list `p_list`. DecimalNumber string (commas, sign, rounding to zero in the common case, 0 places), digit layout, minus and comma shifts, ellipsis, unit, set_value keeping scale and left edge. Integer 0 places. Variable layout. ValueTracker value and `set_value` animation as a 1 s play.

## Not compared
The interpolation of `tracker.animate.set_value` over time, ChangeDecimalToValue, inherited Axes / NumberLine internals, `color_gradient` internals, the nesting of digits and unit, the `string_to_mob_map` cache quirks, nan/inf and negative `num_decimal_places`, all-negative or all-zero BarCharts, `ValueTracker.__bool__` and the non-in-place operators in expressions, `ValueTracker.interpolate` with a custom `path_func`, `to_python` of these classes, and pixel comparison with Manim (not installed).
