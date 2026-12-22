# moving-zoomed-camera: camera/moving_camera.py, camera/multi_camera.py, camera/mapping_camera.py, scene/moving_camera_scene.py, scene/zoomed_scene.py, scene/vector_space_scene.py

The second reader checked the 11 differences of the first reader against the Manim 0.22.1 source and our code, and reproduced the importer ones with `manimcpp import` / `info` / `python`. Result: 10 confirmed (impact corrected for some), 0 uncertain, 1 refuted (foreground ordering). No extra differences were added.

## Confirmed

### auto_zoom(single mobject or group) is never imported (high)
**Manim** camera/moving_camera.py:187-243, `_get_bounding_box` loops `for m in mobjects`; Mobject.__iter__ (mobject/mobject.py:2649) yields the mobject itself (if it has points) then its submobjects, so `auto_zoom(s)` and `auto_zoom(group)` work.
**Ours** python_import.cpp:831-836 (`PK::MobjectList` accepts only a list literal), registry.cpp:3048.
**Example**
```python
self.play(self.camera.auto_zoom(s))
self.play(self.camera.auto_zoom(g, margin=1))
```
**How it was checked** Imported `d.py` (separate lines, so `s`, `g` are known objects): both plays are "kept as Python ... cannot read s for mobjects", `info` shows Total 1.00 s for three plays (the list form is the only one that converts); the kept plays are 0-second code steps, so every later time shifts.
**Fix** In `to_param_json` `PK::MobjectList`, also accept a single `Ident` (emit the string; the registry builder already has a single-id path) and `x[i]` / `Group(...)` forms where they resolve to an object id.
**Status**: fixed (a single object name for `mobjects` is read as a list of one; the `x[i]` / Group(...) forms are still kept as Python)

### auto_zoom(animate=False) not supported natively (medium)
**Manim** moving_camera.py:238, `m_target = self.frame` when animate is False: frame changes immediately.
**Ours** registry.cpp:3048 (no `animate` parameter, animation only); python_import.cpp:2456.
**Example** `self.camera.auto_zoom(s, animate=False)`
**How it was checked** Imported: "kept as Python: frame.auto_zoom(s, animate=False)"; no camera change in the preview.
**Fix** Import it as a zero-duration step: a `set` / `move_to` on the CameraFrame computed with the same formula (or an `Animate` with run_time 0).
**Status**: fixed (a method of the frame: with animate=False the frame changes at once as a Call step; animate=True stays the animation)

### Kept-as-Python text rewrites `self.camera.auto_zoom` to `frame.auto_zoom` (medium)
**Manim** auto_zoom is a method of the camera (moving_camera.py:187), not of the frame.
**Ours** python_import.cpp:2456-2468, `reads` table maps `auto_zoom` to `.auto_zoom` on `frame_id_`.
**Example** `self.play(self.camera.auto_zoom(g))`
**How it was checked** `manimcpp python a.json` prints `self.play(frame.auto_zoom(s))` and `frame.auto_zoom(s, animate=False)`; Mobject has no `auto_zoom`, so Manim raises AttributeError.
**Fix** Remove the `auto_zoom` entry from `reads` (keep `self.camera.auto_zoom` untouched in code steps), or map it to `self.camera.auto_zoom`.
**Status**: fixed (text kept as Python gets `self.camera.auto_zoom(` back)

### activate_zooming(animate=True): display visible during the zoom-in (medium)
**Manim** zoomed_scene.py:139-156: `add_image_mobject_from_camera` only registers the display with the camera; `play(zoom_in)` adds only the frame, `play(pop_out)` adds the display, and only then both go to the foreground.
**Ours** project.cpp:309-322, the `activate_zooming` camera step adds frame and display at once; the importer puts that step before the two plays (`info` of b.py: camera step at 0.00, plays 0-2 and 2-3).
**Example**
```python
self.activate_zooming(animate=True)
self.wait()
```
**How it was checked** Read both sides; the step order is shown by `info b.json`. The first reader also rendered t=1.0 and saw the display.
**Fix** For animate=True, emit the step so that the frame is added at the start of the zoom-in play and the display only at the pop-out play (or let the camera step add only `view_of` registration and leave adding to the plays).
**Status**: fixed (the camera step only registers the display and makes both foreground mobjects; the frame comes with the zoom-in play, the display with the pop-out play; the export is again activate_zooming(animate=True) without the two plays)

### Scenes VectorScene / LinearTransformationScene silently become an empty Scene (medium)
**Manim** scene/vector_space_scene.py: `setup()` builds plane, basis vectors, and the helper methods (`add_vector`, `apply_matrix`, `add_plane`...) make the content.
**Ours** nothing in src/model; `to_python` always writes `class S(Scene)`.
**Example**
```python
class S(LinearTransformationScene):
    def construct(self):
        self.apply_matrix([[1,2],[2,1]]); self.wait()
```
**How it was checked** Imported `c.py`: 0 objects, one code step, total 0.00 s, no warning about the scene class; `manimcpp python c.json` writes `class S(Scene)` (AttributeError on `apply_matrix`).
**Fix** At least warn on import and keep the base class name in `to_python` for unsupported scene classes; full port is a separate task.
**Status**: fixed (the importer warns and the project keeps `scene_base`, so the export writes `class S(LinearTransformationScene)`; setup() and the helper methods are still not ported)

### auto_zoom of an object with points and children drops its own points (low)
**Manim** Mobject.__iter__ includes self when it has points (mobject.py:2649-2650).
**Ours** registry.cpp:3054, `g->submobjects.empty() ? {g} : g->submobjects`.
**Example** a Rectangle with a Circle added, `auto_zoom(rect)`.
**How it was checked** Read both. Reachable only from hand-written projects today (importer never emits a single id), so impact is lower than the first reader said; it becomes live once the first finding is fixed.
**Fix** `ms = {g}` plus `g->submobjects`, if `g` has points.
**Status**: fixed (the object itself, then its submobjects)

### auto_zoom ignores only_mobjects_in_frame (low)
**Manim** moving_camera.py:255-259 skips mobjects not in frame (Camera.is_in_frame).
**Ours** registry.cpp:3048 declares it, the builder (3049-3072) never reads it.
**Example** `self.camera.auto_zoom([a, far_b], only_mobjects_in_frame=True)`
**How it was checked** Read the builder: no use of `p.b("only_mobjects_in_frame")`.
**Fix** Skip mobjects whose bounding box does not intersect the current frame when the flag is set; throw if none remain.
**Status**: fixed (Camera.is_in_frame test, error when nothing is left)

### `self.camera.frame_center = x` becomes `frame.get_center() = x` (low)
**Manim** frame_center setter does `frame.move_to(x)` (moving_camera.py:105-127).
**Ours** python_import.cpp:2456-2468 applies the read mapping to the assignment target.
**Example** `self.camera.frame_center = s`
**How it was checked** Import of `a.py`: "kept as Python: frame.get_center() = s"; export contains the invalid statement.
**Fix** Detect an assignment to `frame_center` before the `reads` rewrite and emit `frame.move_to(value)` (native `move_to` step).
**Status**: fixed (the importer writes frame.move_to(x))

### `frame_width = w` / `frame_height = h` become aspect-preserving set(width=w) (low)
**Manim** setters call `stretch_to_fit_width` / `stretch_to_fit_height` (moving_camera.py:72-103); only that dimension changes.
**Ours** the assignment is imported as `frame.set(width=5)` (see `manimcpp python a.json`), which scales uniformly.
**Example** `self.camera.frame_width = 5`
**How it was checked** Read the setters and the exported text of `a.json`.
**Fix** Map `frame_width` / `frame_height` assignments to `stretch_to_fit_width/height`; keep `frame.width = w` as `set(width=w)`.
**Status**: fixed (frame_width / frame_height assignments become stretch_to_fit_width / stretch_to_fit_height; frame.width = w stays set(width=w))

### ZoomedScene config options beyond width/size/position are ignored (low)
**Manim** zoomed_scene.py:84-137: `zoomed_camera_config` goes to `MovingCamera(**cfg)` (e.g. `default_frame_stroke_color`), `zoomed_camera_image_mobject_config` to ImageMobjectFromCamera.
**Ours** python_import.cpp:2390-2407 `read_zoom_config` takes only `default_frame_stroke_width` out of the dict; registry.cpp:711 has no colour parameters.
**Example** `zoomed_camera_config={"default_frame_stroke_color": RED}`
**How it was checked** Read both sides.
**Fix** Add colour parameters to ZoomedCameraFrame / ZoomedDisplay and read them in `read_zoom_config`, or warn about the dropped keys.
**Status**: fixed (zoomed_camera_config default_frame_stroke_color and zoomed_camera_image_mobject_config default_display_frame_config stroke_width / stroke_color / buff are read; other keys are still ignored)

## Uncertain
None.

## Refuted
- "Foreground mobjects are always re-drawn last; Manim keeps scene order": wrong, Scene.add (scene/scene.py:547-552) builds `[*new, *foreground_mobjects]`, removes them and appends them again, so in Manim foreground mobjects are re-moved to the end on every `add`. Our behaviour (project.cpp:530) gives the same order.

## Compared and equal
ZoomedScene.setup geometry (frame, display, corner, display_frame); get_zoom_in_animation and get_zoomed_display_pop_out_animation; zoomed camera pixel size and capture (all but the display); MovingCamera frame defaults and stroke scaling; auto_zoom formulas (centre, width/height choice, margin, frame skipping); MovingCameraScene.get_moving_mobjects (we redraw everything); image_frame_stroke_width unused; Restore / animate on camera.frame and zoomed_camera.frame; foreground ordering (see Refuted).

## Not compared
mapping_camera.py (MappingCamera, OldMultiCamera, SplitScreenCamera: not ported); VectorScene / LinearTransformationScene beyond "not handled"; MultiCamera with several ImageMobjectFromCamera and allow_cameras_to_capture_their_own_display; PIL BICUBIC vs Cairo resampling of the display; Camera.is_in_frame; moving main camera together with a zoomed camera in a video; add_foreground_mobject singular; pixel comparison with real Manim (not installed).
