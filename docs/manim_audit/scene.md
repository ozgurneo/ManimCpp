# scene: scene/scene.py, scene/section.py

The scene logic of Manim 0.22.1 (Scene.add / remove / play / wait, compile_animations, restructure_mobjects, sections) was compared with `src/model/project.cpp` (evaluate, to_python), `src/model/python_import.cpp` (statement, play_statement) and `src/core/animation.cpp` (Scene, Animation::setup_scene). The first reader listed 14 differences. All 14 are confirmed (4 high, 4 medium, 6 low after correction); none refuted, none uncertain. Findings 1, 2, 3, 5, 6, 7 and 9 were reproduced with the built program (scripts and output in `scratchpad/audit/scene-verify/`); the others were tied to lines on both sides. No Manim reference could be rendered (Python Manim is not installed).

## Confirmed

### self.add(b, a) draw order is lost (high)
**Manim** (scene/scene.py Scene.add): objects are appended in call order, so `a` ends on top.
**Ours** (python_import.cpp statement, `add` branch; project.cpp build loop): only `add_at_start = true` is set; `build` adds in `p.objects` order, so the last defined is on top.
**Example**
```python
a = Square(color=RED, fill_opacity=1).shift(LEFT*0.5)
b = Square(color=BLUE, fill_opacity=1).shift(RIGHT*0.5)
self.add(b, a); self.wait(0.5)   # Manim: red on top; ours: blue on top
```
**How it was checked** Imported and rendered frame 0.4: blue covers red (reproduced).
**Fix** Store the add order (e.g. an `add_order` integer on the object, or a leading Add step with zero time) and have `build` / evaluate add the start objects sorted by it; keep to_python emitting `self.add(...)` in that order.
**Status**: fixed (the importer records the add order; build adds the start objects in that order)

### self.mobjects idioms are kept as Python (high)
**Manim** (Scene.mobjects): the live top-level list; `self.play(*[FadeOut(m) for m in self.mobjects])` fades everything for 1 s and removes it.
**Ours** (python_import.cpp statement / play_statement): `self.mobjects` is not resolved; the step is a Code step.
**Example**
```python
self.play(Create(a), Create(b))
self.play(*[FadeOut(m) for m in self.mobjects])
self.wait(0.5)
```
**How it was checked** Import prints "kept as Python"; `info` shows the code step with dur 0.00 and total 1.50 s (Manim 2.5 s). Reproduced.
**Fix** In the importer, track the names of objects currently in the scene (add / play-introduced / removed) and expand `self.mobjects` (in `*self.mobjects`, comprehensions over it, `Group(*self.mobjects)`, `self.remove(*self.mobjects)`) to that ordered list of ids; the step then needs no new engine feature.
**Status**: fixed (the importer expands self.mobjects to the objects in the scene at that point)

### A member of a group in the scene cannot be removed or faded out alone (high)
**Manim** (Scene.remove -> restructure_mobjects / get_restructured_mobject_list): the group is dissolved at its place, the removed member dropped, siblings stay at top level. Remover animations end with `scene.remove(mobject)`.
**Ours** (animation.cpp `Scene::remove`, `clean_up_from_scene`): erases only the exact top-level pointer. After FadeOut the mobject is restored (`restore_on_remove`) and, still inside the group, drawn at full opacity.
**Example**
```python
g = VGroup(a, b); self.add(g)
self.play(FadeOut(a)); self.wait(0.5)   # Manim: only b; ours: a and b
```
**How it was checked** Frame at t=2.4 shows both squares (reproduced). Same code path for `self.remove(a)`.
**Fix** Make `Scene::remove` recursive like `get_restructured_mobject_list`: for each top-level entry that is the target skip it, if the target is in its family replace the entry by the recursive result over its submobjects (the group object itself disappears from the scene list, siblings stay in place).
**Status**: fixed (family-aware Scene::remove)

### self.play(..., lag_ratio=r) becomes a staggered group (high)
**Manim** (compile_animations): `setattr(animation, "lag_ratio", r)` on each animation; all start together, the step lasts max(run_time); only the internal stagger of each animation (e.g. FadeIn of a VGroup) changes.
**Ours** (python_import.cpp play_statement, `st.lag_ratio`; project.cpp `lagged`): several animations are wrapped in an AnimationGroup and staggered; with one animation the value is dropped; to_python writes `LaggedStart(...)`.
**Example**
```python
self.play(FadeIn(a), FadeIn(b), lag_ratio=0.5)       # Manim 1.0 s; ours 1.5 s
self.play(FadeIn(VGroup(*dots)), lag_ratio=0.5)      # Manim staggers the dots; ours not
```
**How it was checked** `info` shows dur 1.50 and the export contains `LaggedStart(FadeIn(a), FadeIn(b), lag_ratio=0.5)` (reproduced).
**Fix** In `play_statement` separate the play-level `lag_ratio` from the `LaggedStart(...)` / `AnimationGroup(...)` case: for a plain play write it into each animation's params (`lag_ratio`), leave `st.lag_ratio` for the explicit group forms only.
**Status**: fixed (play-level lag_ratio goes to each animation, no LaggedStart)

### Introducer animations re-add a mobject already in the scene (medium)
**Manim** (animation.py `_setup_scene`): adds only if introducer AND mobject not in `get_mobject_family_members()`.
**Ours** (animation.cpp `Animation::setup_scene`): `if (introducer || !s.in_family(...)) s.add(mobject)`; `add` removes and re-appends, so the mobject jumps to the front.
**Example**
```python
self.add(a, b); self.play(FadeIn(a))   # Manim: b stays above a; ours: a above b
```
**How it was checked** Read both sides; the `||` against Manim's `and` is unambiguous.
**Fix** `if (!s.in_family(mobject.get())) s.add(mobject);` for introducers, and keep the non-introducer rule (which is the same condition).
**Status**: fixed (Animation::setup_scene adds only when the mobject is not in the scene family; test in tests/test_core.cpp)

### Keyword arguments inside LaggedStart / AnimationGroup go to every child (medium)
**Manim** (composition.py AnimationGroup.__init__): `rate_func`, `run_time`, `lag_ratio` belong to the group (default group rate_func is linear); the children keep their own.
**Ours** (python_import.cpp play_statement, `shared` loop): every non-run_time/lag_ratio keyword is written into each child.
**Example**
```python
self.play(LaggedStart(FadeOut(a), FadeOut(b), rate_func=smooth, lag_ratio=0.5))
```
**How it was checked** The round trip shows `rate_func=rate_functions.smooth` inside each FadeOut and a group without rate_func (so linear). Reproduced. The effect is a different motion curve for the group.
**Fix** Keep two keyword lists: those after `LaggedStart(` / `AnimationGroup(` go into a new step field (`group_rate_func`, applied to the AnimationGroup in evaluate and written back by to_python); only the ones in `self.play(...)` itself go to the children (which is Manim's setattr).
**Status**: fixed (Step::group_rate_func holds the group's rate_func, other group keywords are reported as ignored)

### pause, wait(frozen_frame / stop_condition), wait_until are zero-length Python steps (medium)
**Manim** (Scene.wait / pause / wait_until): each plays a Wait of `duration` (pause 2 -> 2 s, wait_until -> up to max_time).
**Ours** (python_import.cpp statement): `wait` accepts one positional number or `duration=`; `pause` and `wait_until` are not in the handled list; kept as Code with duration 0.
**Example**
```python
self.pause(2); self.wait(1, frozen_frame=False)
```
**How it was checked** Import prints "kept as Python" for both; `info` shows total 2.50 instead of 5.5 for the full script. Reproduced.
**Fix** Handle `pause(d)` as a Wait step (frozen: no updaters), `wait(d, frozen_frame=...)` as a Wait with a `frozen_frame` flag, `wait_until(cond, max_time=m)` as a Wait of m (stop_condition cannot be evaluated; at least keep the time and warn).
**Status**: fixed (pause / wait(frozen_frame=) / wait_until are Wait steps; Step::frozen_frame stops the updaters; wait_until waits max_time and says so)

### Scene methods that change the picture are not ported (medium)
**Manim** (scene.py): `clear`, `bring_to_back`, `add_foreground_mobject(s)`, `remove_foreground_mobject(s)`, `replace`, scene `add_updater`.
**Ours**: kept as zero-time Code steps; `Scene` has `replace` but the importer never emits it; foreground exists only for ZoomedScene.
**Example**
```python
self.add(bg, title); self.bring_to_back(bg)
self.add_foreground_mobject(label); self.clear(); self.replace(a, b)
```
**How it was checked** Read the importer (only add/remove/wait/play are handled); the imports show "kept as Python".
**Fix** Add step kinds (or Call methods on the scene) for these in `python_import.cpp` statement and `evaluate`: bring_to_back = remove + insert at index 0, clear = empty the scene, replace -> `Scene::replace`, foreground = the existing `foreground` list in evaluate.
**Status**: fixed (clear, bring_to_back, bring_to_front, add/remove_foreground_mobject(s), replace are Add / Remove steps with a method; self.add_updater(lambda dt: obj.method(...)) becomes an updater of obj, other scene updaters stay Python)

### Valid Scene methods are reported as typos (low)
**Manim**: `remove_foreground_mobjects`, `replace`, `get_top_level_mobjects`, `update_self`... exist.
**Ours** (python_import.cpp `known` list): lacks them, so `closest()` suggests another name.
**Example** `self.remove_foreground_mobjects(a)`
**How it was checked** Import prints "Scene has no attribute 'remove_foreground_mobjects'. Did you mean 'remove_foreground_mobject'?" (reproduced).
**Fix** Add the missing Scene method names to `known`.
**Status**: fixed (the known list holds every Scene method)

### Step durations are not quantised to frames (low)
**Manim** (scene.py get_time_progression; cairo_renderer.py freeze_current_frame): play lasts ceil(run_time*fps) frames, a static wait `int(duration*fps)`, minimum one frame for a play; the next step starts on a frame boundary.
**Ours** (project.cpp `cursor += dur`; tasks.cpp ceil of the total): continuous time.
**Example** `config.frame_rate = 15`; `self.play(a.animate.shift(UP), run_time=0.5); self.wait(0.5)`
**How it was checked** Read both sides only; the visible effect is up to one frame of timing and a different total frame count. Impact lowered from medium to low.
**Fix** Optionally round each step's duration in the render/export path (not in evaluate's time axis) to the frame count Manim would use.
**Status**: fixed (the video export writes ceil(run_time * fps) frames per play (at least one) and int(duration * fps) per static wait, every step starting on a frame boundary (EvalInfo::step_frames); the editor time axis stays continuous)

### A wait runs updaters that Manim would not (low)
**Manim** (scene.py should_update_mobjects): the wait is frozen unless a time-based updater (has_time_based_updater, i.e. takes `dt`), scene updater, always_update_mobjects or stop_condition exists; always_redraw updaters take no dt.
**Ours** (project.cpp stepping / step_frames): every updater runs on every frame of a wait; no time-based test exists in src/.
**Example**
```python
t = ValueTracker(0); dot = always_redraw(lambda: Dot(RIGHT*t.get_value()))
self.add(dot); t.set_value(2); self.wait(2)   # Manim: dot stays at 0
```
**How it was checked** Source on both sides; matches the first reader's render.
**Fix** In the Wait branch call `step_frames` only if some updater in the scene family is time-based (record whether the updater takes dt) or the wait has a stop_condition; else skip.
**Status**: fixed (a wait is a static frame unless a scene updater takes dt, frozen_frame=False, a stop_condition (Step::stop_condition) or AnimatedBoundary exists; a static wait does not even run the final update_mobjects(0))

### AnimationGroup / LaggedStart / Succession add their Group to the scene (low)
**Manim** (add_mobjects_from_animations + composition.py): the group's mobjects (non-introducers) are removed and re-appended as one Group.
**Ours** (animation.cpp AnimationGroup::setup_scene): children only; those already in the scene keep their place.
**Example** `self.add(a, b, c); self.play(LaggedStart(a.animate.shift(UP), c.animate.shift(UP)))` (b changes from between to below).
**How it was checked** Read both sides.
**Fix** In project.cpp before `begin`, for a group animation move the non-introducer mobjects to the end of `scene.mobjects` in animation order.
**Status**: fixed (AnimationGroup::add_to_scene adds Group(*non-introducer mobjects, last occurrence kept) for LaggedStart / AnimationGroup / Succession)

### Order of adding within one play() (low)
**Manim** (play -> compile + add_mobjects_from_animations, then begin_animations): all non-introducers are added first, introducers during begin.
**Ours** (project.cpp `for a: setup_scene; begin`): list order.
**Example** `self.play(FadeIn(a), Transform(c, d))`, c not in the scene.
**How it was checked** Read both sides.
**Fix** Run `setup_scene` for the non-introducers of all animations first, then the introducers while beginning.
**Status**: fixed (project.cpp runs add_to_scene (add_mobjects_from_animations) for every animation before setup_scene + begin)

### next_section(skip_animations=True) and play(subcaption=...) (low)
**Manim** (cairo_renderer.py update_skipping_status; scene.py play signature): a skipped section writes no frames; `subcaption*` are play parameters, never set on animations.
**Ours**: next_section is kept as Python; `subcaption` goes into every animation's extra kwargs and the export writes `a.animate(subcaption="hello").shift(UP)` (invalid in Manim).
**Example** `self.play(a.animate.shift(UP), subcaption="hello")`
**How it was checked** The Python export of the imported project contains `self.play(a.animate(subcaption="hello").shift(UP))` (reproduced).
**Fix** In `play_statement` drop `subcaption`, `subcaption_duration`, `subcaption_offset` (note in the import report); optionally honour `skip_animations` by leaving the section out of the render.
**Status**: fixed (subcaption, subcaption_duration and subcaption_offset are dropped by the importer; next_section(skip_animations=True) stays Python code)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- Scene.add for the mobject itself (remove, re-append, a group absorbs its members); bring_to_front mapped to add.
- Non-introducer rule of add_mobjects_from_animations (added only if not in the scene family).
- Per-frame order: animation.update_mobjects, interpolate, scene updaters; dt = 0 on the first frame.
- Default wait 1 s; run_time kwarg applied to each animation; step time = max run_time; Add/Remove steps instantaneous.
- Section class (output only), add_sound (output only), update_to_time alpha clipping.

## Not compared
- get_moving_mobjects / static-image caching and renderer foreground order.
- Scene.interact / embed / OpenGL paths, key and mouse handlers.
- Updater suspension inside Animation.begin for nested groups.
- to_python round trip of Add/Remove with parts (`tex[0]`).
- `play(Add(...))` alone (Manim raises on run_time 0).
- The importer's handling of the rest of the Scene API (add_subcaption text).
