# three-d-camera-scene: camera/three_d_camera.py, scene/three_d_scene.py

Compared Manim 0.22.1 `ThreeDCamera` and `ThreeDScene` / `SpecialThreeDScene` (plus the `Scene.play` static/moving split they depend on) with `src/core/renderer.*`, `src/model/project.cpp` (camera steps) and `src/model/python_import.cpp` (camera statements). The second reader checked the first reader's 10 findings: 10 confirmed, 0 uncertain, 0 refuted. The importer and `info` output were reproduced for the missing-method findings (script `three-d-camera-scene-verify/a.py` in the scratchpad); the timing and ordering findings are tied to lines on both sides. No extra differences were added.

## Confirmed

### set_shade_in_3d() and set_sheen() are not native methods (high)
**Manim** (`mobject/types/vectorized_mobject.py:787` `set_shade_in_3d`, `:717` `set_sheen`; `camera/three_d_camera.py:106-150`): `set_shade_in_3d` sets `shade_in_3d` on the whole family (and `z_index_group` with `z_index_as_group`). That makes the shape take part in depth sorting and in the lighting of `modified_rgbas`. `set_sheen` adds the gradient's second colour.
**Ours** (`src/model/registry.cpp` `native_methods`, line 2285 onwards: no entry; `VMobject::shade_in_3d` / `sheen_factor` are only set in `src/core/three_d.cpp`): the importer keeps the whole assignment as Python code.
**Example**
```python
c = Circle().set_shade_in_3d(True)
sq = Square(fill_opacity=1).set_sheen(0.3, UL)
self.add(c, sq)
```
**How it was checked**: ran `manimcpp import`: "0 objects", `c` and `sq` kept as Python (".set_shade_in_3d() is not available in the editor"), and `self.add(c, sq)` is kept too ("objects the editor does not know"). Manim's source is unambiguous.
**Fix**: add `set_shade_in_3d(value=True, z_index_as_group=False)` (family recursion; set `z_index_group` if the flag is true, if the field exists) and `set_sheen(factor, direction=UL)` to `native_methods()`, writing `VMobject::shade_in_3d` and `sheen_factor` / `sheen_direction` (use Manim's `set_sheen` for the family and the gradient points). The renderer already honours both fields.

**Status**: fixed (native methods; `set_sheen` also draws the two-colour gradient in a plain 2D scene along sheen_direction, as Manim does)

### Static/moving split of Scene.play is not modelled (medium)
**Manim** (`scene/scene.py:925-994` `get_moving_mobjects` / `get_moving_and_static_mobjects`, `:1360-1373` `begin_animations`; `renderer/cairo_renderer.py:126` `save_static_frame_data`, `:139-175` `update_frame`; `scene/three_d_scene.py:312` `ThreeDScene.get_moving_mobjects`): in a play, every mobject from the first one that is animated (or has updaters, or is foreground) in scene order is "moving". The rest is "static" and is rendered once, sorted among itself. `ThreeDCamera.get_mobjects_to_display` sorts only the list it gets, so the moving set is sorted separately and drawn over the static image. `ThreeDScene` returns all mobjects as moving only when a camera tracker or `_frame_center` is animated. A frozen (static) wait uses the full list.
**Ours** (`src/core/renderer.cpp:251-262` `render_3d`): one stable sort over everything in every frame.
**Example**
```python
self.set_camera_orientation(phi=70*DEGREES, theta=-45*DEGREES)
front = Cube().shift(2*OUT); back = Sphere().shift(-2*OUT)
self.add(front, back)
self.play(back.animate.shift(RIGHT), run_time=2)  # Manim draws back over front
```
**How it was checked**: read both sides; `grep` of `src/` finds no static/moving notion. The effect needs a play that animates a later mobject while a shaded earlier one overlaps it from the other side in depth, so it is a rare picture, but a real one. Impact kept at medium.
**Fix**: in `evaluate`/`render_3d`, give the renderer the list of "moving" mobjects of the current play step (first animated mobject in scene order onwards, per `get_moving_mobjects`; everything when a camera tracker moves) and draw the static part first, sorted alone, then the moving part, sorted alone. Outside of a play step (frozen wait, between steps) keep the full sort.

**Status**: fixed (`Camera3D::moving_from`: the first animated / updating / foreground mobject and everything after it is drawn over the static part, each part sorted on its own; a moving camera or ambient rotation redraws everything with one sort)

### move_camera with rate_func (or any other play keyword) becomes Python code (medium)
**Manim** (`scene/three_d_scene.py:211-310`): `**kwargs` go to `self.play`, so `rate_func`, `lag_ratio` etc. apply to the tracker animations.
**Ours** (`src/model/python_import.cpp:1163-1222` `camera_statement`: `rate_func` is not in `order`; `Step` has no `rate_func`, `project.h:55-72`; `camera_step` uses `smooth` at `project.cpp:457/502`).
**Example**: `self.move_camera(phi=60*DEGREES, theta=-30*DEGREES, rate_func=linear, run_time=2)`
**How it was checked**: reproduced: "kept as Python ... ('rate_func' is not supported here)", step takes 0 s.
**Fix**: accept `rate_func` (and `lag_ratio` is irrelevant for one-by-one trackers, but Manim passes it to the group) in `camera_statement`, store it in the step, and evaluate `rate_func_by_name(...)` instead of `smooth` in `evaluate`.

**Status**: fixed (`Step::rate_func`, also given to the added animations; exported as `rate_func=rate_functions.X`)

### add_fixed_orientation_mobjects with use_static_center_func / center_func (medium)
**Manim** (`scene/three_d_scene.py:330` and `camera/three_d_camera.py:336-366`): the call adds the mobjects to the scene and registers a centre function: the live `get_center` by default, the centre at call time with `use_static_center_func=True`, or `center_func`.
**Ours** (`python_import.cpp:1169-1172` requires every argument to be a known object id; `project.cpp:330-335` and `renderer.cpp:~233` use the live centre).
**Example**: `self.add_fixed_orientation_mobjects(label, use_static_center_func=True)`
**How it was checked**: reproduced: kept as Python, "objects the editor does not know"; the object is neither added nor fixed.
**Fix**: in `camera_statement` split off the keywords; store `use_static_center_func` in the step params; in `camera_step` snapshot `mob->get_center()` into a per-mobject static centre and have `collect_3d` use it (new `VMobject` optional field). `center_func` (a lambda) can use `Lambda` from `expr.*`.

**Status**: fixed (`use_static_center_func=True` snapshots the centre, a `center_func` lambda that gives a constant point is evaluated once; a lambda that reads moving objects is still Python)

### Camera attributes used directly (trackers, set_zoom, light_source) (medium)
**Manim** (`camera/three_d_camera.py:71-100, 178-250`): `phi_tracker` etc. are `ValueTracker`s that can be animated; `set_zoom`, `set_phi`... are plain setters; `light_source` is a movable `Point` (the example in the `ThreeDScene` docs moves it).
**Ours** (`project.cpp:34-38` `camera_methods()`; `renderer.h:19` `Camera3D::light_source` is never changed).
**Example**
```python
self.camera.light_source.move_to(3*IN)
self.play(self.camera.zoom_tracker.animate.set_value(2), run_time=2)
```
**How it was checked**: reproduced: both are kept as Python ("self.camera.zoom_tracker.animate.set_value is not a Manim animation class"); the play takes no time.
**Fix**: in the importer map `self.camera.<x>_tracker.animate.set_value(v)` to a `move_camera` Camera step on `<x>` (with the play's `run_time` / `rate_func`), `self.camera.set_<x>(v)` to `set_camera_orientation(<x>=v)`, and add a `light_source` field to the Camera step (`move_to`) that writes `cam.light_source`.

**Status**: fixed (`self.camera.<x>_tracker.animate.set_value(v)` becomes a move_camera step with the play's run_time / rate_func, `self.camera.set_<x>(v)` and `<x>_tracker.set_value(v)` set_camera_orientation, `self.camera.light_source.move_to / shift` the new `light_source.*` camera methods; animating the light source is not done)

### set_to_default_angled_camera_orientation() is not a Camera step (medium)
**Manim** (`scene/three_d_scene.py:419`): `set_camera_orientation(phi=70*DEGREES, theta=-135*DEGREES, **kwargs)`.
**Ours**: `project.cpp:34-38` has no entry.
**Example**: `self.set_to_default_angled_camera_orientation()`
**How it was checked**: reproduced, kept as Python; the camera stays at the previous orientation.
**Fix**: add it to `camera_methods()`, with the importer applying defaults phi=70 deg, theta=-135 deg and the keyword overrides, as a `set_camera_orientation` step.

**Status**: fixed (a set_camera_orientation step with phi=70 deg, theta=-135 deg, keywords override)

### SpecialThreeDScene helpers and exponential projection (low)
**Manim** (`scene/three_d_scene.py:437-544`, `camera/three_d_camera.py:328-335`): `get_axes`, `get_sphere`, `set_camera_to_default_position` (phi 70 deg, theta -110 deg) and `exponential_projection=True` in the camera config (factor `exp(z/d)` for z >= 0).
**Ours**: `python_import.cpp:3472` recognises the class by the substring `ThreeDScene` (so `SpecialThreeDScene` is treated as 3D), but the helper methods are kept as Python and `Camera3D::project` (`renderer.cpp:33-39`) has only the perspective factor.
**Example**: `axes = self.get_axes(); sphere = self.get_sphere(); self.set_camera_to_default_position()`
**How it was checked**: read both sides; the importer behaviour is the first reader's reproduction and matches the code (`get_axes` is not in any registry or importer table).
**Fix**: add an `exponential_projection` flag to `Camera3D` (set when the class is `SpecialThreeDScene`), implement the branch in `project`, and add the three helpers as importer expansions.

**Status**: fixed in part (`SpecialThreeDScene` sets `exponential_projection`; `self.get_sphere(**kw)`, `self.set_camera_to_default_position()` and `self.get_axes()` are expanded by the importer; `get_axes` does not cut the axes at radius 1 into shaded pieces nor add the tick points)

### Ambient and 3D-illusion rotation integrate the whole step duration (low)
**Manim** (`scene/scene.py:1714-1722` `update_to_time`; `scene/three_d_scene.py:102-202`): the frames of a play are at t = 0 .. run_time - 1/fps, the first with dt = 0, and the end-of-play update is `update_mobjects(dt=0)` (the code path in `finish_animations`), so the tracker integrates `run_time - 1/fps`.
**Ours** (`project.cpp:338-346` `camera_time`, called at `:525` with the whole step): integrates `run_time`. The same file already subtracts a frame for the `time_updater` objects (`timed_steps`).
**Example**: `self.begin_ambient_camera_rotation(rate=0.5)` then ten `self.wait(1)`: ours ends ten frames of rotation ahead.
**How it was checked**: read both sides.
**Fix**: pass `max(0, elapsed - 1/fps)` for completed timed steps (as for `timed_steps`), using the same fps source; the illusion phase likewise.

**Status**: fixed (a finished step integrates run_time - 1/fps; the illusion has separate theta / phi trackers)

### Ambient rotation keeps running during a move_camera of the same angle (low)
**Manim** (`animation/animation.py:206-213`, `begin` calls `mobject.suspend_updating()` for the animated tracker): while `move_camera(theta=X)` runs, theta's ambient updater is suspended, so theta ends exactly at X.
**Ours** (`project.cpp:296-306`, `:525`): `camera_step` lerps and `camera_time` adds `rate * elapsed` to the same field.
**Example**
```python
self.begin_ambient_camera_rotation(rate=0.3)
self.wait(1)
self.move_camera(theta=-45*DEGREES, run_time=2)  # Manim: -45 deg; ours: 0.6 rad further
```
**How it was checked**: read both sides. It applies only to the fields named in the move (the others keep rotating, as in ours).
**Fix**: in `camera_time` skip the ambient/illusion contribution to a field during a `move_camera` step that sets that field.

**Status**: fixed (a tracker that a move_camera animates is skipped by the ambient and illusion rotation while it runs)

### Camera step details (low)
**Manim** (`scene/three_d_scene.py:102-157`, `:55-100`; `camera/camera.py:1212`): `about.lower()`; each `begin_ambient` adds an updater (rates add); `stop_ambient_camera_rotation` clears all updaters of that tracker (the illusion's theta updater too); `frame_center` may be a Mobject; if any point is non-finite all points become one zero point.
**Ours** (`project.cpp:298, 303, 307-308`; `python_import.cpp:1198-1201`; `renderer.cpp:266`): `about` as given (`"PHI"` is ignored); `ambient[about] = rate` replaces; stop only erases `ambient`; `frame_center=obj` is kept as Python; non-finite coordinates are zeroed per coordinate.
**Example**: `self.begin_ambient_camera_rotation(rate=0.1, about="PHI")`; `self.set_camera_orientation(frame_center=sphere)`
**How it was checked**: read both sides.
**Fix**: lower-case `about` in the importer; `ambient[about] += rate`; in the stop branch also clear `illusion.on` when `about` is theta (or phi); accept an object id for `frame_center` and use its centre; in `render_3d`, replace all points by one zero point if any is non-finite.

**Status**: fixed (`about` lower-cased, rates add, stop clears the illusion updater of that tracker, `frame_center=<object>` uses its centre, one non-finite point makes all points one zero point; a wait with ambient rotation is a dynamic wait)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- Rotation matrix (Rz(-theta-90 deg), Rx(-phi), Rz(gamma)), perspective projection (`d/(d-z)`, 1e6 behind the camera, zoom on x and y), frame_center subtracted twice for projected and once for fixed-in-frame points, default camera values and light source.
- Depth key (shaded only, rotated centre, z_index first, stable, others infinite), shading (normals, `get_shaded_rgb`, start/end corners, gradient, sheen).
- Fixed-orientation offset, fixed-in-frame priority, `set_camera_orientation` / `move_camera` argument order, smooth interpolation, `run_time` 1 s, `added_anims`.
- Ambient rotation formulas and default rate 0.02, the 3D-illusion formulas, add_/remove_ fixed methods (remove does not remove the mobject).
- `SpecialThreeDScene` is recognised as 3D by name; the second reader also confirmed `stop_3dillusion_camera_rotation` stops both trackers as ours does.

## Not compared
- Pixel output against real Manim (not installed).
- `src/core/three_d.cpp` geometry (Surface, Sphere, Cube...).
- `get_moving_mobjects` for ZoomedScene / MovingCameraScene.
- User subclass camera configuration (`camera_class`, `camera_config`, `ThreeDScene.__init__` parameters).
- `Scene.play` bookkeeping beyond the static/moving split.
- Nested fixed-orientation mobjects (the inner centre function wins in Manim, the outer here).
- `to_python` of Camera steps beyond reading the code.
