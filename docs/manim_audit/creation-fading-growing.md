# creation-fading-growing: animation/creation.py, animation/fading.py, animation/growing.py

The second reader tried to refute all 12 differences listed by the first reader, reading Manim 0.22.1 and our code (src/core/animation.cpp, src/model/registry.cpp, the importer) and reproducing with `manimcpp import` / `info` / `frame`. Result: 12 confirmed, 0 uncertain, 0 refuted. No extra differences were added. Impact was lowered for two findings (the Arrow grow and the Uncreate restore stay as stated by the first reader; see each entry). Python Manim is not installed, so Manim's side comes from its source only.

## Confirmed

### FadeIn / FadeOut: target_position is not implemented (high)
**Manim** (animation/fading.py:52-75, 90-95): with `shift=None` and `target_position` given (a point, or a mobject whose centre is used) `shift = target_position - mobject.get_center()` and `point_target = True`. `_create_faded_mobject` then shifts by `+shift` for both FadeIn (direction modifier is only -1 when not point_target) and FadeOut. FadeIn starts at the target position, FadeOut ends there.
**Ours** (src/model/registry.cpp:3132-3147, src/core/animation.cpp:204-229): the schema has only `mobjects`, `shift`, `scale`. The importer stores the keyword in `extra_kwargs` (src/model/python_import.cpp:896-905), which the engine never reads, and prints no note.
**Example**
```python
dot = Dot(UP * 2 + LEFT)
sq = Square()
self.play(FadeIn(sq, target_position=dot))
self.play(FadeOut(sq, target_position=[1, 1, 0]))
```
**How it was checked**: `manimcpp import` gave `"extra_kwargs": "target_position=dot"` and `"target_position=[1, 1, 0]"` and no warning. Manim source read.
**Fix**: add `target_position` (object-or-point kind, like `Pmp`) to the FadeIn / FadeOut schemas; in the builder compute `shift = target - centre` of the (group) mobject when `shift` is unset and pass a `point_target` flag so FadeIn does not negate the shift. Also make the importer warn for unknown animation keywords.
**Status**: fixed (target_position parameter on FadeIn / FadeOut, FadeIn starts at the target)

### DrawBorderThenFill / Write / Unwrite: outline in the fill colour, stroke opacity forced to 1 (high)
**Manim** (animation/creation.py:257-269; vectorized_mobject.py:639-642): `get_outline` does `set_fill(opacity=0)` on the family, then per member `set_stroke(color=get_stroke_color(sm), width=stroke_width)`. `get_stroke_color` returns `stroke_color` if given, the stroke colour if the stroke width is > 0, else `get_color()`, which (all fill opacities now 0) is again the stroke colour. Opacity is not passed, so the stroke opacity is kept.
**Ours** (src/core/animation.cpp:124-130): `Color c = has_stroke_color ? stroke_color : sm->fill_opacity > 0 ? sm->fill_color : sm->stroke_color;` and `sm->stroke_opacity = 1`.
**Example**
```python
circle = Circle()
circle.set_fill(PINK, opacity=0.5)      # stroke stays RED
self.play(DrawBorderThenFill(circle))   # Manim: red outline, ours: pink
self.play(DrawBorderThenFill(Square(fill_opacity=1, fill_color=ORANGE)))  # Manim: white outline
```
**How it was checked**: rendered the second case at t=0.5: the outline is orange (Manim: white). Both sources read.
**Fix**: in `DrawBorderThenFill::begin` use `has_stroke_color ? stroke_color : sm->stroke_color` (the `stroke_width > 0` / `get_color` distinction collapses to the stroke colour) and drop `sm->stroke_opacity = 1`.
**Status**: fixed (outline uses the stroke colour, stroke opacity kept)

### move_to(part) on a part of an object leaves the object unbuilt (high)
**Manim** (creation.py:706-716 doc example; Mobject.move_to accepts a mobject): `Rectangle(...).move_to(text[0])` centres on the first letter.
**Ours** (src/model/registry.cpp:82, `live_item`): the importer folds the call into `position: {"py": "text[0]"}`; `python_value` cannot evaluate an index expression and throws `cannot evaluate text[0]`, so the object is missing.
**Example**
```python
text = Text("Inserting", color=PURPLE).scale(1.5).to_edge(LEFT)
cursor = Rectangle(color=GREY_A, fill_color=GREY_A, fill_opacity=1.0, height=1.1, width=0.5).move_to(text[0])
self.play(TypeWithCursor(text, cursor))
```
**How it was checked**: `manimcpp import` + `info`: `warning: cursor: cannot evaluate text[0]` and `TypeWithCursor targets a Python-only or missing object`.
**Fix**: make `live_values` / `python_value` resolve `name[index]` (and `.get_center()` etc. on it) through the family of the named object, or make the importer keep such a `move_to` as a separate "code" step instead of folding it into `position`. This is outside this unit (importer / live values) but it breaks Manim's own TypeWithCursor and UntypeWithCursor examples.
**Status**: fixed (move_to(text[0]) is kept as a mobject-argument method; live values resolve name[i].member)

### Write(reverse=True) is played as Unwrite; Unwrite(reverse=False) and remover= are ignored (medium)
**Manim** (creation.py:318-342, 399-420): `Write.reverse` only inverts the submobject order (begin / finish); `remover` defaults to `reverse`; `introducer = not reverse`; there is no reversed rate function. Only `Unwrite` passes `reverse_rate_function=True` (and `reverse=True` by default). Doc example: `Write(Text("Hello"), reverse=True, remover=False)` leaves the text.
**Ours** (src/core/animation.cpp:145-152, src/model/registry.cpp:3119-3122): `if (reverse) { reverse_rate = true; remover = true; introducer = false; }`; `Unwrite` is `Write(m, true)` with no `reverse` or `remover` parameters.
**Example**
```python
t = Text("Hello")
self.play(Write(t, reverse=True, remover=False))
u = Text("World")
self.add(u)
self.play(Unwrite(u, reverse=False))
```
**How it was checked**: `manimcpp import` gave `extra_kwargs` `remover=False` and `reverse=False`; the engine code reads as above.
**Fix**: split the two flags in `Write`: `reverse` (order and `introducer`/`remover` defaults) and `reverse_rate` (Unwrite only); add `reverse` and `remover` parameters to Unwrite and `remover` to Write.
**Status**: fixed (Write(reverse) only inverts the order, remover defaults to reverse; Unwrite takes reverse and sets reverse_rate_function)

### Keywords outside the schema are dropped silently: remover, introducer, reverse_rate_function, int_func, Write stroke_width / stroke_color (medium)
**Manim**: every Animation takes `remover`, `introducer`, `reverse_rate_function`; ShowIncreasingSubsets / AddTextLetterByLetter take `int_func`; Write forwards `stroke_width`, `stroke_color` to DrawBorderThenFill (creation.py:167-174, 197-210, 225-245, 508-525, 558-589).
**Ours** (registry.cpp:3024, 3117-3131, 3313-3347; python_import.cpp:896-905; registry.cpp:249-254): they land in `extra_kwargs`, nothing reads them, no note is printed; only `run_time`, `rate_func`, `lag_ratio` are applied.
**Example**
```python
self.play(Write(t, stroke_width=5, stroke_color=RED))
self.play(ShowIncreasingSubsets(g, int_func=np.ceil))
self.play(Create(Circle(), reverse_rate_function=True))
self.play(Uncreate(c, remover=False))
```
**How it was checked**: `manimcpp import` showed `extra_kwargs` entries `int_func=np.ceil`, `reverse_rate_function=True`, `remover=False` and no warning. (`Write` stroke keywords by the reader's run.)
**Fix**: in `apply_anim_common` read `remover`, `introducer`, `reverse_rate_function` (booleans) and set the Animation fields; add `stroke_width` / `stroke_color` to Write and `int_func` (floor / ceil) to the subset animations. At least print an importer warning for keywords that are ignored.
**Status**: fixed (remover, introducer, reverse_rate_function on every animation; int_func floor/ceil/round; Write stroke_width / stroke_color)

### FadeIn / FadeOut with several mobjects: rate_func stacked on smooth, lag_ratio ignored, scale per mobject (medium)
**Manim** (fading.py:60-75, 90-95): one Transform of `Group(*mobjects)`: `rate_func` replaces smooth, `lag_ratio` staggers the group's family members, the shift and scale are about the group's centre.
**Ours** (registry.cpp:3132-3143, 249-254; animation.cpp:375-394): one FadeIn per mobject in an `AnimationGroup(as)` (lag 0). `apply_anim_common` writes `rate_func` / `lag_ratio` to the group; the group applies its rate function and then each child applies its own default `smooth`; the group's `Animation::lag_ratio` is never used (starts are fixed in the constructor); `scale` is about each mobject's centre.
**Example**
```python
a = Square().shift(LEFT * 2); b = Square().shift(RIGHT * 2)
self.play(FadeIn(a, b, rate_func=linear))
self.play(FadeOut(a, b, scale=0.5))
self.play(FadeIn(a, b, lag_ratio=0.5))
```
**How it was checked**: read `AnimationGroup::interpolate` and the builder; both sides' code lines tie to the description.
**Fix**: for more than one mobject build one `Transform` on a `Group` of the mobjects (as Manim does), so shift, scale, rate and lag act on the group.
**Status**: fixed (one Transform of Group(*mobjects); rate_func, lag_ratio and the scale centre act on the group)

### GrowFromCenter / GrowFromPoint / GrowFromEdge / SpinInFromNothing and FadeIn(scale=) on an Arrow keep no tip size in Manim (medium)
**Manim** (growing.py:93-99; line.py:610-660): the starting copy gets `scale(0)`; `Arrow.scale` pops the tips, scales the line, then re-adds the old tip at full size (`scale_tips=False`). This is why GrowArrow passes `scale_tips=True`. The same applies to `FadeIn/FadeOut(arrow, scale=...)`.
**Ours** (animation.cpp:237-243, 208-226; mobject.cpp:210-214): an arrow is a plain VMobject whose tip is a submobject; `scale` scales every point of the family, tip included. There is no Arrow-aware scale; only GrowArrow is special-cased (animation.cpp:331-338).
**Example**
```python
arrow = Arrow(LEFT, 3 * RIGHT)
self.play(GrowFromCenter(arrow))
```
**How it was checked**: read both sides. Manim's exact start shape (tip turned left at the collapsed line) is derived from source, not rendered; the keep-tip-size part is unambiguous.
**Fix**: give the "scale" used by these animations (and the `scale` parameter of FadeIn/FadeOut) an Arrow branch: pop tips, scale, set stroke width from length, re-add the tip via the same positioning code as `Arrow`.
**Status**: fixed (scale_mob uses Arrow.scale, so tips keep their size; GrowArrow scales the tips)

### GrowFromPoint(mobject, other_mobject): a mobject as the point is not accepted (medium)
**Manim** (growing.py:79-99): `start.move_to(self.point)` takes a point or a mobject; doc example `GrowFromPoint(squares[3], dot, dot.get_color())`.
**Ours** (registry.cpp:3157): `Pv("point", V(ORIGIN))` is a plain vector.
**Example**
```python
dot = Dot(3 * UR, color=GREEN)
self.add(dot)
self.play(GrowFromPoint(sq, dot, dot.get_color()))
```
**How it was checked**: `manimcpp import`: `kept as Python: self.play(GrowFromPoint(sq, d2, d2.get_color()))   (cannot read d2 for point)`; the preview skips the step.
**Fix**: use the object-or-point parameter kind (`Pmp`) for `point` and take its centre when it is an object.
**Status**: fixed (point is an object-or-point parameter; checked with GrowFromPoint(sq, dot, dot.get_color()))

### ShowIncreasingSubsets / ShowSubmobjectsOneByOne inside a Succession: Manim hides at construction (low)
**Manim** (creation.py:516-519): `__init__` calls `set_opacity(0)` on every submobject.
**Ours** (animation.cpp:746-756, 505-511): nothing happens until `begin`; `Succession::setup_scene` adds the group at once, so it is visible while earlier children run.
**Example**
```python
self.add(g)
self.play(Succession(AddTextLetterByLetter(t1), ShowIncreasingSubsets(g)))
```
**How it was checked**: code of both sides read (the first reader rendered it).
**Fix**: hide the submobjects when the Succession starts (in `Succession::begin`, call a `hide()` on children that have one), or at construction in the builder.
**Status**: fixed (Succession::begin hides the members of ShowIncreasingSubsets / TypeWithCursor children first (hide_at_construction))

### Uncreate / Unwrite / Write(reverse=True): ours restores the mobject after removal (low)
**Manim**: `Animation.finish` runs `interpolate(1)` and `clean_up_from_scene` only removes; the members stay collapsed by `pointwise_become_partial(start, 0, 0)` (Unwrite also keeps the outline style). Only FadeOut restores (`interpolate(0)`, fading.py:190-192).
**Ours** (animation.cpp:94-98; animation.h:33): `if (restore_on_remove && starting) mobject->become(*starting)`; `restore_on_remove` is true for Create(reverse) and Write.
**Example**
```python
sq = Square()
self.play(Create(sq))
self.play(Uncreate(sq))
self.add(sq)      # Manim: nothing visible
```
**How it was checked**: rendered a script with `Create`, `Uncreate`, `add`, `wait`: our frame at t=2.5 shows the full square, Manim leaves a point.
**Fix**: set `restore_on_remove = false` for the Create(reverse) and Write(reverse) cases (keep it for FadeOut).
**Status**: fixed (restore_on_remove is false for Create(reverse) and Write; only FadeOut restores)

### ShowSubmobjectsOneByOne([a, b, c]) with a list is kept as Python (low)
**Manim** (creation.py:636-643): any iterable, wrapped in `Group(*group)`.
**Ours** (registry.cpp:3321): `Pm("group")` is one object id.
**Example**
```python
a = Circle()
b = Square()
self.play(ShowSubmobjectsOneByOne([a, b]))
```
**How it was checked**: `manimcpp import`: `kept as Python: ... (cannot read [a, b] for group)`.
**Fix**: accept a `MobjectList` for `group`, create a temporary group in the builder.
**Status**: fixed (group is a list (or one object); a list becomes a temporary Group)

### TypeWithCursor(leave_cursor_on=False): cursor stays at opacity 0 (low)
**Manim** (creation.py:754-765, 767-785): `finish` sets opacity 0 and removes the cursor, then `super().finish()` calls `interpolate(1)` whose `update_submobject_list` ends with `cursor.set_opacity(1)`.
**Ours** (animation.cpp:798-805): `interpolate(1); if (!leave_cursor_on) cursor->set_opacity(0);`.
**Example**
```python
self.play(TypeWithCursor(text, cursor, leave_cursor_on=False))
self.add(cursor)   # Manim: visible
```
**How it was checked**: both sources read; ordering in `finish` differs as described.
**Fix**: drop the final `set_opacity(0)` after `interpolate(1)` (or run it before).
**Status**: fixed (finish() no longer sets the opacity to 0 after interpolate(1))

## Uncertain
None.

## Refuted
None.

## Compared and equal
(Taken from the first reader, spot-checked where the findings touched them.) Create / Uncreate defaults and per-member sub-alpha; `pointwise_become_partial(0, a)`; DrawBorderThenFill run_time, rate function and the two phases; Write run_time and lag_ratio defaults; Unwrite default; FadeIn / FadeOut with one mobject (fade, shift direction, scale, FadeOut restore); GrowFromPoint start (scale, move_to, point_color), GrowFromCenter, GrowFromEdge, GrowArrow, SpinInFromNothing; ShowIncreasingSubsets / ShowSubmobjectsOneByOne timing; AddTextLetterByLetter / RemoveTextLetterByLetter; TypeWithCursor / UntypeWithCursor cursor placement; AddTextWordByWord; SpiralIn; ShowPartial raising.

## Not compared
Create's ManimBanner override and BannerCreate; non-VMobject inputs (ImageMobject, type errors of DrawBorderThenFill); empty-text ValueError of AddTextLetterByLetter; `fade_in_fraction=0`; overshooting rate functions with the subset animations; FadeIn / FadeOut of images; suspend_mobject_updating; Scene.play keyword routing; behaviour inside LaggedStart beyond the Succession case; the exact shape of the Arrow starting mobject (not rendered).
