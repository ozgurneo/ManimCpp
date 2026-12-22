# other-animations: animation/changing.py, numbers.py, specialized.py, speedmodifier.py, updaters/mobject_update_utils.py, updaters/update.py

A first reader compared these Manim 0.22.1 files with src/core/animation.*, src/model/registry.cpp and src/model/project.cpp and listed 10 differences. A second reader re-read both sides and reproduced the picture or importer output where possible: 8 are confirmed (3 high, 2 medium after correction, 3 low), 2 are uncertain, 0 refuted. No difference was added beyond the first list. Temporary files: scratchpad/audit/other-animations-verify/.

## Confirmed

### UpdateFromFunc / UpdateFromAlphaFunc overwrite what another animation of the same play does to the mobject (high)
**Manim**: animation/updaters/update.py:39-41 and 58-59: `interpolate_mobject` calls the function on the live `self.mobject`; nothing is reset, so changes written by other animations in the same `play` stay.
**Ours**: src/model/registry.cpp:2786-2798 (`UpdateAnimation::interpolate`): `mobject->become(*starting)` and a replay of all frames, so anything an earlier animation of the same play did to that mobject is lost.
**Example**
```python
sq = Square(side_length=1).shift(LEFT*3); self.add(sq)
self.play(sq.animate.shift(RIGHT*6), UpdateFromFunc(sq, lambda m: m.rotate(0.05)), run_time=2, rate_func=linear)
```
**How it was checked**: imported and rendered `frame a.json 1`: the square stays at x = 555 px (slightly rotated); in Manim it is at 960 px at t=1. Manim side read in update.py.
**Fix**: do not `become(starting)` the whole mobject. Keep the replay but apply it on top of the state the other animations produced (e.g. replay only when the animation is the only one on the mobject, or run the update function once per frame on the live mobject inside the frame loop of evaluate, project.cpp:464-472, instead of inside `interpolate`).
**Status**: fixed (UpdateAnimation runs the function once per frame on the live mobject when the project is evaluated frame by frame, so what the other animations of the play did stays; checked with the example: the square is at x = 960 px at t=1 and rotated)

### Updaters of the animated mobject are suspended for every animation (high)
**Manim**: animation/animation.py:137,206,226 (`suspend_mobject_updating=True` default; the mobject is suspended only if the flag is set); update.py:31,48 and numbers.py:57 default it to False for UpdateFromFunc, UpdateFromAlphaFunc, ChangingDecimal and ChangeDecimalToValue (also ShowIncreasingSubsets, letter-by-letter animations, Homotopy, PhaseFlow).
**Ours**: src/model/project.cpp:401-404 and 473-486 call `suspend(a, true)` for every animation; the parameter `suspend_mobject_updating` does not exist in registry.cpp (goes to extra_kwargs).
**Example**
```python
d = Dot(LEFT*3)
n = DecimalNumber(0).add_updater(lambda m: m.next_to(d, UP))
self.add(d, n)
self.play(d.animate.shift(RIGHT*6), ChangingDecimal(n, lambda a: 10*a), run_time=2, rate_func=linear)
```
**How it was checked**: `frame b.json 1`: the label sits on the dot at the centre (5.00 over the dot); in Manim its updater keeps it above the dot.
**Fix**: add a `suspend_mobject_updating` bool parameter (default per class, true for the base Animation) to the animation builders, store it on `Animation`, and in project.cpp only call `suspend(a, true)` for animations whose flag is set (the lambda already recurses into groups).
**Status**: fixed (suspend_mobject_updating is a parameter of every animation; false by default for UpdateFromFunc, UpdateFromAlphaFunc, ChangingDecimal, ChangeDecimalToValue, ShowIncreasingSubsets, letter animations, Homotopy, PhaseFlow; project.cpp suspends only those that set it)

### always_shift, always_rotate, always, f_always, turn_animation_into_updater, cycle_animation, ChangeSpeed.add_updater are not implemented (high)
**Manim**: animation/updaters/mobject_update_utils.py:41-64, 112-181 (always_shift = `shift(dt*rate*normalize(direction))`, always_rotate = `rotate(dt*rate, **kwargs)`), 184-248; animation/speedmodifier.py:235-277.
**Ours**: no source mentions them (grep over src/); the importer prints `kept as Python: always_shift(a, RIGHT, rate=2)` and the same for always_rotate.
**Example**
```python
always_shift(a, RIGHT, rate=2); always_rotate(b, rate=PI/2); f_always(c.move_to, s.get_center)
```
**How it was checked**: `import c.py`, then `info`: both statements are Python steps; the objects do not move.
**Fix**: in python_import.cpp rewrite `always_shift(m, d, rate)` to `add_updater(lambda m, dt: m.shift(dt*rate*unit(d)))`, `always_rotate(m, rate, **kw)` to `add_updater(lambda m, dt: m.rotate(dt*rate, **kw))`, `always(m.f, args)` / `f_always` to `add_updater(lambda m: m.f(args))` (f_always evaluates callable args each frame). turn_animation_into_updater and cycle_animation need an animation-driven updater; keep them for later.
**Status**: fixed (the importer writes them as the add_updater call Manim's function makes: always_shift / always_rotate / always / f_always; turn_animation_into_updater and cycle_animation become an updater that drives the animation (`__animation_updater__` marker, exported again as turn_animation_into_updater(...)); ChangeSpeed.add_updater is add_updater(..., speed_aware=True) and follows ChangeSpeed.dt, exported as ChangeSpeed.add_updater(obj, f). Tests in test_core.cpp)

### Traced path: only seven `obj.get_*` forms are accepted (medium)
**Manim**: changing.py:147-171 `update_path` calls any zero-argument callable.
**Ours**: project.cpp:553-563 requires `target.method` from get_center / get_start / get_end / get_top / get_bottom / get_left / get_right; otherwise a warning and an empty path.
**Example**
```python
t1 = TracedPath(lambda: d.get_center() + UP)
t3 = TracedPath(lambda: np.array([tr.get_value(), 1, 0]))
```
**How it was checked**: `info` prints `traced_point_func must be like dot.get_center ...` for the first form; nothing is traced.
**Fix**: evaluate the expression with the Lambda evaluator (src/core/expr.*) against the sub-evaluation `sub.objects` (needs `get_*` calls and ValueTracker values to be supported there), instead of parsing `target.method`.
**Status**: fixed (any other zero-argument callable is read like Manim does: the expression is evaluated against the objects of every sampled frame, so `lambda: d.get_center() + UP` and `lambda: np.array([tr.get_value(), 1, 0])` trace; the plain `obj.get_*` forms keep their fast path)

### ChangeSpeed.add_updater / affects_speed_updaters have no effect (medium)
**Manim**: speedmodifier.py:116-122, 194-205 (`ChangeSpeed.dt = (new_t - self.t) * run_time`), 235-277.
**Ours**: registry.cpp:2881-2919: the flag is declared and never used; `ChangeSpeed.add_updater` is not imported.
**Example**
```python
ChangeSpeed.add_updater(a, lambda x, dt: x.shift(RIGHT*4*dt))
self.play(ChangeSpeed(Wait(2), speedinfo={0.4: 1, 0.5: 0.2, 0.8: 0.2, 1: 1}))
```
**How it was checked**: read both sides; the importer keeps the add_updater call as Python and the dot does not move (the 4.8 s duration is right).
**Fix**: import `ChangeSpeed.add_updater` as a time updater flagged "speed-aware"; during a ChangeSpeed step, feed those updaters dt = (new_t - old_t) * run_time (see the `at` lambda in project.cpp:464-472, where `update_mobjects(dt)` is called).
**Status**: fixed (ChangeSpeed keeps ChangeSpeed.dt / is_changing_dt per thread, updaters added with ChangeSpeed.add_updater see it)

### animate(path_arc=...) is ignored (medium)
**Manim**: mobject.py:3573-3620: the kwargs of `.animate(...)` are set with `setattr` on the built `_MethodAnimation`; `Transform.path_arc` is a property whose setter rebuilds `path_func` (transform.py:169-175), so the motion follows an arc.
**Ours**: registry.cpp:2678-2697 (`Animate`) has only the method's parameters; `path_arc=PI/4` ends up in extra_kwargs and is never read.
**Example**
```python
self.play(a.animate(path_arc=PI/4).shift(LEFT*2))
```
**How it was checked**: `frame d.json 0.5`: dot and trace lie on the y=540 line (straight). The transform audit unit may also list it.
**Fix**: give `Animate` path_arc (and path_arc_axis) parameters and pass them to the Transform-family interpolation that the other Transform builders use (registry.cpp:3170).
**Status**: fixed (`Animate` takes path_arc / path_arc_axis / path_func / path_arc_centers like the other Transform builders; checked with the example: the dot leaves the straight line)

### TracedPath ignores stroke_opacity lists and other style kwargs (low)
**Manim**: changing.py:134-143 (DissipatingPathExample uses `stroke_opacity=[0, 1]`); kwargs go to VMobject.
**Ours**: project.cpp:579 copies only the points of `TracedPath(...)`; the style stays default.
**Example**
```python
b = TracedPath(a.get_center, dissipating_time=0.5, stroke_opacity=[0, 1])
```
**How it was checked**: rendered d.json: the trace is a uniform opaque line.
**Fix**: apply stroke_opacity / stroke_width / stroke_color from the object's params (including lists, as per-curve opacity) after the points are set.
**Status**: fixed (stroke_opacity=[a, b, ...] and a single value are applied: VMobject.stroke_opacities, drawn as a gradient with one opacity per colour row like generate_rgbas_array; stroke_width / stroke_color already came from the parameters)

### Importer does not split ';'-separated statements (medium)
**Manim / Python**: `a = Dot(LEFT*3); b = Dot(RIGHT*3)` is two statements.
**Ours**: python_import.cpp statement reader; the line is kept as Python.
**Example**
```python
d = Dot(LEFT*3); n = DecimalNumber(0).add_updater(lambda m: m.next_to(d, UP))
```
**How it was checked**: import printed `0 objects, 2 steps` with `kept as Python: d = Dot(LEFT*3); n = ... (cannot read ; n = ...)` and every later use warns `no object named 'd'`.
**Fix**: split logical lines on top-level `;` (outside brackets and strings) before parsing.
**Status**: fixed (a line is split at the top-level `;` outside brackets and strings; a line that starts a compound statement, `if x: a; b`, is left as it is)

### UpdateFromFunc runs the function one time fewer than Manim (low)
**Manim**: animation.py `begin()` ends with `interpolate(0)`; the first frame calls it again at alpha 0; finish calls `interpolate(1)`. A 2 s play at 30 fps gives 62 calls.
**Ours**: registry.cpp:2791-2797: `become(starting)`, one call at rate(0), then one per frame step: 61.
**Example**
```python
self.play(UpdateFromFunc(sq, lambda m: m.rotate(0.05)), run_time=2)
```
**How it was checked**: read both sources (not rendered).
**Fix**: add one more `update(*mobject, rate_func(0))` before the loop (this is the begin() call). Moot if the first finding is fixed by running the function on the live mobject.
**Status**: fixed (moot after the first finding: with frame-by-frame evaluation the function runs at begin(), at the first frame and at every later one; checked: 62 calls for a 2 s play at 30 fps)

## Uncertain

### TracedPath dissipation drops one curve more than Manim (low)
Manim changing.py:166-171: the n-th update (0-based) has `time - 1 = n*dt` and drops when it exceeds dissipating_time; ours (graphing.cpp:1076-1081) uses (n+1)/fps. By the formulas ours is one frame shorter, but Manim accumulates `time += dt` in floating point, so the exact boundary frame (for example 0.5 s at 30 fps) depends on rounding. Settling it needs a Manim run or an exact simulation of the accumulation.
**Status**: not fixed - re-derived from changing.py:161-171: the k-th update (1-based) has time - 1 = k * dt, ours drops when k / fps > dissipating_time, so the formulas agree; only the floating-point accumulation of Manim can move the boundary frame, and that cannot be settled without running Manim

## Refuted
None.

## Compared and equal
ChangeSpeed timing (total scaled time, piecewise conditions, f_inv_1, speedinfo defaults, run_time scaling, AnimationGroup children); ChangingDecimal / ChangeDecimalToValue value mapping; Broadcast; MaintainPositionRelativeTo; AnimatedBoundary; TracedPath default stroke width and colour, start_new_path + add_line_to sampling; always_redraw (function called at creation, become each frame); UpdateFromAlphaFunc alpha handling; UpdateFromFunc with a function that moves other objects.

## Not compared
to_python export of these animations; exact per-frame accumulation of ChangeSpeed.dt; always_redraw corner cases (become keeping z_index and updaters, VGroup returns); Wait inside ChangeSpeed beyond the duration; pixel comparison of AnimatedBoundary and Broadcast with real Manim; turn_animation_into_updater delay and zero run_time branches; DecimalNumber.set_value internals; the Lambda evaluator for ChangingDecimal functions.
