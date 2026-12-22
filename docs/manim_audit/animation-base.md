# animation-base: animation/animation.py, animation/composition.py

The first reader's 15 differences were re-checked against the Manim 0.22.1 source (animation.py, composition.py, the parts of scene.py that drive them, fading.py, creation.py, vectorized_mobject.py) and against our code (src/core/animation.*, src/model/project.cpp, src/model/registry.cpp, src/model/python_import.cpp). Several were reproduced with `manimcpp import` / `info` (scripts in `scratchpad/audit/animation-base-verify/`). Result: 15 confirmed, 0 uncertain, 0 refuted. One impact was lowered (play(..., lag_ratio=) from medium to low). No further differences were found. Manim's side comes from the source only (Manim is not installed), so the Manim pictures are derived, not rendered.

## Confirmed

### self.play(LaggedStart/AnimationGroup(..., rate_func=, run_time=)) is flattened by the importer (medium)
**Manim** (composition.py:54-81, 162-168): the group has its own `rate_func` (default linear) and its own clock; `run_time` rescales the group (`max_end_time` is kept), children keep their own rate_func and run_time.
**Ours** (python_import.cpp play_statement ~3145-3189; project.cpp ~440-446): the group's `run_time` / `lag_ratio` become step fields, every other keyword (rate_func) is written into each child. `lag_ratio > 0` builds a linear AnimationGroup with the step run_time; with `lag_ratio == 0` (AnimationGroup) the `else` branch sets `a->run_time = st.run_time` on every child.
**Example**
```python
self.play(LaggedStart(a.animate.shift(UP), b.animate.shift(UP), c.animate.shift(UP), lag_ratio=0.5, rate_func=there_and_back, run_time=3))
self.play(AnimationGroup(a.animate(run_time=1).shift(DOWN), b.animate(run_time=2).shift(DOWN), run_time=4))
```
**How it was checked**: imported; the JSON has `rate_func: there_and_back` on each child of step 4 and a linear group; for the AnimationGroup both children got `run_time` 4.0 (`animations[i].params.run_time` 1 and 2, but evaluate overrides them with the step's 4). Manim source read.
**Fix**: keep a group node in the importer/step model (type LaggedStart/AnimationGroup with its own rate_func, run_time, lag_ratio) instead of flattening; or at least do not push the group's rate_func into the children, and in project.cpp rescale the group (as `AnimationGroup` does with `max_end`) instead of overwriting each child run_time when the single play item is an AnimationGroup.

### AnimationGroup / LaggedStart / LaggedStartMap / Succession do not move their animated mobjects to the front (medium)
**Manim** (composition.py:66-80; scene.py:561-571, 517-560, 717-796): the group's `Group(*mobjects)` is the animation's mobject; it is never in the scene, so `add_mobjects_from_animations` calls `scene.add(group)`; `add` runs `restructure_mobjects` (removes all family members) and appends the Group at the end. The animated mobjects are drawn last from then on.
**Ours** (animation.cpp:396 `AnimationGroup::setup_scene`, 505-510 `Succession::setup_scene`, 44-49): a mobject is added only when not in the scene; order untouched.
**Example**
```python
self.add(a, b)                       # a red, b blue, overlapping
self.play(AnimationGroup(a.animate.shift(UP * 0.5)))
```
**How it was checked**: both sources read (`Scene.add` -> `restructure_mobjects` -> `get_restructured_mobject_list`). Not rendered.
**Fix**: in `AnimationGroup::setup_scene` (and `Succession`), after setting up the children, `s.add(m)` (remove + append, in group order) for every distinct non-introducer child mobject, not only for those missing from the scene.

### Every remover restores its mobject; Manim does that only for FadeOut (Uncreate / Unwrite leave it collapsed) (medium)
**Manim** (animation.py:229-242; fading.py:190-192; creation.py Uncreate; vectorized_mobject.py:2029-2062): `Animation.clean_up_from_scene` only removes. FadeOut alone calls `interpolate(0)`, ShowPassingFlash and Transform-based classes restore on their own. After `finish()` of Uncreate the submobjects hold `pointwise_become_partial(start, 0, 0)`, a single zero-length curve.
**Ours** (animation.cpp:94-98, animation.h:33): `restore_on_remove = true` for every remover; only ShowIncreasingSubsets turns it off.
**Example**
```python
sq = Square()
self.play(Create(sq)); self.play(Uncreate(sq)); self.play(Create(sq))
```
**How it was checked**: both sources read; Manim's `Create` after `Uncreate` starts from the collapsed copy, so it shows nothing.
**Fix**: default `restore_on_remove = false` and set it to true only for FadeOut (and the classes whose Manim clean_up explicitly restores: ShowPassingFlash, the Transform-based indications). Check the Transform-based removers at animation.cpp:691 and :712 against indication.py before changing.

### An animation kept in a variable is not imported (medium)
**Manim**: animations are plain objects (animation.py:30-160); `compile_animations` takes any Animation (scene.py:996-1038).
**Ours**: python_import.cpp play_statement -> `animation()` cannot read a name.
**Example**
```python
anim = FadeOut(S)
self.play(anim)
```
**How it was checked**: imported: `kept as Python: anim = FadeOut(b)  (FadeOut is not a Manim mobject class)` and `self.play(anim)  (cannot read anim)`; the step takes no time.
**Fix**: in the importer record `name = <animation call>` as an alias (like the mobject aliases) and resolve it in `play_statement`.

### LaggedStartMap: keyword arguments dropped, rate_func on the group, arg_creator unsupported (medium)
**Manim** (composition.py:400-421): `animation_class(*arg_creator(sub), **kwargs)` per submobject (so `rate_func`, `shift`, `color` reach every child); `super().__init__(..., run_time, lag_ratio)` leaves the group linear.
**Ours** (registry.cpp ~2920-2950): children built from `default_params` only; `rate_func` is applied to the group by `apply_anim_common`.
**Example**
```python
self.play(LaggedStartMap(FadeOut, dots, shift=UP, lag_ratio=0.5, rate_func=linear))
```
**How it was checked**: imported: `LaggedStartMap has no parameter 'shift'`; kwargs end in extra_kwargs, which no builder reads.
**Fix**: accept the animation class' own parameters on LaggedStartMap (store as a `kwargs` object), copy them into each child's `AnimEntry.params`, and mark the group `own_timing` so rate_func is not applied to it. arg_creator: evaluate the lambda per submobject through `Lambda` if it is a simple tuple.

### self.play(a, b, lag_ratio=x) is turned into a staggered group (low)
**Manim** (scene.py:1034-1036): `setattr(animation, 'lag_ratio', x)` on every animation; animations start together, duration is the longest run_time; lag_ratio only staggers submobjects (animation.py:364-391). Impact lowered to low: the keyword is rarely used this way, but a user who expects a stagger gets a different picture in Manim.
**Ours** (python_import.cpp:3155; project.cpp:440-443): wraps the animations in `AnimationGroup(anims, st.lag_ratio)`.
**Example**
```python
self.play(a.animate.shift(UP), b.animate.shift(UP), lag_ratio=0.5)
```
**How it was checked**: `manimcpp info` gives 1.50 s for that step (Manim: 1.0 s).
**Fix**: in play_statement only treat `lag_ratio` as a stagger when the single positional is LaggedStart/AnimationGroup; for plain animations put it into each animation's `lag_ratio` param. In project.cpp use the group path only for the explicit group.

### Add(mobject, run_time=...) ignores run_time (medium)
**Manim** (animation.py:703-707): `run_time` default 0.0 and passed on; Succession places the children by it (composition.py:146-160). The docstring example (25 circles, 0.2 s each) takes 5 s.
**Ours** (animation.h:231-236, registry.cpp ~2958-2964, animation.cpp:384): `run_time = 0`, `own_timing = true`; `max_end` becomes 1 when the sum is 0.
**Example**
```python
self.play(Succession(*[Add(circle, run_time=0.2) for circle in circles], rate_func=smooth))
```
**How it was checked**: read both; with run_time 0 every child ends at 0 so `Succession::interpolate` finishes all of them at the first frame. A 5-circle variant gave 1.0 s (equal only by coincidence, 5 x 0.2).
**Fix**: give Add a `run_time` parameter (default 0), set `AddMobjects::run_time` from it, and make `AnimationGroup` ctor keep `max_end = 0` for an all-zero group (Manim) while `evaluate` still copes with a 0 duration.

### An introducer of a mobject already in the scene moves it to the front (low)
**Manim** (animation.py:244-261): add only `if introducer and mobject not in scene.get_mobject_family_members()`.
**Ours** (animation.cpp:48 `introducer || !in_family`; animation.h:235 `AddMobjects::setup_scene` unconditional): `Scene::add` removes and re-appends.
**Example**
```python
self.add(a, b)
self.play(FadeIn(a))
```
**How it was checked**: both read.
**Fix**: use `if (!s.in_family(mobject.get())) s.add(mobject);` in `Animation::setup_scene` and in `AddMobjects::setup_scene` (the non-introducer path is already covered by the group fix above).

### LaggedStart / AnimationGroup given a list, a generator or a single animation is kept as Python (low)
**Manim** (composition.py:63-64, 342-348): `flatten_iterable_parameters`; one animation is fine.
**Ours** (python_import.cpp:3171-3172): `positional.size() < 2 && lag_ratio > 0` -> `LaggedStart of one animation`; a list is one positional.
**How it was checked**: imported both examples: `kept as Python ... (LaggedStart of one animation)`.
**Fix**: flatten a `[...]` / generator / comprehension argument into the positional list before the size test, and allow one animation.

### Animation.set_default, set_run_time, set_rate_func are not imported (low)
**Manim** (animation.py:394-444, 502-540).
**Ours**: not implemented; `Rotate.set_default(run_time=2)` and `self.play(Create(Circle()).set_run_time(3))` are kept as Python.
**How it was checked**: imported (d.py): both kept as Python, the play has no duration.
**Fix**: importer: apply `.set_run_time(x)` / `.set_rate_func(f)` as the animation's params; keep a per-class defaults table for `set_default` used when reading later animation calls.

### Keyword arguments reverse_rate_function, remover, introducer, suspend_mobject_updating (and Wait's stop_condition / frozen_frame, AnimationGroup's group / remover) are ignored (low)
**Manim** (animation.py:128-152, 388-391; composition.py:110-115).
**Ours** (registry.cpp:223-226, 249-254): only run_time / rate_func / lag_ratio are common parameters; the rest goes to extra_kwargs, which nothing reads. Only ShowIncreasingSubsets registers reverse_rate_function.
**How it was checked**: imported `FadeOut(a, reverse_rate_function=True)`: `extra_kwargs: "reverse_rate_function=True"` in the JSON, no warning.
**Fix**: add `reverse_rate_function` and `remover` as common anim parameters read by `apply_anim_common` (`a.reverse_rate`, `a.remover`); warn for the others.

### AnimationGroup interpolates every child at every frame (low)
**Manim** (composition.py:171-191, 117-121): only children that are begun and not finished (strict `>` end) are updated.
**Ours** (animation.cpp:388-394; animation.h:178): all children, with the sub-alpha clamped to [0, 1].
**Example**
```python
self.play(AnimationGroup(sq.animate.shift(UP * 2), sq.animate.set_color(RED), lag_ratio=1))
```
**How it was checked**: both read. The not-yet-started second child writes its start copy (unshifted square) over the first child's work in every frame of the first second; the end state is equal.
**Fix**: keep `begun` / `finished` flags in `AnimationGroup` and skip children that are outside their window, as Manim's `to_update` does (including the final update of a child when it first passes its end).

### Custom Animation subclasses and @override_animation are not understood (low)
**Manim** (animation.py:109-126, 339-362, 725-768).
**Ours**: `class Count(Animation)` -> `Animation is not a Manim mobject class`, the play is a Python-code step with duration 0 (e.py: total 1.0 s instead of 5.0); the decorator is silently ignored.
**Fix**: warn when `@override_animation` is seen; support is an importer feature (interpret `interpolate_mobject` with `Lambda`) and is probably not worth it.

### Succession(lag_ratio=...) is ignored (low)
**Manim** (composition.py:235-236, 146-160, 286-294): `lag_ratio` goes to AnimationGroup, so `starts` and `max_end_time` use it (1.5 s for two 1 s children at 0.5; the second child begins when the first has finished, at half of its alpha).
**Ours** (animation.cpp:494; registry.cpp:2878-2880): always 1.0.
**How it was checked**: `Succession(..., lag_ratio=0.5)` -> `info` says 2.00 s.
**Fix**: add a `lag_ratio` parameter to the Succession registration and pass it to `Succession(children, lag)` (ctor takes a lag, default 1.0).

### get_sub_alpha clamps before the rate function (low)
**Manim** (animation.py:384-391): `rate_func(value - lower)`; the clamp is done by the built-in `unit_interval` / `zero` decorators (all built-in functions except `not_quite_there` and `squish_rate_func` wrappers, which call decorated functions).
**Ours** (animation.cpp:74-78): `std::clamp(..., 0, 1)` then rate_func.
**Example**
```python
self.play(g.animate(lag_ratio=0.5, rate_func=lambda t: t).shift(UP))
```
**How it was checked**: both read; identical for built-in functions, differs only for a script's own undecorated lambda with `lag_ratio > 0`.
**Fix**: drop the clamp in `Animation::sub_alpha` and rely on the clamp in `rate_func_by_name` functions; check the named functions clamp like Manim's decorators.

## Uncertain
None.

## Refuted
None.

## Compared and equal
(from the first reader, not re-derived by me except where noted)
- Animation defaults (run_time 1, smooth, lag_ratio 0); get_sub_alpha formula and reverse_rate_function for built-in functions (re-read).
- interpolate_mobject zipping families with points; begin = copy + interpolate(0); finish = interpolate(1).
- Non-introducers added by Scene.play when not in the scene (the front-move for groups is the difference above).
- Updater suspension, update_mobjects order, dt = 0 update after finish; finish and clean_up per animation in order; play duration = longest run_time; play(run_time=) on a group (max_end kept).
- AnimationGroup timings (starts, end, default linear group rate, run_time rescaling); LaggedStart default 0.05; LaggedStartMap default run_time 2 / lag 0.05 and one animation per submobject.
- Succession activation (only the active child has begun, `>=` end switches, finish runs through the rest); Wait alone and inside Succession.
- play(LaggedStart(...), other, run_time=) and a nested AnimationGroup inside LaggedStart (durations via `info`).

## Not compared
- Frame times inside a play (np.arange vs our stepping) and the static-Wait / should_update_mobjects logic (scene part).
- Zero or negative run_time errors (Manim raises, we are lenient); empty AnimationGroup error.
- Animation.copy / name / __str__; the per-class clean_up overrides of Transform, FadeTransform, ShowPassingFlash, Write (other units); whether the Transform-based removers at animation.cpp:691 / :712 and the text removers are affected by the restore.
- Updaters during groups in stepping mode (read, not exercised); the GUI editing path; to_python export of groups.
- Manim pictures were derived from source, not rendered.
