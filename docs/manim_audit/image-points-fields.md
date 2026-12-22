# image-points-fields: mobject/types/image_mobject.py, mobject/types/point_cloud_mobject.py, mobject/vector_field.py

The second reader went through the first reader's 17 findings against the Manim 0.22.1 source and our code (registry.cpp, graphing.cpp, geometry.cpp, renderer.cpp). 17 are confirmed, 0 uncertain, 0 refuted; the impact of one was lowered. No extra differences were added. The importer cases (StreamLines animation, PGroup) were reproduced with `manimcpp import` / `info`; the rest were tied to lines on both sides. Pixel results the first reader verified by frame were not re-rendered, except where noted.

## Confirmed

### StreamLines.start_animation / end_animation / create are not ported (high)
**Manim**: mobject/vector_field.py:913-1143 (`create`, `start_animation`, `end_animation`; `virtual_time`, `flow_speed`). The lines flow, and the scene lasts as long as the waits and plays say.
**Ours**: not implemented. src/core/graphing.cpp:387-433 builds only static lines; the registry has no such method.
**Example**
```python
stream_lines = StreamLines(func, stroke_width=3, max_anchors_per_line=30)
self.add(stream_lines)
stream_lines.start_animation(warm_up=False, flow_speed=1.5)
self.wait(stream_lines.virtual_time / stream_lines.flow_speed)
self.play(stream_lines.end_animation())
```
**How it was checked**: reproduced. The importer prints "kept as Python: sl.start_animation(...)", "kept as Python: self.wait(sl.virtual_time / sl.flow_speed)", "kept as Python: self.play(sl.end_animation())", and `info` gives Total 0.00 s.
**Fix**: add native methods `start_animation` / `end_animation` and `create()` as animations in src/model/registry.cpp and src/core/animation.cpp (ShowPassingFlash per line plus a time updater, as at vector_field.py:972-1143). Expose `virtual_time` and `flow_speed` as readable attributes for `wait(...)` arguments in python_import.cpp.
**Status**: fixed (start_animation is a method, end_animation and create() are animations, stream_lines.virtual_time / flow_speed / time_width are read in self.wait(...); the flow state lives on the lines (attrs time/run_time, a hidden full outline). Random numbers (line.time, the shuffle) are fixed seeds, Manim's are unseeded. end_animation follows the source literally: Create restarts from the line as finish() left it (an empty segment), so the lines may not reappear as the docstring says)

### PGroup(p1, p2, ...) is not importable (medium)
**Manim**: point_cloud_mobject.py:310-317, `PGroup.__init__(*pmobs)` adds the members.
**Ours**: registry.cpp:1456-1457 registers PGroup with an empty parameter list; the positional members are read as a colour.
**Example**
```python
pl = PGroup(p1, p2)
self.add(pl)
```
**How it was checked**: reproduced. "'p1' is not a Manim colour", "kept as Python: pl = PGroup(p1, p2)", the later `self.add(pl)` is also kept as Python.
**Fix**: register PGroup like VGroup/Group (variadic `Pm` members, family node, in `containers` already) instead of the empty-object loop.
**Status**: fixed (PGroup takes its members like Group; type name PGroup)

### Transform between two ImageMobjects keeps the source picture (medium)
**Manim**: image_mobject.py:263-302 `interpolate_color` blends `pixel_array`.
**Ours**: VMobject::interpolate (src/core/mobject.cpp) never touches `image`; renderer.cpp:113-132 draws `m.image` unchanged.
**Example**
```python
d = ImageMobject("t.png").shift(3*LEFT)
e = ImageMobject("t.png", invert=True).shift(3*RIGHT)
self.add(d)
self.play(Transform(d, e))
```
**How it was checked**: grep of mobject.cpp / animation.cpp found no use of `image`; frame check by the first reader.
**Fix**: in interpolate (or Transform.finish) blend the two ImageData buffers when both are images of the same size, and replace at alpha = 1; warn when the sizes differ.
**Status**: fixed (VMobject::interpolate blends the two pixel buffers as straight RGBA, truncated to 8 bits, when both pictures have the same size; the target picture at alpha 1)

### ImageMobject from a numpy array is not supported (medium)
**Manim**: image_mobject.py:198-208 and utils/images.py:58-71 (greyscale / RGB / RGBA arrays).
**Ours**: registry.cpp:1489-1495 takes only a file name (PK::String); geometry.cpp:811.
**Example**
```python
image = ImageMobject(np.uint8([[0, 100, 30, 200], [255, 0, 5, 33]]))
image.height = 7
self.add(image)
```
**How it was checked**: read both sides; importer output reported by the first reader ("cannot read np.uint8(...) for filename_or_array").
**Fix**: let the importer read `np.uint8([[...]])` literals into a parameter (nested int list), and let the builder construct ImageData from it (grey to RGB to RGBA).
**Status**: fixed (np.uint8([[...]]) / np.array([[...]]) with grey, RGB or RGBA pixels; the importer stores the nested list, the builder makes the picture like change_to_rgba_array)

### Vector field helpers are missing: nudge, get_nudge_updater, scale_func, shift_func, fit_to_coordinate_system, start/stop_submobject_movement (medium)
**Manim**: vector_field.py:136-390.
**Ours**: nothing in src/ (grep for `nudge`, `scale_func`, `fit_to_coordinate` returns no hit); VectorField is an empty object (registry.cpp:1189-1190).
**Example**
```python
vector_field.nudge(dot, -2, 60)
dot.add_updater(vector_field.get_nudge_updater())
```
**How it was checked**: grep of src/ and the importer output reported by the first reader.
**Fix**: implement `nudge` (RK4, pointwise or centre) as a native method evaluating the field's Lambda; support `get_nudge_updater` as an updater kind and `VectorField.scale_func/shift_func` as lambda-composition in the importer.
**Status**: fixed (nudge, nudge_submobjects, get_nudge_updater as an updater, VectorField.scale_func / shift_func on lambdas, fit_to_coordinate_system, start_submobject_movement, stop_submobject_movement; the field function is kept on the object)

### z_range, three_dimensions and vector_config are ignored (medium)
**Manim**: vector_field.py:570-635 (three loops), vector_config at :622-624; StreamLines :770-846.
**Ours**: registry.cpp:1157-1184 has no such parameters; graphing.cpp:306-307 and 408-409 loop over x and y only. They fall into `extra_kwargs` without a warning.
**Example**
```python
ArrowVectorField(f, x_range=[-3,3,1], y_range=[-3,3,1], z_range=[-1,1,1], vector_config={"stroke_width": 2})
```
**How it was checked**: read both sides.
**Fix**: add the parameters, a third loop over z (and z-start points in StreamLines), and pass `vector_config` to the Vector builder; at least warn when they are given and ignored.
**Status**: fixed (z_range / three_dimensions: a third loop in ArrowVectorField and the z start points of StreamLines; vector_config goes to the Vector builder: buff, stroke_width, tip_length, ... and the opacities)

### A field function written as a def with tuple unpacking is not imported (medium)
**Manim**: any callable works (vector_field.py:84-95).
**Ours**: python_import.cpp symbolic reading of helper functions cannot unroll `x, y, z = pos`.
**Example**
```python
def field(pos):
    x, y, z = pos
    return np.array([-y, x, 0])
```
**How it was checked**: reported by the first reader with the importer message; not re-run.
**Fix**: in `sym_block`, handle a tuple-target assignment from a name or slice by binding each target to `name[i]`.
**Status**: fixed (`x, y, z = pos` binds each name to pos[i] in the symbolic reader)

### ImageMobject file lookup has no extension search and no assets directory (medium)
**Manim**: utils/images.py:27-32 `seek_full_path_from_defaults` with assets_dir and extensions .jpg .jpeg .png .gif .ico (read).
**Ours**: geometry.cpp:822 passes the name as given to `cairo_image_surface_create_from_png`, relative to the working directory.
**Example**
```python
img = ImageMobject("logo")
```
**How it was checked**: read both sides.
**Fix**: resolve the name through a helper: as given, relative to the project/script folder, then `assets/`, trying the extension list.
**Status**: fixed (the name as given, then ./name and assets/name with "", .jpg, .jpeg, .png, .gif, .ico; the first one that exists and is a readable PNG is used)

### ImageMobject.set_color does nothing (low)
**Manim**: image_mobject.py:220-233 paints the pixels.
**Ours**: renderer.cpp:113-132 uses only image, points and fill_opacity.
**Example**
```python
c = ImageMobject("t.png")
self.play(c.animate.set_color(RED))
```
**How it was checked**: read both sides; frames by the first reader.
**Fix**: tint the ImageData (RGB := colour, alpha kept) in set_color for image mobjects; interpolate with the same blend as the Transform fix.
**Status**: fixed (set_color / the set_color method tint the pixels: RGB := colour, alpha kept; the Transform blend already works on the tinted pictures)

### Image resampling default differs (low)
**Manim**: image_mobject.py:60, 80-110 (BICUBIC default), camera.py:1119-1124.
**Ours**: renderer.cpp:126 uses `CAIRO_FILTER_BEST`; no `resampling_algorithm` / `image_mobject.set_resampling_algorithm` / `image_mode`.
**Example**
```python
img = ImageMobject("small_4x4.png"); img.height = 6
```
**How it was checked**: read both sides. The "hard blocks" appearance was reported by the first reader's frame; the exact look of Pillow bicubic against Cairo was not compared.
**Fix**: map `set_resampling_algorithm` to a Cairo filter (NEAREST / BILINEAR / BEST) and accept the constructor parameter; consider custom bicubic sampling if the default must match.
**Status**: fixed (bicubic is the default and set_resampling_algorithm maps the PIL algorithms to Cairo filters; the pixel look of Pillow bicubic against Cairo is not identical, image_mode is not ported)

### PMobject methods are missing (low)
**Manim**: point_cloud_mobject.py:88-277 (`add_points`, `set_stroke_width`, `set_color_by_gradient`, `set_colors_by_radial_gradient`, `filter_out`, `thin_out`, `sort_points`, `add_line`).
**Ours**: point clouds are a flag on a VMobject with one colour (mobject.h:62-63); PMobject / Mobject1D / Mobject2D are empty objects (registry.cpp:1456-1457).
**Example**
```python
p = PointCloudDot(density=20, radius=1).thin_out(3)
```
**How it was checked**: reproduced class of error in the importer (`.thin_out()` makes the object missing, per the first reader).
**Fix**: give point-cloud mobjects per-point rgba and implement the listed methods as native methods.
**Status**: fixed (point clouds keep a colour per point (point_colors); add_points, set_stroke_width, set_color_by_gradient, set_colors_by_radial_gradient, filter_out, thin_out, sort_points and Mobject1D.add_line are methods; PMobject / Mobject1D / Mobject2D can be constructed)

### FadeIn / FadeOut / set_opacity fade a PointCloudDot here, in Manim they do not (low)
**Manim**: Mobject.fade (mobject.py:2259-2263) only recurses; fading.py:90-91 uses `copy().fade(1)`; PMobject does not override `fade`; Mobject has no set_opacity (`__getattr__` setter, mobject.py:859-900).
**Ours**: renderer.cpp:146-147 multiplies the point cloud by stroke opacity.
**Example**
```python
b = PointCloudDot(radius=1); self.add(b); self.play(FadeOut(b))
```
**How it was checked**: read both sides (the Manim claim is unambiguous from the source above); frame by the first reader.
**Fix**: for `point_cloud` objects make fade/opacity changes a no-op in the Fade animations and in set_opacity.
**Status**: fixed (fade and set_opacity skip point clouds, like Manim where they only recurse)

### Point is invisible; in Manim a small square (low)
**Manim**: point_cloud_mobject.py:399-434; one point, PMobject, drawn by display_point_cloud.
**Ours**: registry.cpp:1464-1468 builds a VectorizedPoint with another type name.
**Example**
```python
self.add(Point(location=[1, 1, 0], color=RED))
```
**How it was checked**: read both sides; frame by the first reader.
**Fix**: build Point as a one-point `point_cloud` object with its colour and stroke_width 4.
**Status**: fixed (Point is a one-point point cloud, stroke_width 4, colour BLACK by default as in Manim)

### Style kwargs of ArrowVectorField / StreamLines reach every arrow (low)
**Manim**: vector_field.py:84-94 applies `**kwargs` to the empty group before the vectors exist.
**Ours**: registry.cpp:403-414 lists "VectorField" in `containers` but not "ArrowVectorField" / "StreamLines".
**Example**
```python
ArrowVectorField(f, stroke_width=12)
```
**How it was checked**: read both sides. Note that StreamLines takes `stroke_width` as an explicit parameter in Manim (vector_field.py:770 area), so only the other style kwargs (stroke_color, fill_opacity ...) should be dropped for it.
**Fix**: add "ArrowVectorField" and "StreamLines" to `containers`, keeping the explicit `stroke_width` / `opacity` / `color` parameters working.
**Status**: fixed (both classes are containers: style keywords style only the group node; stroke_width / opacity / color stay parameters)

### Group(image, ...).set_opacity fades the members (low)
**Manim**: Mobject / Group have no set_opacity; the `__getattr__` setter only stores an attribute (mobject.py:884).
**Ours**: the generic `set_opacity` method recurses over the family.
**Example**
```python
g = Group(ImageMobject("t.png"), Square()); g.set_opacity(0.3)
```
**How it was checked**: read Manim; our side per the first reader's frame (not re-rendered).
**Fix**: for a `Group` node make set_opacity a no-op (VGroup recurses through VMobject.set_opacity and is correct).
**Status**: fixed (set_opacity does nothing on a Group / PGroup node, VGroup still recurses)

### np.arange lengths use a -1e-9 fudge (low)
**Manim**: point_cloud_mobject.py:386; vector_field.py:627-629, 844-846; numpy length is ceil((stop - start)/step) in double arithmetic.
**Ours**: graphing.cpp:1022 and 289 subtract 1e-9 before the ceil.
**Example**
```python
PointCloudDot(density=12); StreamLines(func, x_range=[-6, 6, 0.3])
```
**How it was checked**: computed in Python double arithmetic: (2-1/12)/(1/12) = 23.000000000000004 (ceil 24, ours 23); density 7 gives 13.000000000000002 (14); (6+0.3+6)/0.3 = 41.00000000000001 (42); (3.5+0.7+3.5)/0.7 = 11.000000000000002 (12).
**Fix**: remove the `- 1e-9` (use the plain ceil) in both places, keeping the n_repeats / random sequence consistent.
**Status**: fixed (vector fields and PointCloudDot use numpy's length of arange in double arithmetic)

### ImageMobjectFromCamera.add_display_frame / default_display_frame_config (low)
**Manim**: image_mobject.py:317-344.
**Ours**: registry.cpp:1512-1535 has only `camera`.
**Example**
```python
img = ImageMobjectFromCamera(self.zoomed_camera); img.add_display_frame()
```
**How it was checked**: read both sides.
**Fix**: add a native method that appends a Rectangle border (stroke 3, white, buff 0) as a submobject, as already done at registry.cpp:740 for ZoomedDisplay.
**Status**: fixed (add_display_frame(buff, stroke_width, stroke_color) method)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Taken from the first reader: ImageMobject size and invert, set_opacity / fade on images, flip / rotate / stretch of images, become() between images, ImageMobjectFromCamera size; PointCloudDot rings, point counts, shift, defaults, pixel thickening; VectorField colour scheme; ArrowVectorField ranges, step, order, length_func, Vector construction and opacity; StreamLines ranges, noise, start-point formula and random order, bounds, max_steps, anchor thinning, smoothing, stroke width and opacity, colouring.

## Not compared
PCG64 / SeedSequence identity with numpy's `default_rng(0)`; pixel-exact StreamLines colouring and behaviour with moving or 3D cameras; Transform between PMobjects with different point counts and Create on a PMobject; images and point clouds in ThreeDScene; ImageMobjectFromCamera in a real ZoomedScene; `get_colored_background_image` / `get_vectorized_rgba_gradient_function`; JPEG / GIF input; comparison against a real Manim render (not installed).
