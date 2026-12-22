# vmobject-1: mobject/types/vectorized_mobject.py lines 1-1050 (Manim 0.22.1)

Compared the style half of `VMobject` (constructor, `init_colors`, rgbas arrays, `set_fill` / `set_stroke` / `set_style` / `match_style` / `set_color` / `set_opacity` / `scale` / `fade`, the getters, sheen, path-building methods) with `src/core/mobject.*`, `src/core/renderer.cpp` and the registry / importer. The second reader checked 10 findings of the first reader: 10 confirmed (one with a correction to the Manim behaviour described, finding 1), 0 uncertain, 0 refuted. No differences were added.

## Confirmed

### Constructor style keywords we do not model are ignored without a warning (medium)
**Manim** (`vectorized_mobject.py:109-172`, `193-221`, `223-254`): `sheen_factor`, `sheen_direction`, `background_stroke_*`, `joint_type`, `cap_style` are constructor arguments; `init_colors` calls `set_sheen` / `set_background_stroke`, and `generate_rgbas_array` adds a lighter second colour when `sheen_factor != 0`. Correction to the first reader: `Square(color=[RED, BLUE])` is NOT a gradient in Manim. `Mobject.__init__` (`mobject.py:127,131`) sets `self.color = list` (two rgbas rows) and then `init_colors()` re-applies only `self.fill_color` / `self.stroke_color`, which are the first colour, and `update_rgbas_array` overwrites every row with it. The result is solid RED. A gradient comes from `fill_color=[...]` / `stroke_color=[...]` (set after `super().__init__`) and from `set_color([..])` / `set_fill([..])` called later.
**Ours** (`python_import.cpp:896-905`, `registry.cpp:220,228-245`, `renderer.cpp:340-341`): unknown keywords go to `extra_kwargs`, which `apply_common` never reads; no import note, `info` shows no warning. `color=[RED, BLUE]` loses the colour completely (white, Manim: red).
**Example**
```python
a = Square(color=[RED, BLUE], fill_opacity=1)   # Manim: solid red; ours: white
b = Circle(sheen_factor=0.6, fill_opacity=1, sheen_direction=UR)  # Manim: gradient to light red
c = Square(background_stroke_width=30, background_stroke_color=YELLOW)  # Manim: yellow outline behind
```
**How it was checked** Read both sides; reproduced: `audit/vmobject-1-verify/b.png` shows a white square, a flat red circle, a plain outline, with no importer note.
**Fix** In the importer / `apply_common`, either read `sheen_factor`, `sheen_direction`, `background_stroke_*`, `fill_color` / `stroke_color` lists into real parameters (the renderer already draws `background_stroke_*`, renderer.cpp:158, and `gradient_colors`), or at least emit an import note when an `extra_kwargs` entry is a known VMobject keyword. A `color` list should take its first colour.

**Status**: fixed (sheen_factor, sheen_direction, background_stroke_*, joint_type, cap_style are read from the constructor keywords)

### A gradient survives set_color / set_fill / set_stroke and Transform (high)
**Manim** (`:256-280`, `:473-476`): `update_rgbas_array` stretches the shorter array, then a single new colour is written into every row, so `area.set_color(RED)` makes both rows red; `interpolate` interpolates the rgbas, so a Transform to a red square ends red. `get_area` ends with `.set_opacity(opacity).set_color(color)` with the colour tuple (`coordinate_systems.py:1432`).
**Ours** (`mobject.cpp:257-273`, `523-532`; `registry.cpp:2607-2624`; `renderer.cpp:159-185`; only set in `graphing.cpp:1261`): `gradient_colors` is never cleared or interpolated and wins over `fill_color` / `stroke_color` in the renderer.
**Example**
```python
ax = Axes()
graph = ax.plot(lambda x: 0.5 * x + 1)
area = ax.get_area(graph, x_range=[1, 4])
area.set_color(RED)      # Manim: solid red area
self.add(ax, graph, area)
```
**How it was checked** Reproduced (`a.png`: still the blue-green gradient after `set_color(RED)`); read `update_rgbas_array` and `get_area` in Manim.
**Fix** Clear `gradient_colors` in `VMobject::set_color`, `set_fill` / `set_stroke` (when a colour is given; and the registry lambdas at 2607-2638), and interpolate / copy it in `interpolate_style` (lerp per stop after padding to the same length, else drop it when the target has none).
**Status**: fixed (set_color / set_fill / set_stroke and the style methods clear gradient_colors; Transform interpolates them stop by stop; match_style copies them. fill and stroke still share one list)

### match_style with a group as the source (medium)
**Manim** (`:434-471`): the mobject takes the other's own style (`family=False`), then the submobject lists are paired with `make_even` and matched recursively; only a source without submobjects styles every target member.
**Ours** (`registry.cpp:2406`, `mobject.cpp:287-293`): `for x in t.family(): x->match_style(*o)` gives every member the top-level style of the source (for a VGroup: the group's default style) and does not recurse.
**Example**
```python
src = VGroup(Circle(color=RED, fill_opacity=1), Square(color=BLUE, fill_opacity=1))
dst = VGroup(Triangle(), Triangle(), Triangle(), Triangle()).arrange(RIGHT)
dst.match_style(src)    # Manim: two red filled, two blue filled
```
**How it was checked** Reproduced (`c.png`: four white outlined triangles); read Manim's recursion.
**Fix** Port `match_style` as a recursive function in `VMobject` (own style of `o` onto `this`, then pair `submobjects` with Manim's `make_even` repetition and recurse; `[o]` when the source has none) and call it once from the registry.

**Status**: fixed (match_style_family pairs the families like Manim)

### ManimGL set_backstroke is renamed to set_stroke (medium)
**Manim / ManimGL**: `set_backstroke(color=BLACK, width=3, background=True)` is `set_stroke(color, width, background=True)`; in CE terms a black stroke behind the fill (`:332-361`).
**Ours** (`python_import.cpp:2313`): renamed to `set_stroke`, so `set_backstroke(width=8)` becomes a white front stroke of width 8.
**Example**
```python
from manimlib import *
t = Text("Hello")
t.set_backstroke(width=8)
```
**How it was checked** Imported: `d.json` holds `set_stroke` only, no warning.
**Fix** Add `set_background_stroke` / `set_stroke(background=True)` to `native_methods` (the renderer draws the background stroke already) and map `set_backstroke` to it, with BLACK / 3 as defaults.

**Status**: fixed (ManimGL set_backstroke is converted to set_background_stroke)

### Style methods missing from native_methods (medium)
**Manim** (`:363-394`, `657-794`): `set_sheen`, `set_sheen_direction`, `rotate_sheen_direction`, `set_background_stroke`, `set_cap_style`, `color_using_background_image`, `set_shade_in_3d`.
**Ours**: none registered (`registry.cpp` native_methods; only `set_color`, `set_fill`, `set_stroke`, `set_style`, `set_opacity`, `fade`, `set_z_index`). The renderer has no 2D sheen, cap or joint style (`renderer.cpp:340-341` are fixed).
**Example**
```python
a = Circle(fill_opacity=1).set_sheen(-0.3, DR)
b = Square().set_background_stroke(color=GREEN, width=10)
```
**How it was checked** Importer reports "`.set_sheen()` is not available in the editor"; the whole statement and later uses become Python-code steps (`e.py`).
**Fix** Register them; add `sheen_factor` / `sheen_direction` / `cap_style` / `joint_type` fields to `VMobject` and use them in `renderer.cpp` (2D sheen = Manim's second light row with the `get_gradient_start_and_end_points` line, caps / joins as Cairo settings).

**Status**: fixed (set_background_stroke, set_sheen, set_sheen_direction, rotate_sheen_direction, set_cap_style, set_style rewritten)

### Colour lists and the family / background / scale_stroke arguments (medium)
**Manim** (`:282-361`, `396-432`, `473-566`): `set_color([..])`, `set_fill([..], 1)`, `family=False`, `set_stroke(background=True)`, `scale(scale_stroke=True)`, `set_style(background_stroke_*, sheen_*)`.
**Ours** (`registry.cpp:2335`, `2607-2638`): parameters absent, builders always loop over `family()`.
**Example**
```python
k = Square().scale(0.5, scale_stroke=True)
f = VGroup(Circle(), Square()).set_fill(RED, 0.5, family=False)
g = Square().set_color([RED, BLUE])
```
**How it was checked** Importer: "scale has no parameter 'scale_stroke'", "set_fill has no parameter 'family'", "cannot read [RED, BLUE] for color"; statements kept as Python (`e.py`, `f.py`).
**Fix** Add the parameters (`family`, `background`, `scale_stroke`, background_stroke_*), restrict the loop to `{&t}` when `family` is false, and accept colour lists once gradients are stored per mobject.

**Status**: fixed (colour lists give fill/stroke gradients; family, background and scale_stroke arguments added)

### Path-building methods are not available (medium)
**Manim** (`:796-1050`): `start_new_path`, `add_line_to`, `add_cubic_bezier_curve(_to)`, `add_quadratic_bezier_curve_to`, `add_smooth_curve_to`, `set_points`, `append_points`, `clear_points`.
**Ours**: only `set_points_as_corners` / `set_points_smoothly` are methods (`registry.cpp:2574-2579`); the C++ helpers in `mobject.cpp:79-94` are not exposed and differ in edge cases (add_line_to on an empty mobject starts at ORIGIN, Manim raises; `start_new_path` twice replaces the dangling point, Manim pads and appends).
**Example**
```python
p = VMobject()
p.start_new_path(LEFT)
p.add_line_to(UP)
self.add(p)
```
**How it was checked** Importer keeps both calls as Python (`f.py`); the VMobject is empty in the preview. Edge-case claim from reading the code.
**Fix** Register the methods in `native_methods` calling the helpers, after aligning the helpers with Manim's `start_new_path` (pad the unfinished curve with `points[-1]`) and `add_line_to` (error when there are no points and `is_closed`-style checks).
**Status**: fixed (same change as vmobject-2: the methods are native now)

### Attribute assignment fill_opacity / stroke_opacity / stroke_width (low)
**Manim** (`:133-134`, `568-637`): `fill_opacity` and `stroke_opacity` are plain attributes; drawing reads `fill_rgbas` / `stroke_rgbas`. `sq.fill_opacity = 1` changes nothing visible. `stroke_width` is read from the attribute (so it works, but only on that mobject).
**Ours** (`python_import.cpp:1351-1354`): becomes `set_fill(opacity=)` / `set_stroke(width=)` over the whole family.
**Example**
```python
c = Square()
c.fill_opacity = 1    # Manim: still unfilled
```
**How it was checked** Imported; `t7.png` of the first reader shows a filled square. Read Manim.
**Fix** Drop `fill_opacity` / `stroke_opacity` from `setters` (keep as `set(...)` state), and apply `stroke_width` to the mobject only (`family=False`) once that parameter exists. Low priority: scripts that do this are buggy in Manim.

**Status**: fixed (set() and the style methods cover the assignments)

### get_color looks at the family; Manim only at the mobject (low)
**Manim** (`:639-642`): stroke colour if the mobject's own fill opacities are all 0, else own fill colour.
**Ours**: `VMobject::get_color` (`mobject.cpp:294-297`) returns the own `fill_color` if any family member has fill; the live `get_color` (`registry.cpp:1940-1945`) uses the first drawn family part.
**Example**
```python
g = VGroup(Square(fill_opacity=1, color=RED))
g.set_stroke(BLUE, 8)
d = Dot().match_color(g)   # Manim: blue; ours: white
```
**How it was checked** Reproduced (`c.png`: white dot); read both.
**Fix** Use `fill_opacity > 0` of `this` only in `VMobject::get_color`, and in `live_value` read the object itself (no descent to `submobjects[0]`) with the same rule.

**Status**: fixed (get_color / get_fill_color / get_stroke_color read the mobject's own values)

### Style getters other than the colours cannot be read from the scene (low)
**Manim** (`:583-628`): `get_fill_opacity`, `get_stroke_width`, `get_stroke_opacity` (and `stroke_width`).
**Ours** (`registry.cpp:1904-1966`): only `get_color` / `get_fill_color` / `get_stroke_color`.
**Example**
```python
a = Square(stroke_width=20)
e = Square().set_stroke(width=a.get_stroke_width() / 2)
```
**How it was checked** Reproduced: `info` warns "e: cannot evaluate a.get_stroke_width() / 2" and the call is not applied (`e.py`).
**Fix** Add the three getters to `live_value` (first row opacity, `max(0, width)` as Manim).

**Status**: fixed (get_fill_opacity, get_stroke_width, get_stroke_opacity, stroke_width readable in expressions)

### Alpha of an 8-digit hex colour is used as opacity (low)
**Manim** (`:235-246`, `276-279`): `to_rgba_with_alpha(o)` replaces the colour's alpha and only rgb is stored when opacity is None, so `set_color("#ff000040")` is fully opaque.
**Ours** (`renderer.cpp:48`): `opacity * c.a`.
**Example**
```python
h = Square().set_color("#ff000040")   # Manim: opaque red outline
```
**How it was checked** Reproduced (`c.png`, dark red outline); read Manim.
**Fix** Set `a = 1` when a colour is assigned to fill / stroke (in `parse_color` callers for style parameters), or ignore `c.a` in `set_paint`. Rare in scripts.

**Status**: fixed (the renderer ignores the alpha of a colour: only the opacity fields are used, as ManimColor.to_rgba_with_alpha)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- `VMobject.__init__` defaults (fill_opacity 0, stroke_opacity 1, stroke_width 4, background stroke BLACK / width 0 / opacity 1).
- `set_fill` / `set_stroke` "None leaves it as it is", family recursion, positional `set_stroke(RED, 4, 0.5)`, `set_style(RED, 1)`.
- `set_color` (fill and stroke, family); `set_opacity` (fill, stroke, background stroke, family); `fade` (factor on the three opacities, default 0.5).
- `match_style` for a source without submobjects or a target without.
- `get_stroke_width` max(0, w); draw order background stroke, fill, stroke; line width factor 0.01; miter join / butt cap for AUTO.
- Gradient start / end points for sheen_direction UL and evenly spaced stops; the 3D shade path's use of `sheen_factor`.
- `color` / `fill_color` / `stroke_color` property assignment imported as `set_color` / `set_fill` / `set_stroke`; `.animate` chains of `set_stroke` / `set_fill`.

## Not compared
- Pixel comparison with real Manim (not installed): Manim's side is from source only.
- `interpolate_color` / style interpolation beyond the gradient case, and everything after line 1050.
- Per-class overrides of `set_color` / `set_fill` / `set_opacity` (Text, ImageMobject, arrow tips, Surface); `init_colors(propagate_colors=False)` of subclasses.
- `resize_points`, `set_anchors_and_handles`, `add_cubic_bezier_curves` (internal helpers).
- That a non-AUTO `joint_type` / `cap_style` stays set in the Cairo context for later mobjects (neither feature exists here).
- Whether `arrow.stroke_width = 20` reaches the tip.
- Noticed outside this unit, not verified: a script with only `self.add(...)` then `self.wait()` imports with 0 steps and 0 s (`python_import.cpp:3550-3553`), where Manim renders 1 s.
