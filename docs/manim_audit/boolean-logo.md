# boolean-logo: mobject/geometry/boolean_ops.py, mobject/frame.py, mobject/logo.py

Second reader's report. The first reader listed 8 differences; this pass re-read Manim 0.22.1 and our code and re-ran the program (temporary files in the scratchpad `audit/boolean-logo-verify/`). Result: 8 confirmed, 0 uncertain, 0 refuted, plus 1 difference added by the second reader (9 in total). Skia path-ops behaviour (coincident edges, winding fix) is taken from knowledge of skia-pathops, not from its source; our side was reproduced with `manimcpp import` / `frame`.

## Confirmed

### banner.create() is kept as a Python-code step (high)
**Manim** (logo.py:206-224): `create(run_time=2)` returns `AnimationGroup(SpiralIn(shapes, run_time), FadeIn(M, run_time/2), lag_ratio=0.1)`; the class docstring uses `self.play(banner.create())`.
**Ours** (python_import.cpp:3127-3129, registry.cpp:3026-3043): only `expand` is registered with `mobject_method`; `banner.create` falls to "is not a Manim animation class". `BannerCreate` exists (animation.cpp:837) but is only reached through `Create(banner)`.
**Example**
```python
banner = ManimBanner()
self.play(banner.create())
self.play(banner.expand())
```
**How it was checked** `manimcpp import` prints `kept as Python: self.play(banner.create())`; `info` shows step 1 as a code step with 0 s and a total of 1.50 s (Manim: 3.5 s). The banner is absent until expand starts.
**Fix** Register a `create` animation (`mobject_method = "create"`, parameter `run_time` default 2) next to `expand` in registry.cpp, building `BannerCreate(m, run_time)`. Or let the importer map `X.create(...)` to `Create(X, run_time=...)` for ManimBanner objects.

**Status**: fixed (`banner.create(run_time=2)` is a native animation, `create` with mobject_method)

### Union / Intersection / Exclusion with coincident or collinear edges (high)
**Manim** (boolean_ops.py:181-190, 262-283, 315-323): Skia path ops resolve coincident segments: two squares of side 2 offset by 1 give one 3x2 rectangle; `Intersection(sq, sq.copy())` is the square; `Exclusion(sq, sq.copy())` is empty.
**Ours** (graphing.cpp:873-881 `if (budget < 0) continue`, 904-913 midpoint tests on a shared edge): overlapping curves produce no cuts, and the keep test is undefined on an edge shared with the other shape.
**Example**
```python
s1 = Square(side_length=2).shift(LEFT*3+UP*2)
s2 = Square(side_length=2).shift(LEFT*2+UP*2)
u = Union(s1, s2, color=YELLOW, fill_opacity=0.5)
```
**How it was checked** Rendered `frame`: the union has a black diagonal parallelogram cut through the fill and the bottom edge missing; `Intersection` of two identical squares is only a two-sided outline with no fill.
**Fix** In `boolean_curves`, detect overlapping curve pairs (same endpoints / collinear lines) and merge or drop them before the cut step, or snap shared edges: a piece lying on the other outline is kept once for union, kept for intersection, dropped for difference/exclusion, depending on whether the two outlines have the same direction.

**Status**: fixed (overlapping edges are cut at the other edge's ends; a piece on the other outline is kept or dropped by the side of the two interiors; checks in tests/test_core.cpp)

### Difference with a clip that runs the other way round (medium)
**Manim** (boolean_ops.py:220-228): `pathops.difference(..., fix_winding=True)` re-winds the result, so the hole shows whatever the input directions.
**Ours** (graphing.cpp:908-913): clip pieces inside A are always reversed; closed_curves does not normalise orientation; the renderer fills non-zero.
**Example**
```python
a = Square(side_length=3)
hole = Polygon([-0.5,-0.5,0],[-0.5,0.5,0],[0.5,0.5,0],[0.5,-0.5,0])  # clockwise
self.add(Difference(a, hole, color=GREEN, fill_opacity=1))
```
**How it was checked** Rendered: a solid green square, no hole.
**Fix** Compute the signed area of each input loop in `closed_curves` and reverse clockwise ones first (or reverse the clip only when its orientation equals A's). Also normalise the output loops (outer CCW, holes CW) as fix_winding does.

**Status**: fixed (every operand loop is turned to Skia's fix_winding orientation first: outer loops counter-clockwise, holes clockwise)

### Boolean operations use the whole family of an operand (low)
**Manim** (boolean_ops.py:63-110): only `vmobject.points` is read; a VGroup, Text or MathTex gives an empty path.
**Ours** (graphing.cpp:808 `family_with_points()`): every member's outline is thrown together.
**Example**
```python
g = VGroup(Circle(), Square().shift(RIGHT))
w = Union(g, Triangle(), color=BLUE, fill_opacity=1)
```
**How it was checked** Rendered: a blob of circle and square (plus the triangle) instead of the triangle alone.
**Fix** In `closed_curves` use only the mobject's own `subpaths()`, not its family. (Behaviour users probably do not want, but it is what Manim does.)

**Status**: fixed (only the mobject's own points are read; a VGroup, Text or MathTex is an empty path; one non-finite point empties the path)

### ScreenRectangle.aspect_ratio property (low)
**Manim** (frame.py:24-35): getter `width/height`; setter `stretch_to_fit_width(value * height)`.
**Ours** (registry.cpp:691-692): constructor parameter only.
**Example**
```python
r = ScreenRectangle(aspect_ratio=2, height=2)
r.aspect_ratio = 1
```
**How it was checked** Importer: `line 17: set has no parameter 'aspect_ratio'`; the rectangle stays 2:1.
**Fix** Handle `aspect_ratio` assignment in the importer's attribute-set path as `stretch_to_fit_width(value * obj.height)`, and add it to live values (`width / height`).

**Status**: fixed (`r.aspect_ratio = v` imports as `stretch_to_fit_width(v * r.height)`, `r.aspect_ratio` is a live value width / height)

### FullScreenRectangle ignores aspect_ratio and other kwargs (low)
**Manim** (frame.py:38-41): kwargs go to `ScreenRectangle`, then `self.height = frame_height` (uniform scale).
**Ours** (registry.cpp:693, geometry.cpp:1070-1075): no parameters, always 16:9 scaled by 2.
**Example**
```python
self.add(FullScreenRectangle(aspect_ratio=1, color=GREEN))
```
**How it was checked** Code reading on both sides; the registry entry has an empty parameter list.
**Fix** Add `aspect_ratio` (default 16/9) and `height`-derived scale: `ScreenRectangle(aspect_ratio, 4)` then `scale(8 / 4)`; let `height` default 4 as well.

**Status**: fixed (`aspect_ratio` and `height` are parameters; the result is scaled to config.frame_height)

### The letters "anim" take the M's current colour (low)
**Manim** (logo.py:152, 180): the letters are coloured with `self.font_color` at construction; `anim` is not a submobject before `expand()`, so `banner.set_color(RED)` does not touch it.
**Ours** (graphing.cpp:1005): `f->fill_color = M.fill_color` at expand time.
**Example**
```python
banner = ManimBanner()
banner.set_color(RED)
self.add(banner)
self.play(banner.expand())
```
**How it was checked** Rendered at t=1.6: the letters "anim" are red; in Manim they are #ece6e2.
**Fix** Store the font colour on the banner (e.g. `attrs`) or recompute it from `dark_theme`, and use it in `ManimBannerAnim` instead of the M's fill colour.

**Status**: fixed (the font colour is kept by the banner: `dark_theme`)

### Create(banner) on an expanded banner is a plain Create (low)
**Manim** (logo.py:206-224): the override applies to every ManimBanner.
**Ours** (registry.cpp:3026): requires `submobjects.size() == 2`; after expand there are 3, so the generic Create runs.
**Example**
```python
self.play(banner.expand())
self.play(FadeOut(banner))
self.play(Create(banner))
```
**How it was checked** `info`: the Create step lasts 1.00 s (Manim: 2 s, spiral-in of the shapes with the M fading in).
**Fix** Test `type_name == "ManimBanner"` only, and have `BannerCreate` find the shapes and M by position (`submobjects[0]`, last) or tag them.

**Status**: fixed (the override applies whenever the banner has its shapes and the M)

### Two statements on one line separated by ";" (low)
**Manim**: ordinary Python.
**Ours** (python_import.cpp, message "cannot read ; s2 = ..."): the whole line is kept as Python and the objects are unknown afterwards.
**Example**
```python
s1 = Square(); s2 = Square()
```
**How it was checked** Import of `s1 = Square(side_length=2); s2 = Square(...)`: `kept as Python`, then the following `self.add(Union(s1, s2, ...))` is also kept ("objects the editor does not know").
**Fix** Split a line on top-level `;` (outside strings and brackets) before statement parsing.

**Status**: fixed (the importer splits at top-level `;`)

### Added by the second reader: constructors directly inside `self.add(...)` are kept as Python (low)
**Manim**: `self.add(Union(s1, s2))`, `self.add(Circle())` are ordinary.
**Ours**: the notes say constructors inside calls are hoisted (`Create(Circle())`), but `self.add(...)` is not.
**Example**
```python
self.add(Union(s1, s2, color=YELLOW, fill_opacity=0.5))
self.add(FullScreenRectangle(aspect_ratio=1))
```
**How it was checked** Import prints `kept as Python: self.add(Circle())   (objects the editor does not know)` and the same for `Union(...)` and `FullScreenRectangle(...)`.
**Fix** Run the same hoisting used for animation arguments on the arguments of `self.add` / `self.remove` / `self.bring_to_front`.

**Status**: fixed (`self.add(Circle())`, `self.add(Union(...))` and the other constructors written inside `self.add` become objects)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- Union / Intersection argument-count checks and pairwise folding; Difference / Exclusion take exactly two.
- Open subpaths treated as closed; style kwargs on the result.
- Ordinary crossing cases (square / circle as in the docs examples), by code reading.
- ScreenRectangle defaults and size; FullScreenRectangle default size (14.22 x 8).
- ManimBanner construction (M and letter scale, flip, centre, stroke width, shifts, colours, shape order, dark_theme).
- expand(): timing split, offsets, direction distribution, letter uncovering, submobject order, direction validation, run_time.
- Create(banner) wiring on an unexpanded banner.

## Not compared
- Point order, start point and direction of boolean results (affect Create / Transform of the result); the zero-length closing line Manim appends; z coordinates of operands; non-finite points; self-intersecting operands.
- SpiralIn and FadeIn internals; Unwrite(banner) after expand; glyph outlines of logo_paths.inc against MANIM_SVG_PATHS.
- Banner scaled non-uniformly or rotated before expand; run_time / rate_func overrides in `play(banner.expand(), ...)`.
- Reading `rect.aspect_ratio` in a live value; Rectangle kwargs passed to ScreenRectangle.
- No pixel comparison with real Manim (not installed).
