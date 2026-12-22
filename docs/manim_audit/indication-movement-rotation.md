# indication-movement-rotation: animation/indication.py, animation/movement.py, animation/rotation.py

The three Manim 0.22.1 files were compared with `src/core/animation.*` and `src/model/registry.cpp`. A first reader listed 11 differences; a second reader tried to refute each by reading both sources and running the built program (`import`, `info`). Result: 11 confirmed, 0 uncertain, 0 refuted. Impact is medium for two, low for the rest. No extra differences were added.

## Confirmed

### Rotate honours about_edge, Manim ignores it (medium)
**Manim**: `animation/rotation.py:172-184`. `Rotate.__init__` sets `self.about_point = mobject.get_center()` when `about_point is None`, then calls `target.rotate(angle, axis, about_point=..., about_edge=...)`. `Mobject.apply_points_function_about_point` (`mobject/mobject.py:1704-1707`) only reads `about_edge` when `about_point is None`, which never happens here. `Rotate(sq, about_edge=LEFT)` therefore rotates about the centre.
**Ours**: `src/core/animation.cpp:342-345` (`Rotate::begin` uses `get_critical_point(about_edge)` when no about_point is set), `src/model/registry.cpp:3224-3225`.
**Example**
```python
self.play(Rotate(Square().shift(LEFT*2), angle=PI/2, about_edge=LEFT))
```
**How it was checked**: read both sides; imported the script (the about_edge is kept as a parameter, so Rotate::begin takes the LEFT critical point). Not rendered by this reader, the first reader reported the picture.
**Fix**: in `Rotate::begin` use `mobject->get_center()` when `!has_about_point`, and drop `about_edge` for Rotate (keep it for the `Rotating` builder only if Rotating really is a plain `Animation` using `rotate`; in Manim `Rotating.interpolate_mobject` passes about_edge to `rotate` with about_point None, so there it is honoured).
**Status**: fixed (Rotate rotates about the centre; Rotating still passes about_edge on)

### become(Constructor(...)) in an updater fails every frame (medium)
**Manim**: `animation/movement.py:177-186`, docstring of MoveAlongPath: `l2.add_updater(lambda x: x.become(Line(LEFT, d1.get_center()).set_color(ORANGE)))`. `become` takes any freshly built mobject.
**Ours**: `src/model/registry.cpp:2528-2532` (become only takes an object id), `updater_from_lambda` at 2235-2252.
**Example**
```python
d1 = Dot(); l1 = Line(LEFT, RIGHT); l2 = VMobject()
self.add(d1, l1, l2)
l2.add_updater(lambda x: x.become(Line(LEFT, d1.get_center()).set_color(ORANGE)))
self.play(MoveAlongPath(d1, l1), rate_func=linear)
```
**How it was checked**: reproduced. `import` gives 3 objects and 1 step; `info` prints, for every evaluated frame, `warning: updater: become(Line(LEFT, d1.get_center()).set_color(ORANGE)): cannot read Line(LEFT, np.array([...])).set_color(ORANGE) for mobject`. l2 stays empty.
**Fix**: in the `become` updater method, when the argument is not an object id, build it as a mobject expression (the importer already knows constructors and chained `.set_color`), or run the expression through the same builder used for `Mobject` parameters after substituting the lambda variables.
**Status**: fixed (checked with the example: the orange line follows the dot)

### MoveAlongPath and PhaseFlow suspend the updaters of the moved mobject (low)
**Manim**: `animation/movement.py:145-162, 188-198`: both default `suspend_mobject_updating=False` (the `Animation` default is True, `animation.py:137`; only `Animation.begin` line 206 acts on it).
**Ours**: `src/model/project.cpp:401-404, 474` suspends the family of every animation's mobject; the parameter is not in `registry.cpp:3228-3230`.
**Example**
```python
d = Dot(); d.add_updater(lambda m: m.set_color(RED if m.get_center()[0] > 0 else BLUE))
self.add(d); self.play(MoveAlongPath(d, Circle()))
```
**How it was checked**: read both sources.
**Fix**: add a `suspend_mobject_updating` bool to Animation (default true, false for MoveAlongPath and PhaseFlow, parameter offered for them) and have `suspend()` in `evaluate` skip animations where it is false.
**Status**: fixed (MoveAlongPath and PhaseFlow default to suspend_mobject_updating=False; Homotopy and its subclasses keep True, as in movement.py, which the first fix had wrong)

### Circumscribe: user rate_func / lag_ratio goes onto the inner ShowPassingFlash (low)
**Manim**: `animation/indication.py:662-665`. kwargs go to the `Succession`; the inner `ShowPassingFlash` keeps `smooth`.
**Ours**: `src/core/animation.cpp:321` returns the bare ShowPassingFlash; `registry.cpp:249-254` then overwrites its rate_func.
**Example**
```python
self.play(Circumscribe(txt, rate_func=linear))
```
**How it was checked**: read both sides.
**Fix**: always wrap in a `Succession` of one child (or set `own_timing` and apply the user's rate_func to a wrapper), leaving the flash with `smooth`.
**Status**: fixed (always a Succession; the flash keeps its smooth)

### Circumscribe positional arguments in the wrong order (low)
**Manim**: `indication.py:613-625`: mobject, shape, fade_in, fade_out, time_width, buff, color, run_time, stroke_width.
**Ours**: `registry.cpp:3209-3212`: ..., buff, color, time_width, stroke_width; run_time not in the list.
**Example**
```python
self.play(Circumscribe(t, Rectangle, False, False, 0.5, 0.2, RED))
```
**How it was checked**: reproduced: `kept as Python: ... (cannot read 0.2 for color)`.
**Fix**: reorder the parameters to time_width, buff, color, run_time, stroke_width.
**Status**: fixed (time_width, buff, color order; run_time stays a common animation parameter)

### Indicate positional rate_func is not accepted (low)
**Manim**: `indication.py:152-162`: `Indicate(mobject, scale_factor, color, rate_func, **kwargs)`.
**Ours**: `registry.cpp:3188`: the 4th positional goes to the common run_time.
**Example**
```python
self.play(Indicate(t, 1.5, RED, linear))
```
**How it was checked**: reproduced: `kept as Python: ... (cannot read linear for run_time)`.
**Fix**: add `rate_func` (default `there_and_back`) as the 4th declared parameter of Indicate. Note that Indicate's default rate_func is there_and_back; check that the registry default already applies it.
**Status**: fixed (rate_func is the fourth declared parameter)

### Homotopy skips points outside complete groups of 4 (low)
**Manim**: `movement.py:97-108` calls `VMobject.apply_function` (`vectorized_mobject.py:1218-1231`); members with fewer than 4 points only skip `scale_handle_to_anchor_distances` (1264-1267), `Mobject.apply_function` still maps every point.
**Ours**: `animation.cpp:613-625` (`i + 3 < pts.size()` loop only); the same code serves ApplyWave, ComplexHomotopy, SmoothedVectorizedHomotopy.
**Example**
```python
self.play(Homotopy(lambda x, y, z, t: (x, y + t, z), VectorizedPoint(ORIGIN)))
```
**How it was checked**: read both sides.
**Fix**: after the loop, map every point not covered by a complete 4-group (and every point when `pts.size() < 4`) with `function(p, a)`.
**Status**: fixed (points outside complete groups of 4 are mapped with the function)

### ApplyWave and Circumscribe use the all-points box where Manim uses anchors (low)
**Manim**: `indication.py:412-413`: `get_left()[0]`, `get_right()[0]` use `get_points_defining_boundary` (anchors only, `vectorized_mobject.py:1791-1795`). In Circumscribe the frame is sized with `width`/`height` (all points, `length_over_dim`) but centred with `move_to(mobject)` / `surround` (anchor centre).
**Ours**: `animation.cpp:631-632` (`bounding_box(lo, hi)` without `anchors_only`); `animation.cpp:309` for the Circumscribe centre. Note `VMobject::width()` is all-points in both, so the Circumscribe sizes are right.
**Example**
```python
self.play(ApplyWave(Text('gQ@')))
self.play(Circumscribe(Text('gQ@'), Circle))
```
**How it was checked**: read both sides.
**Fix**: use `bounding_box(lo, hi, true)` for x_min/x_max in ApplyWave and for the centre in Circumscribe (size from the all-points box, centre from `get_center()`).
**Status**: fixed (ApplyWave x_min / x_max from the anchors; Circumscribe sizes from all points, centre from get_center())

### Wiggle uses a fixed start centre (low)
**Manim**: `indication.py:543-568`: `get_scale_about_point` and `get_rotate_about_point` read `self.mobject.get_center()` anew for every family member inside `interpolate_submobject`; members processed earlier are already scaled/rotated, later ones still hold the previous frame.
**Ours**: `animation.cpp:360-372`: one centre from `starting` for all members.
**Example**
```python
self.play(Wiggle(Text('Hello World')))
```
**How it was checked**: read both sides; the size of the effect was not measured (sub-pixel to a few pixels expected).
**Fix**: in the loop compute `cs`/`cr` from `mobject->get_center()` at each member (and after the scale for the rotation), without reading `starting`.
**Status**: fixed (the scale and rotate centres are read from the live mobject for every member; members not yet processed hold the state at the start of the animation, not the previous frame, because frames are stateless)

### FocusOn evaluates a Mobject focus point once (low)
**Manim**: `indication.py:118-122`: the target dot has `add_updater(lambda d: d.move_to(self.focus_point))`. `Transform.get_all_mobjects` (`transform.py:225-231`) includes `target_copy`, which `Animation.update_mobjects` updates each frame, so the spotlight follows a moving focus mobject.
**Ours**: `animation.cpp:682-693`, `registry.cpp:3502-3506` (`point_of` gives a fixed Vec3).
**Example**
```python
self.play(FocusOn(dot), dot.animate.shift(RIGHT*3), run_time=2)
```
**How it was checked**: read both sides.
**Fix**: let FocusOn keep a `MobPtr` and re-read its centre in `interpolate`.
**Status**: fixed (FocusOn keeps the Mobject and the target dot follows its centre)

### Manim's own Indications scene is kept as Python (low)
**Manim**: `indication.py:5-27` docstring (class references in a list, `__name__`, `is` tests).
**Ours**: `python_import.cpp` unrolling does not substitute class references.
**Example**
```python
indications = [ApplyWave, Circumscribe, Flash]
names = [Tex(i.__name__).scale(3) for i in indications]
```
**How it was checked**: reproduced with a trimmed version: 0 objects, `kept as Python: self.add(Tex(ApplyWave.__name__).scale(3))` and `a block the editor cannot unroll`.
**Fix**: support `X.__name__` and `A is B` between known class names in the unroller; rare pattern, lowest priority.
**Status**: fixed (X.__name__ of a Manim class is the string, `A is B` between classes is decided; the docstring scene imports without code steps)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Indicate (target, there_and_back, colour); Flash (lines, radius, rotation, stroke width, per-line timing, group linear); ShowPassingFlash (bounds, remover/introducer); ShowPassingFlashWithThinningStrokeWidth; FocusOn (start dot, run_time 2, remover, defaults); ApplyWave (wave function, phases, ripples, run_time 2); Wiggle (defaults, order scale then rotate, wiggle function); Circumscribe (rectangle, circle radius and buff, fade variants, run_time/2, reverse direction); Blink; Homotopy (handle trick, run_time 3, about ORIGIN); SmoothedVectorizedHomotopy; ComplexHomotopy; PhaseFlow stepping; MoveAlongPath (point_from_proportion(rate_func)); Rotating defaults and about_edge; Rotate defaults, axis and about_point; positional order of Flash, Rotating, Wiggle, ApplyWave, Blink, FocusOn, ShowPassingFlash, Rotate, Homotopy, PhaseFlow, ComplexHomotopy. The second reader additionally confirmed `Animation.suspend_mobject_updating` defaults (True) for the other classes and that `VMobject::width()` matches Manim's all-points `length_over_dim`.

## Not compared
No pixel comparison with Python Manim (not installed). ShowPassingFlash on filled or multi-member mobjects; Succession/AnimationGroup internals; Create/Uncreate/FadeIn/FadeOut inside Circumscribe; `to_python` export of these classes; PhaseFlow at non-integer frame times or other fps; Rotate/Rotating on 3D mobjects with non-OUT axes; custom lambda `wave_func`; `apply_function_kwargs` of Homotopy; the remover parameter of ShowPassingFlashWithThinningStrokeWidth. The picture for Rotate about_edge was not rendered by the second reader.
