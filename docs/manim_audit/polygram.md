# polygram: mobject/geometry/polygram.py, shape_matchers.py, labeled.py, utils/polylabel.py

The second reader checked the 14 differences found by the first reader against the Manim 0.22.1 source and against our code (`src/core/geometry.cpp`, `src/core/tex.cpp`, `src/core/graphing.cpp`, `src/model/registry.cpp`, the importer). Where a picture or the importer output could settle a case, it was reproduced with `manimcpp import / info / frame`. Result: 14 confirmed, 0 uncertain, 0 refuted, and 1 difference added by the second reader (the importer does not split statements joined by `;`). Impact was corrected for none of them, except that finding 1 stays "high" because of the silent wrong picture for documented parameters of common classes. The Arc handle factor (`4/3*tan(d_theta/4)` in Manim, `d_theta/3` in `Arc`, geometry.cpp:50) is not repeated here; it is reported in `arc.md`.

## Confirmed

### RegularPolygon and Triangle ignore radius and start_angle, silently (high)
**Manim**: polygram.py:377-433 `RegularPolygram.__init__(num_vertices, *, density, radius=1, start_angle=None)`; `RegularPolygon.__init__(n, **kwargs)` (:461-462) and `Triangle.__init__(**kwargs)` (:591-592) forward `radius` / `start_angle` to it.
**Ours**: registry.cpp:452-454: `Triangle` has no parameters, `RegularPolygon` only `n`; the builder calls `RegularPolygon(p.i("n"))` although geometry.cpp:108 `RegularPolygon(n, radius, start_angle)` takes both. The importer puts them into `extra_kwargs` without a note.
**Example**
```python
p = RegularPolygon(n=6, start_angle=30*DEGREES, radius=2)
t = Triangle(radius=2, start_angle=0)
self.add(p, t)
```
**How it was checked**: reproduced. `manimcpp import` gives `"extra_kwargs": "start_angle=30*DEGREES"` and `"radius=2"`, no note (a1.py / a1.json). Read both sources.
**Fix**: registry.cpp: add `Pf("radius", 1.0, 0.01, 8)` and `Pa("start_angle", nullptr)` to `RegularPolygon` and `Triangle` (Triangle is `n = 3`), pass them to `RegularPolygon(n, radius, start_angle)` (geometry.cpp:108 already treats start_angle < -1e8 as "default by parity"; map a null value to that). `RegularPolygram` (geometry.cpp:994) already has the parameters, so copy its registration.

**Status**: fixed (`radius` and `start_angle` registered on RegularPolygon and Triangle; a null start_angle keeps the parity default)

### Label, LabeledLine, LabeledArrow, LabeledPolygram: a mobject label and label_config / box_config / frame_config are dropped (high)
**Manim**: labeled.py:63-115 `Label.__init__(label: str | MathTex | Text | Typst, label_config, box_config, frame_config)`; the three dicts are merged over the defaults (:93-95). `LabeledLine.__init__` (:159-185) passes them on; `LabeledPolygram` (:346-379) takes the same label.
**Ours**: registry.cpp:908-915 and :971-972 declare only a String `label`; tex.cpp:921-942 `Label(label, font_size)` always makes a `MathTex` with a fixed box and frame style.
**Example**
```python
label = Label(label=Text('Label Text'), box_config={"color": BLUE, "fill_opacity": 0.75})
line = LabeledLine(label='0.5', label_position=0.8, label_config={"font_size": 20}, start=LEFT+DOWN, end=RIGHT+UP)
self.add(label, line)
```
**How it was checked**: reproduced (b1.py): `extra_kwargs` holds `label=Text('Label Text')`, `label_config={"font_size": 20}`; the frame shows the default "x" label in a white frame at the centre, and "0.5" of the line at the full size 48 instead of 20.
**Fix**: add `label_config`, `box_config`, `frame_config` (raw dict parameters) and let `label` hold an object id (`Pm` or a string that is an object) in registry.cpp; in tex.cpp `Label` take the object when given, otherwise `MathTex(label, **label_config)`, and apply `box_config` / `frame_config` to the `BackgroundRectangle` / `SurroundingRectangle` (color, buff, fill_opacity, stroke_width). The importer then needs to read `label=Text(...)` through the usual constructor-in-call path.

**Status**: fixed (`label` can be a mobject, stored as "@id"; `label_config` / `box_config` / `frame_config` dicts; LabeledLine / LabeledArrow also take the Line / Arrow keywords buff, path_arc, tip_length, stroke_width...; the arrow colour still reaches only the node, not the tip)

### Rectangle / Square grid_xstep, grid_ystep and `.grid_lines` are not implemented (medium)
**Manim**: polygram.py:633-687: for `grid_xstep` / `grid_ystep`, `int(width / step) - 1` (resp. height) `Line`s with `color=color` in a nested `VGroup`, added to `self.grid_lines`, which is a submobject of the rectangle.
**Ours**: registry.cpp:445-448, geometry.cpp:127-140: no grid.
**Example**
```python
rect = Rectangle(width=4.0, height=2.0, grid_xstep=1.0, grid_ystep=0.5)
rect.grid_lines.set_stroke(width=1)
self.add(rect)
```
**How it was checked**: reproduced: `extra_kwargs` has `grid_xstep=1.0`, no note, no lines. Read both sources.
**Fix**: geometry.cpp `Rectangle(w, h, xstep, ystep)`: after stretching, add the lines starting at the second vertex (`v[1] = UL`) as in Manim, in two nested groups held by a group `grid_lines`; register `grid_xstep` / `grid_ystep` (nullable floats) on `Rectangle` and `Square`, and resolve `obj.grid_lines` in `object_part`.

**Status**: fixed (`grid_xstep` / `grid_ystep` on Rectangle and Square build the nested `grid_lines` group from the second vertex; `r.grid_lines.set_stroke(...)` is imported)

### Polygram.round_corners is not a native method (medium)
**Manim**: polygram.py:165-308 `Polygram.round_corners(radius=0.5, evenly_distribute_anchors=False, components_per_rounded_corner=2)`: per vertex an `ArcBetweenPoints` with the cut-off length clamped to half the shorter edge, negative radius concave, a list of radii cycled; `radius == 0` returns self (:227).
**Ours**: no `round_corners` anywhere in `src/`; the importer says ".round_corners() is not available in the editor".
**Example**
```python
sq = Square().round_corners(0.3)
self.add(sq)
```
**How it was checked**: reproduced (a2.py): `q = Square().round_corners(0.3)` is kept as Python and the `self.add(...)` that mentions `q` is kept with it, so nothing is drawn.
**Fix**: add the method to `native_methods()` in registry.cpp, built on one function `round_corners(VMobject&, radii, evenly, components)` in geometry.cpp that works on the vertex groups (`get_vertex_groups`: the anchors split where a group closes) and is also used by `RoundedRectangle` (see below).

**Status**: fixed (native method `round_corners(radius, evenly_distribute_anchors, components_per_rounded_corner)`, `mc::round_corners`; radius list, negative radius, clamp and the zip-strict error as in Manim)

### Cross: the second line runs the other way, so Create / Write draw it from the wrong end (medium)
**Manim**: shape_matchers.py:186-188: `Line(UP + LEFT, DOWN + RIGHT)` and `Line(UP + RIGHT, DOWN + LEFT)`: both strokes start at the top.
**Ours**: geometry.cpp:923: `a = Line({lo.x, hi.y}, {hi.x, lo.y})` (UL to DR, right) and `b = Line({lo.x, lo.y}, {hi.x, hi.y})` (DL to UR, reversed).
**Example**
```python
sq = Square()
cross = Cross(sq)
self.play(Create(cross))
```
**How it was checked**: read both sources (the end points are explicit on both sides); the finished cross is identical, only the direction of line two differs, which changes every drawing animation and point-matched Transform.
**Fix**: geometry.cpp:923: `b = Line({hi.x, hi.y, 0}, {lo.x, lo.y, 0})`.

**Status**: fixed (second line now runs from the upper right to the lower left)

### BackgroundRectangle: Create cuts the outline instead of fading the fill; set_style override missing (medium)
**Manim**: shape_matchers.py:130-150: `pointwise_become_partial(self, mobject, a, b)` only does `set_fill(opacity=b * original_fill_opacity)` and leaves the points; `set_style` forces stroke BLACK / width 0 / fill BLACK and takes only `fill_opacity`. `Create` / `Uncreate` / `ShowPassingFlash` / the outline phase of `Write` call `pointwise_become_partial(start, 0, alpha)`.
**Ours**: geometry.cpp:871-880 builds a plain `Rectangle`; animation.cpp (108, 138, 303) call `VMobject::pointwise_become_partial` (mobject.cpp:308) with no special case.
**Example**
```python
t = Text("Hello")
bg = BackgroundRectangle(t, color=WHITE, fill_opacity=0.5, buff=0.2)
self.add(t)
self.play(Create(bg))
```
**How it was checked**: reproduced (b3.py, frame at t = 1 of a 2 s linear Create): a triangular half of the rectangle is filled at full 0.5 opacity, Manim shows the whole rectangle at 0.25. Also affects the box inside every `Label`.
**Fix**: add a flag (e.g. `VMobject::partial_is_fade` with `original_fill_opacity`) set by `BackgroundRectangle`; `pointwise_become_partial` then sets `fill_opacity = b * original` and keeps the points. In `set_style` / `match_style` for such a mobject keep colours black and width 0.

**Status**: fixed (`pointwise_become_partial` of a BackgroundRectangle only fades the fill by `b * original_fill_opacity`; the `set_style` override is not ported)

### Polygram / LabeledPolygram vertex groups must be plain numbers (medium)
**Manim**: polygram.py:83-100 accepts any point-like values; the docstrings use `np.sqrt(3)`, `ORIGIN`, `LEFT + UP`.
**Ours**: registry.cpp:952-969: `vertex_groups` is a raw string list parsed with `json::parse`; anything else throws "Polygram: cannot read ... (use plain numbers)".
**Example**
```python
hexagram = Polygram(
    [[0, 2, 0], [-np.sqrt(3), -1, 0], [np.sqrt(3), -1, 0]],
    [[-np.sqrt(3), 1, 0], [0, -2, 0], [np.sqrt(3), 1, 0]],
)
```
**How it was checked**: reproduced (a2.py): import succeeds silently, `manimcpp info` prints `warning: h: Polygram: cannot read [[0, 2, 0], [-np.sqrt(3), -1, 0], ...] (use plain numbers)`; the object is missing.
**Fix**: in `read_groups`, when `json::parse` fails evaluate the text with `Lambda` / `array_value` (expr.h) as `Polygon`'s `p.points("vertices")` does; or register the groups as `PK::Python` items and evaluate each with the live-value machinery.

**Status**: fixed (vertex groups may be expressions: np.sqrt(3), LEFT + UP, ORIGIN, nested lists)

### SurroundingRectangle / BackgroundRectangle: several mobjects, buff=(x, y), corner_radius list and BackgroundRectangle(corner_radius=) are not supported (medium)
**Manim**: shape_matchers.py:50-80 `SurroundingRectangle(*mobjects, buff: float | tuple[float, float], corner_radius)` surrounds `Group(*mobjects)` with `buff_x` / `buff_y`; `BackgroundRectangle` forwards `**kwargs` (:108-129) including `corner_radius`.
**Ours**: registry.cpp:617-626: one `Pm("mobject")`, scalar `Pf("buff")`, `corner_radius` only on `SurroundingRectangle`.
**Example**
```python
sq = Square().shift(LEFT*4)
c = Circle().shift(RIGHT*3)
r2 = SurroundingRectangle(sq, c, buff=(0.5, 0.2))
```
**How it was checked**: reproduced (a2.py): kept as Python with "cannot read c for buff"; the `self.add` that mentions it is lost. `BackgroundRectangle(..., corner_radius=0.2)` goes into `extra_kwargs`.
**Fix**: make `mobject` variadic (`MobjectList`, positional) and `buff` a float or pair; build the box from the family bounding box of the group; add `corner_radius` to `BackgroundRectangle` and pass it to `RoundedRectangle`.

**Status**: fixed (`mobjects` is variadic, `buff` is a number or (x, y), `BackgroundRectangle(corner_radius=)`; older projects with a single `mobject` are migrated on load)

### Polygon(*sq.get_vertices()) is not imported; Square.side_length cannot be read or set (medium)
**Manim**: polygram.py:102-121 `get_vertices`; :716-722 `Square.side_length` property (norm of the first two vertices) and setter (`scale(value / side_length)`).
**Ours**: `get_vertices` only as a live value / indexed item (registry.cpp:1933, :2091); `side_length` is not a live value.
**Example**
```python
sq = Square()
s2 = Square(side_length=sq.side_length / 2, color=RED)
tri = Polygon(*sq.get_vertices(), color=BLUE).scale(0.5)
sq.side_length = 3
```
**How it was checked**: reproduced (a2.py, c1.py): `Polygon(*sq.get_vertices(), ...)` makes no object and the `self.add` is kept as Python; `warning: s2: cannot evaluate sq.side_length / 2`; `sq.side_length = 3` imports as `set(side_length=3)` with the note "set has no parameter 'side_length'".
**Fix**: in `live_value` (registry.cpp) answer `side_length` as the distance between the first two anchors of the object; handle `Name.side_length = x` in the importer as `scale(x / side_length)`; let a starred `get_vertices()` argument expand to the points (the loop unroller already knows `*list`).

**Status**: fixed (`sq.side_length = v` imports as `scale(v / sq.side_length)`, `Polygon(*sq.get_vertices())` is a live starred item)

### LabeledLine / LabeledArrow drop the Line / Arrow keywords and color does not reach the arrow tip (medium)
**Manim**: labeled.py:159-169, :188-227: `LabeledLine.__init__(..., *args, **kwargs)` calls `Line` / (via the MRO of `LabeledArrow`) `Arrow.__init__` with them, so `buff`, `stroke_width`, tip options and `color` apply to the line and the tip.
**Ours**: registry.cpp:910-915 takes only `label`, `label_position`, `start`, `end`; the node is a style container (registry.cpp:405), colour only on the node.
**Example**
```python
a = LabeledArrow("0.5", start=LEFT*3, end=RIGHT*3, color=RED, buff=0)
```
**How it was checked**: reproduced (b1.py): `extra_kwargs: buff=0`; frame: red shaft, white tip, shaft starts at the 0.25 buff.
**Fix**: add the `Line` / `Arrow` parameters (`buff`, `path_arc`, `stroke_width`, `tip_length`, `max_tip_length_to_length_ratio`...) to the registration, reuse the `Line` / `Arrow` builders inside `LabeledLine`, and apply `color` to the tip as `Arrow` does.

**Status**: fixed (the Line / Arrow keywords are read; `color` / `fill_color` / `stroke_color` also reach the arrow tip of a LabeledArrow)

### RoundedRectangle: 12 curves instead of 8; negative and list corner_radius are wrong (low)
**Manim**: polygram.py:749-752 `round_corners(corner_radius)`; each corner is `ArcBetweenPoints(num_components=2)`, i.e. one cubic (arc.py:396 `d_theta = angle / (num_components - 1)`); corner, edge, corner, edge = 8 curves; negative radius concave (`angle *= sign(radius)`, :252); a list is cycled; radius 0 returns the plain rectangle (:227).
**Ours**: geometry.cpp:142-159 `Arc(r, a, PI / 2, 3, c)` (3 anchors = 2 curves per corner, 12 curves in all); `r = min(r, w/2, h/2)` with no sign handling; registry.cpp:449-451 `corner_radius` is a float.
**Example**
```python
rn = RoundedRectangle(corner_radius=-0.3, width=2, height=1)
self.play(Create(RoundedRectangle(corner_radius=1.0, width=6, height=4)), rate_func=linear)
```
**How it was checked**: read both sources; rendered (b3.py): `corner_radius=-0.3` draws edges overshooting the corners with outward arcs instead of inward quarter arcs. The curve counts follow from the source on both sides.
**Fix**: replace the body by `Rectangle(w, h)` followed by the shared `round_corners` function (see round_corners above), `radius == 0` returning early, `corner_radius` a float list.

**Status**: fixed (`RoundedRectangle` is `Rectangle` followed by `round_corners(corner_radius)`: 8 curves, negative radius concave, 0 the plain rectangle, clamp to half the shorter side; SurroundingRectangle / BackgroundRectangle use it for any non-zero radius; a list of radii is not a parameter of the class)

### Star: start_angle=None and an invalid density behave differently (low)
**Manim**: polygram.py:523-556: `start_angle=None` goes to `regular_vertices`, which uses 0 for even n and TAU/4 for odd n (space_ops.py:506-507); `density <= 0 or density >= n / 2` with no `inner_radius` raises `ValueError("Incompatible density ...")`.
**Ours**: registry.cpp:455-460 reads `start_angle` with default TAU/4, no check.
**Example**
```python
st = Star(6, start_angle=None)
```
**How it was checked**: reproduced (b3.py): vertex on top where Manim has it on the right. Read the density check in Manim's source; ours has none (geometry.cpp:161-174).
**Fix**: registry.cpp: a null `start_angle` should give `(n % 2) * TAU/4`; geometry.cpp `Star`: throw when `r < 0` and `density <= 0 || density >= n / 2.0` (the evaluation shows Manim's message as a warning).

**Status**: fixed in part (the density check raises as in Manim; a missing `start_angle` is still TAU/4 and an explicit `start_angle=None` cannot be told from it in the project, so it also gives TAU/4)

### BackgroundRectangle default colour is BLACK instead of config.background_color (low)
**Manim**: shape_matchers.py:118-119 `if color is None: color = config.background_color`.
**Ours**: geometry.cpp:877 `C("BLACK")`; tex.cpp:923 for the box of `Label`. The importer also ignores `config.background_color = WHITE` (c1.py: imported project keeps `"background": "#000000"`, no note).
**Example**
```python
config.background_color = WHITE
bg = BackgroundRectangle(Text("Hello", color=BLACK), fill_opacity=1, buff=0.2)
```
**How it was checked**: read both sources; the importer output was reproduced (c1.py). `self.camera.background_color` does not change `config`, so only the module-level form differs.
**Fix**: python_import.cpp: read `config.background_color = X` into the project's background (as `self.camera.background_color`); `BackgroundRectangle` / `Label` take the project's background as default colour (pass it through `BuildCtx`).

**Status**: fixed (the default fill is the project background, which `config.background_color = X` sets; Label boxes follow)

### LabeledPolygram.pole / .radius cannot be read (low)
**Manim**: labeled.py:373-375 `self.pole, self.radius = np.pad(cell.c, (0, 1)), cell.d`; the docstring example uses `Circle(radius=polygram.radius).move_to(polygram.pole)`.
**Ours**: graphing.cpp:680-697 `polylabel` computes the radius (`*radius = best.d`) but `LabeledPolygram` does not store it; there is no `pole` anywhere in `src/` outside the header comment.
**Example**
```python
polygram = LabeledPolygram(ring1, ring2, label='x', precision=0.01)
circle = Circle(radius=polygram.radius, color=WHITE).move_to(polygram.pole)
```
**How it was checked**: read both sources (graphing.cpp:693-696 drops the radius); the first reader's frame shows a radius-1 circle at the origin.
**Fix**: store both in `attrs` (`@pole_x`...) or as live values `pole` / `radius` computed by `live_value` for type `LabeledPolygram`.

**Status**: fixed (`pole` and `radius` are live values of a LabeledPolygram)

### Cutout does not reverse the cut-out mobjects themselves (low)
**Manim**: polygram.py:798-799 `mobject.force_direction(sub_direction).points`; `force_direction` (vectorized_mobject.py:2161-2176) calls `reverse_direction()` on the mobject itself.
**Ours**: geometry.cpp:1054-1058 reverses a copy of the points.
**Example**
```python
s1 = Square().scale(2.5); s2 = Square().scale(0.5)
c = Cutout(s1, s2, fill_opacity=1)
self.play(Create(s2))
```
**How it was checked**: read both sources. The effect is only on later animations of the hole (Create, MoveAlongPath, Transform point matching); the Cutout itself is identical.
**Fix**: in the registry builder, after `Cutout`, apply the same reversal to the hole objects of the scene (`ctx.lookup`), since `evaluate` rebuilds them from parameters; low priority.

**Status**: fixed (the hole mobjects are reversed in place, as `force_direction` does)

### Statements joined by ";" on one line are kept as Python (added by the second reader, low)
**Manim / Python**: `sq = Square(); r = SurroundingRectangle(sq)` is two statements.
**Ours**: the importer reads the line as one statement: `kept as Python: sq = Square(); r = SurroundingRectangle(sq)   (cannot read ; r = SurroundingRectangle(sq))`, and every `self.add` that mentions them is lost.
**Example**
```python
sq = Square(); r = SurroundingRectangle(sq)
self.add(sq, r)
```
**How it was checked**: reproduced (a1.py): "no object named 'sq'" and the `self.add` is kept as Python. Not specific to this part; found while testing it.
**Fix**: python_import.cpp: split a logical line at top-level `;` (outside brackets and strings) before the statement reader.

**Status**: fixed (a logical line is split at top-level `;` before the statement reader; checked in tests)

## Uncertain

None.

## Refuted

None.

## Compared and equal
- Polygon: closing, BLUE default, straight-line handles.
- Polygram point construction, including a ring whose last vertex repeats the first.
- RegularPolygram: gcd reduction, default start angle by parity, offset of the further polygons, vertex hopping.
- RegularPolygon default start angle (`(n % 2) * 90 degrees`).
- Star: inner-radius formula and the interleaving of outer / inner vertices (default start angle TAU/4 as in Manim's signature).
- Rectangle / Square: vertex order UR, UL, DL, DR, stretch order, WHITE default.
- RoundedRectangle: start point, corner order, direction and radius clamp for positive radii.
- SurroundingRectangle: size, centre, default colour (the registry default is PURE_YELLOW as in Manim), scalar `corner_radius`.
- BackgroundRectangle defaults (stroke 0, stroke opacity 0, fill 0.75, buff 0).
- Cross: size and position from the mobject, `scale_factor`, stroke 6 RED; `color=` does not recolour it.
- Underline: Manim's `Line(LEFT, RIGHT, buff)`, `match_width`, `next_to(DOWN)` give the same line as ours (full width, `buff` below).
- Label defaults (MathTex 48 white, box buff 0.05 fill 1 stroke 0.5, frame WHITE 0.5 buff 0.05) and member order box / label / frame.
- LabeledLine label position, including arrow ends.
- Cutout direction logic (shoelace over the start anchors).
- polylabel: ring closing, area / centroid, signed distance, initial grid order, initial guess, subdivision rule, precision.
- `get_vertices()[i]` as a live value; LabeledPolygram label in the left lobe of the docstring example.

## Not compared
- ConvexHull vertex order and start: Manim's QuickHull iterates hash-ordered sets, so the start vertex and direction vary per process; ours is deterministic CCW from the leftmost point. `tolerance` is ignored and Manim's ValueError for fewer than 3 or collinear points is not reproduced.
- polylabel tie-breaking between equal cells (Python `heapq` against `std::push_heap`) for symmetric polygons: not verified; no numeric comparison against Manim's code was possible (Manim is not installed).
- Underline and Cross position use the all-points box where Manim uses anchor-based critical points: sub-pixel for glyphs, not measured.
- `round_corners` internals (`evenly_distribute_anchors`, `components_per_rounded_corner`): the method does not exist natively.
- `get_vertex_groups`: no native use.
- Write / DrawBorderThenFill on a BackgroundRectangle (`match_style` to the `set_style` override): reasoned from the source only.
- The arc handle factor (`4/3*tan(d_theta/4)` against `d_theta/3`): belongs to `arc.md`.
- Rendering of the Cross direction (b2.py) was not looked at; the finding rests on the end points in both sources.
