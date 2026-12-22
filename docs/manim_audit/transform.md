# transform: animation/transform.py, animation/transform_matching_parts.py

Second reader's check of the first reader's 12 differences against the Manim 0.22.1 source, plus one difference the first reader missed. Result: 13 confirmed (3 high, 5 medium, 5 low after impact corrections), 0 uncertain, 0 refuted. Our side was re-run with the built program for findings 1 to 3 and 5 to 11 and the extra one (scripts and pictures in `scratchpad/audit/transform-verify/`); Manim's side comes from reading its source (Python Manim is not installed). The root cause of three of them (the ghost after ReplacementTransform, FadeTransform leaving the source, FadeOut of a group member) is the same: `Scene::add` / `Scene::remove` / `Scene::replace` only look at top-level entries, while Manim's versions are family-aware.

## Confirmed

### ReplacementTransform of a group member leaves a ghost (high)
**Manim**: `scene/scene.py:611-669` `Scene.replace` searches `mobjects` breadth-first and recurses into `mob.submobjects`; the target takes the slot inside the group, and is removed from the list first if it was there. `animation/transform.py:219-222` calls it from `clean_up_from_scene`.
**Ours**: `src/core/animation.cpp:32-36` `Scene::replace` compares top-level entries only and falls back to `add(b)`; `animation.cpp:183-186` calls it. The old member stays in its group with the target's shape (two copies), and the group does not contain the target.
**Example**:
```python
g = VGroup(Square(), Circle()).arrange(RIGHT); self.add(g)
tri = Triangle().shift(UP*2)
self.play(ReplacementTransform(g[0], tri))
self.play(tri.animate.shift(RIGHT*4))   # ours: a triangle stays behind at UP*2
```
**How it was checked**: both sources read; our side rendered (`t1.py`, frame 2.5) by the first reader, and the code path is unambiguous.
**Fix**: make `Scene::replace` recurse into `submobjects` (breadth-first, as Manim: top level first, then the children of every entry), remove `b` from the list first if it is there, and replace the pointer in the parent's `submobjects`. Manim raises `ValueError` when `a` is not found; the `add(b)` fallback can stay for the preview.
**Status**: fixed (Scene::replace recurses into submobjects, breadth first)

### FadeTransform / FadeTransformPieces of a group member: the source stays visible (high)
**Manim**: `animation/transform.py:855-916` plays `Group(mobject, target.copy())`; `Scene.add` (`scene.py:517-552`) calls `restructure_mobjects` / `get_restructured_mobject_list` (`717-796`), which dissolves every top-level mobject whose family contains a member of the new group's family (the source), keeping its other members at top level. At the end `scene.remove(group)` removes the source too, so only the target remains.
**Ours**: `animation.cpp:22-31` `Scene::add` erases only top-level entries that are in the new group's family and `Scene::remove` only erases top-level pointers; `animation.cpp:603-607` `FadeTransform::clean_up_from_scene` removes the helper group, restores the source and adds the target. The parent group is left in the scene, so the source is drawn again at full opacity (square, circle and triangle all visible; Manim shows circle and triangle).
**Example**:
```python
g = VGroup(Square(), Circle()).arrange(RIGHT); self.add(g)
tri = Triangle().shift(UP*2)
self.play(FadeTransform(g[0], tri))
self.wait()   # ours: the square is back
```
**How it was checked**: Manim's `get_restructured_mobject_list` read (a top-level `mob` with a non-empty `set_to_remove.intersection(mob.get_family())` is replaced by its safe children); ours read; rendered by the first reader (`t2.py`, frame 1.5).
**Fix**: implement Manim's `restructure_mobjects` in `Scene` (see the extra finding below): `Scene::add` and `Scene::remove` call one helper `restructure(to_remove_family)` that rebuilds `mobjects` the way `get_restructured_mobject_list` does. That fixes this, ReplacementTransform's ghost and FadeOut of a member together.
**Status**: fixed (Scene::add / remove use restructure like get_restructured_mobject_list)

### FadeOut / Uncreate (any remover) of a group member leaves the member visible (high; added by the second reader)
**Manim**: `Animation.clean_up_from_scene` calls `scene.remove(mobject)` for a remover; `Scene.remove` (`scene.py:573-609`) uses `restructure_mobjects`, so the group is dissolved and the member is gone while its siblings stay.
**Ours**: `animation.cpp:94-98` `Animation::clean_up_from_scene` calls `Scene::remove` (`animation.cpp:31`), which only erases a top-level pointer. Nothing is removed when the mobject is inside a group.
**Example**:
```python
g = VGroup(Square(), Circle(), Triangle()).arrange(RIGHT)
self.add(g)
self.play(FadeOut(g[0]))
self.wait()   # ours: the square is still drawn after the animation
```
**How it was checked**: imported and rendered (`a2.py`, frame 1.5): square, circle and triangle all visible. Manim: circle and triangle.
**Fix**: same as above, a family-aware `Scene::remove` (put the surviving members of the dissolved parent in its place, recursively).
**Status**: fixed (family-aware Scene::remove dissolves the group, siblings stay)

### .animate(path_arc=...) and path_arc / path_func / path_arc_centers on most Transform subclasses are dropped (medium; was high)
**Manim**: `transform.py:135-198` `Transform.__init__` takes `path_func`, `path_arc`, `path_arc_axis`, `path_arc_centers` (centres build `path_along_circles`); every subclass forwards `**kwargs`; `mobject/mobject.py:3611-3619` `_AnimationBuilder.build` does `setattr(anim, "path_arc", ...)`, whose property setter rebuilds `path_func`.
**Ours**: `registry.cpp:2753-2783` (`animate`, `ApplyMethod`, `ApplyFunction`) has no path_arc although `mc::Animate(m, method, path_arc)` accepts it (`animation.cpp:289`); `3177-3187` Transform has `path_arc` and `path_arc_axis` only, FadeToColor / ScaleInPlace / ShrinkToCenter none; `FadeTransform::path_arc` exists but is never set; `ApplyPointwiseFunction` none. The importer puts the keyword into `extra_kwargs` with no note.
**Example**:
```python
a = Dot(LEFT*3); self.add(a)
self.play(a.animate(path_arc=PI/2).shift(RIGHT*6))
self.play(Transform(a, b, path_func=utils.paths.clockwise_path()))
```
**How it was checked**: rendered `t7.py` (run_time 2, linear), frame 1.0: the dot is at the centre on a straight line; Manim's `path_along_arc` puts it at about (0, -1.24). Impact lowered because plain `Transform(path_arc=...)` works.
**Fix**: add `path_arc` and `path_arc_axis` to `animate`, `ApplyMethod`, `ApplyFunction`, `FadeToColor`, `ScaleInPlace`, `ShrinkToCenter`, `ApplyPointwiseFunction`, `FadeTransform` and set them on the Transform; in the importer turn `.animate(path_arc=..)` into that parameter. `path_func` and `path_arc_centers` need a `path_along_circles` in `rate`/path code (`animation.cpp` `path_along_arc` neighbours); until then warn in the importer instead of dropping silently.
**Status**: fixed (path_arc, path_arc_axis, path_func, path_arc_centers are parameters of animate / ApplyMethod / ApplyFunction / the Transform family; the importer reads them; straight-path threshold 0.01; one centre only for path_arc_centers)

### .animate does not run the methods on the mobject itself at the end (medium)
**Manim**: `transform.py:443-451` `_MethodAnimation.finish` calls every method on `self.mobject`, then `Transform.finish`. Everything a method changes besides points and colours stays: `z_index`, the value of a `DecimalNumber`, attributes, submobjects.
**Ours**: `animation.cpp:289-294` `Animate` only sets `make_target`; there is no finish hook that applies the methods to the real mobject.
**Example**:
```python
a = Square(fill_opacity=1, color=RED); c = Circle(fill_opacity=1, color=GREEN).shift(RIGHT*0.5)
self.add(a, c)
self.play(a.animate.set_z_index(3))
self.wait()   # Manim: red square on top
```
**How it was checked**: rendered `t5.py`: the circle is still on top of the square; `t9.py`: after `d.animate.set_value(7)` a later `DecimalNumber(d.get_value())` shows 1.00 (the animated one shows 7.00).
**Fix**: add a `finish` override to the Animate animation (store the method in the Animation) that calls it on `mobject` and then `interpolate(1)`; the evaluator replays animations statelessly, so the state change must be applied when the step is passed, not only on the copy.
**Status**: fixed (Transform::on_finish runs the methods on the mobject before the final interpolate)

### TransformMatchingShapes / TransformMatchingTex: key_map is ignored (medium)
**Manim**: `transform_matching_parts.py:92-117`: parts paired by `key_map` are removed from both maps and cross-faded by `FadeTransformPieces(key_mapped_source, key_mapped_target, **kwargs)`.
**Ours**: `registry.cpp:2967-2976` has no `key_map` parameter; `animation.cpp:453-484` `TransformMatching::make` has no key map. The importer keeps it in `extra_kwargs`.
**Example**:
```python
e1 = MathTex("a", "+", "b"); e2 = MathTex("b", "+", "c")
self.play(TransformMatchingTex(e1, e2, key_map={"a": "c"}))
```
**How it was checked**: both sources read; the importer output of `t6.py` shows the keyword going to `extra_kwargs`.
**Fix**: add a `key_map` Python-dict parameter, parse it in the builder and, in `TransformMatching::make`, move the mapped keys out of `src` / `dst` into a `FadeTransform` (pieces = true) between two groups, before the mismatch sets are formed.
**Status**: fixed (key_map parameter for TransformMatchingTex, a FadeTransformPieces between the mapped parts; for Shapes the keys are hashes and are ignored with a warning)

### TransformMatching*: rate_func, lag_ratio and path_arc are not given to the sub-animations (medium)
**Manim**: `transform_matching_parts.py:103, 114-116, 127-137`: `**kwargs` go to every child (`Transform`, `FadeTransformPieces`, `FadeOut`, `FadeIn`); `super().__init__(*anims)` gets none, so the group stays linear and the motion is exactly the child's rate function.
**Ours**: `animation.cpp:466-482` gives path_arc to the two Transforms only; `registry.cpp:249-254` `apply_anim_common` sets `rate_func` / `lag_ratio` on the group, which then applies them on top of the children's own smooth (`animation.cpp:388-394`), and `AnimationGroup` never reads `lag_ratio`.
**Example**:
```python
a = Dot(LEFT*3); b = Dot(RIGHT*3); self.add(a)
self.play(TransformMatchingShapes(a, b, rate_func=linear))
```
**How it was checked**: rendered `t8.py`, frame 0.25: the dot is at x = -2.58 (= smooth(0.25) along the path), Manim: -1.5 (linear).
**Fix**: have the builder pass `rate_func`, `lag_ratio`, `run_time` and `path_arc` to each child (and keep the group linear, `own_timing`), not to the `TransformMatching` group.
**Status**: fixed (rate_func, lag_ratio, run_time, path parameters go to each child; the group stays linear)

### ApplyMatrix with anything but a literal number matrix does nothing, and lasts 1 s instead of 3 s (medium)
**Manim**: `transform.py:664-686` `np.array(matrix)`: `[[1, 1], [0, 2/3]]` (Manim's own example), `np.cos(...)`, variables all work; run_time 3 (`ApplyPointwiseFunction`).
**Ours**: `registry.cpp:3262-3279` parses the text with `json::parse`; `2/3`, `PI`, `np.*` make the builder return `nullptr`.
**Example**:
```python
matrix = [[1, 1], [0, 2/3]]
s = Square()
self.play(ApplyMatrix(matrix, s))
```
**How it was checked**: `info` of an import of this script: step 1 lasts 1.00 s and warns "ApplyMatrix targets a Python-only or missing object" (misleading); the object is not transformed.
**Fix**: evaluate each matrix entry with the existing `Lambda`/expression evaluator (it already handles numbers, `PI`, `np.` and `math.` calls) instead of `json::parse`; keep a variable / `np.array(...)` as a nested evaluation. When the builder still fails, make the step 3 s long and say what could not be read.
**Status**: fixed (entries are evaluated as expressions, np.array(...) accepted, run_time 3 also when the matrix cannot be read)

### TransformFromCopy is built as a forward transform of a copy; Manim runs Transform(target, source) backwards (low; was medium)
**Manim**: `transform.py:307-314`: `super().__init__(target_mobject, mobject)` and `interpolate(1 - alpha)`. The animated mobject is the target, going back to the source; the arc is the mirror image of the forward arc and the rate function is time-reversed.
**Ours**: `animation.cpp:194-200`: a copy of the source is transformed forward to the target and replaced by it; `registry.cpp:3163-3181` passes path_arc to it.
**Example**:
```python
a = Dot(LEFT*3); b = Dot(RIGHT*3); self.add(a)
self.play(TransformFromCopy(a, b, path_arc=PI/2))
```
**How it was checked**: rendered `t3.py`, frame 0.5: ours at (0, -1.24). Computed `path_along_arc` for start=b, end=a, alpha=0.5: center (0, -3), point (0, +1.24). With `there_and_back` ours starts at the source, Manim at the target. Impact lowered because it needs path_arc or an asymmetric rate function.
**Fix**: build `Transform(b, a)` (b as the animated mobject, `target_copy` = a's copy) with `interpolate(1 - alpha)`, no `replace_in_scene`, and add b to the scene as a non-introducer (`Animation::setup_scene` does that).
**Status**: fixed (a Transform(target, source) played with interpolate(1 - alpha); the target is added to the scene as a non-introducer, no copy)

### CyclicReplace / Swap of separate mobjects: the temporary Group is not in the scene (low)
**Manim**: `transform.py:736-743`: the animated mobject is a new `Group(*mobjects)`; `Scene.play` adds it (`scene.py:561-571`, `add` restructures and appends), so the members are drawn on top of everything added before, during and after the play.
**Ours**: `animation.cpp:522-537` `GroupTransform::setup_scene` keeps the members at their old places in the list ("the group itself never does").
**Example**:
```python
a = Square(fill_opacity=1, color=RED).shift(LEFT); b = Square(fill_opacity=1, color=BLUE).shift(RIGHT)
c = Circle(fill_opacity=1, color=GREEN).scale(2)
self.add(a, b, c)
self.play(Swap(a, b))
```
**How it was checked**: both sources read; rendered by the first reader (`t4.py`, frame 1.5): the circle covers the squares, Manim draws the squares over the circle.
**Fix**: in `GroupTransform::setup_scene` call `s.add(mobject)` for the group (a real VGroup whose family is the members) once the family-aware `Scene::add` exists.
**Status**: fixed (the temporary Group is the animated mobject and Scene.play adds it, so the members are on top of the scene)

### CyclicReplace / Swap with one argument that is not a Group / VGroup cycles its submobjects (low)
**Manim**: `transform.py:739-742`: only `isinstance(mobjects[0], (Group, VGroup))` is used as the group; a `MathTex`, `Tex`, `Text`, `DecimalNumber` becomes `Group(m)`, a cycle of one, nothing moves.
**Ours**: `animation.cpp:535` takes any single mobject without points but with submobjects as the group.
**Example**:
```python
t = MathTex("a", "b", "c"); self.add(t)
self.play(CyclicReplace(t))
```
**How it was checked**: both read; `t11.py` rendered by the first reader: "c a b".
**Fix**: test the class (VGroup / Group and subclasses such as Axes, Table; not the SVGMobject family) instead of "has no points".
**Status**: fixed (only a Group / VGroup class (not MathTex, Tex, Text, DecimalNumber...) is used as the group itself)

### ApplyPointwiseFunctionToCenter works natively but raises in Manim (low)
**Manim**: `transform.py:534-541`: `super().__init__(mobject.move_to, **kwargs)` calls `ApplyPointwiseFunction.__init__(function, mobject, ...)` with one positional argument: `TypeError: missing 1 required positional argument: 'mobject'`.
**Ours**: `registry.cpp:2995-3007` builds a working move, 1 s long.
**Example**:
```python
self.play(ApplyPointwiseFunctionToCenter(lambda p: p + UP, Square()))
```
**How it was checked**: source read; ours via `info` (a 1.00 s step, no warning).
**Fix**: throw Manim's message from the builder, as `TransformAnimations` does (`registry.cpp:3309-3312`).
**Status**: fixed (the builder throws Manim's TypeError, like TransformAnimations)

### ApplyMethod with a trailing dict of method keyword arguments is not understood (low)
**Manim**: `transform.py:489-500` `create_target`: a last positional `dict` is popped and passed as `**kwargs`: `ApplyMethod(s.set_fill, RED, {"opacity": 0.5})`.
**Ours**: `registry.cpp:2764-2772` joins the arguments into `set_fill(RED, {"opacity": 0.5})`.
**Example**:
```python
s = Square()
self.play(ApplyMethod(s.set_fill, RED, {"opacity": 0.5}))
```
**How it was checked**: `info`: "set_fill(RED, {"opacity": 0.5}): cannot read {"opacity": 0.5} for opacity"; nothing is animated.
**Fix**: in the builder, if the last argument starts with `{`, convert it to `key=value` pairs before building the call text.
**Status**: fixed (a last argument written as a dict becomes keyword arguments of the method)

## Uncertain
None.

## Refuted
None.

## Compared and equal
(from the first reader, spot-checked by the second where they touch the findings above)
- `Transform.begin` (target copy, align_data, starting copy, interpolate(0), target made at begin for the ApplyMethod family) and `interpolate_submobject` over `family_members_with_points`.
- `path_along_arc` (centre, |arc| = pi case, normalised axis); I recomputed the sign for the TransformFromCopy case.
- ReplacementTransform of a top-level mobject; Clockwise / CounterclockwiseTransform defaults; MoveToTarget error; Restore; FadeToColor; ScaleInPlace; ShrinkToCenter; ApplyFunction; ApplyPointwiseFunction (run_time 3); ApplyMatrix with a literal matrix; ApplyComplexFunction.
- CyclicReplace target construction and the 90 degree default; TransformAnimations (throws).
- FadeTransform begin / ghost_to and clean-up for a top-level source; FadeTransformPieces.
- TransformMatchingShapes key and parts; TransformMatchingTex parts and key; default FadeOut / FadeIn mode; the two mismatch modes; clean-up order; `run_time` keyword.

## Not compared
- `align_data` / `align_points` / `add_n_more_submobjects` and `VMobject.interpolate_color` in detail (mobject unit; sheen and other non-colour attributes outside `interpolate_style`).
- FadeTransform with `dim_to_match=2` and with 3D mobjects.
- `path_arc_axis` other than OUT.
- Transform on mobjects with updaters.
- `TransformMatchingShapes` side effect of `save_state` on every part (overwrites a user's saved state).
- Set-iteration order of matched keys (only affects submobject order under `lag_ratio`).
- Play-level keywords (`self.play(..., rate_func=...)`) and `Scene.remove` / `add` in general (scene unit; only the part that causes the findings above was read).
- `to_python` export of these animations; `@override_animate` methods in other classes.
- `Scene.replace` raising `ValueError` when the mobject is not in the scene (ours adds the target instead).
