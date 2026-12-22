# camera-render: camera/camera.py

The first reader listed 8 differences between Manim 0.22.1 `camera/camera.py` (with the `config` and `VMobject` code it calls) and our `src/core/renderer.*`, plus the importer and `Project::camera`. I read both sides for each one and ran the importer on a test script. All 8 are confirmed: 0 uncertain, 0 refuted. No difference was added. Impact changes: none, except that the frame-size finding is wider than described (a portrait pixel size without any frame setting is also wrong).

## Confirmed

### config.background_color is ignored by the importer, so the scene stays black (high)
**Manim** (camera/camera.py:134-143, 275-299): `Camera.__init__` reads `config["background_color"]` and `config["background_opacity"]` when the scene's camera is created, after the module-level `config.x = ...` lines ran. `init_background` fills the pixel array with that colour and opacity.
**Ours** (src/model/python_import.cpp:3454-3467, 3201; src/model/project.cpp:224-229): the `config.` branch applies only `pixel_width`, `pixel_height` and `frame_rate`. `background_color` is in the list of known key names and never read. Only `self.camera.background_color = ...` (line 3201) sets `p.background`. `CameraConfig::background` has alpha 1 always, and `background_opacity` / `config.transparent` do not exist in src/.
**Example**
```python
config.background_color = WHITE
class B(Scene):
    def construct(self):
        self.add(Square(color=RED))   # Manim: red on white. Ours: black background.
        self.camera.background_opacity = 0.5   # kept as Python, no effect natively
```
**How it was checked**: ran `manimcpp import` on the script: JSON has `"background": "#000000"`, importer prints "Scene has no attribute 'camera.background_opacity'" and keeps it as Python. Read both sources.
**Fix**: in the `config.` branch of python_import.cpp read `background_color` (colour value, via `color_value(eval(...))`) into `im.p.background`, and `background_opacity` / `transparent = True` into a new `Project::background_opacity` carried to `CameraConfig::background.a`; make the renderer paint it (watch Manim's premultiplied-alpha misreading of a partly transparent background if exact match is wanted). Also accept `self.camera.background_opacity`.
**Status**: fixed (importer reads config.background_color / background_opacity / transparent and self.camera.background_opacity into Project; CameraConfig background alpha; exported as config lines)

### config.frame_height / frame_width are ignored; the frame shape for a non-16:9 size follows another rule (high)
**Manim** (camera/camera.py:114-128, 250-273; _config/utils.py:682-688, 1133-1148): Camera takes `frame_width` and `frame_height` from config, then `resize_frame_shape(0)` sets `frame_height = frame_width / aspect`. The config frame is computed once at config creation (height 8, width 8 * 16/9 = 14.222) and is not recomputed when a script sets `pixel_width` / `pixel_height`. So 1080x1920 without frame settings gives width 14.222 and height 25.3; with `frame_height = 16, frame_width = 9` it gives exactly 9 x 16.
**Ours** (src/core/renderer.h:28-36, src/model/project.cpp:224-229, python_import.cpp:3454-3467): `frame_height` is always 8 and `frame_width() = 8 * pw / ph`. `frame_width` / `frame_height` are only validated as key names. There is no frame field in `Project`.
**Example**
```python
config.pixel_width = 1080
config.pixel_height = 1920
config.frame_height = 16
config.frame_width = 9
class V(Scene):
    def construct(self):
        self.add(Circle(radius=3))   # Manim: 6 of 9 units wide. Ours: 6 of 4.5, overflows.
```
**How it was checked**: read both sources; importer run on the script gives pixel 1080x1920 and nothing else for the frame.
**Fix**: add `frame_width` / `frame_height` (optional, default 8 and 8*16/9) to `Project`; the importer sets them from `config.*`; `Project::camera` sets `frame_height = frame_width_cfg / aspect` (Manim's rule, not `8`). Everything that uses the frame size (`to_edge`, `FRAME_WIDTH`, Python export of the config lines) must read the same field.
**Status**: fixed (Project::frame_width / frame_height, Camera frame_width wide and frame_width / aspect high as Manim; frame_config() feeds to_edge, axes defaults, FunctionGraph, ...; a non-16:9 pixel size without frame settings gets 14.22 like Manim)

### A VMobject cannot hold a colour list (gradient fill or stroke) (medium)
**Manim** (camera/camera.py:788-799; vectorized_mobject.py:223-254): several rgbas give a `LinearGradient` with `linspace(0, 1, n)` offsets, each stop with its own alpha; fill and stroke have separate lists.
**Ours** (src/core/renderer.cpp:159-185; graphing.cpp:1259-1262; registry.cpp): the renderer draws a gradient only from `gradient_colors`, set only by `get_area`; no parameter or method sets it. One list is shared by fill and stroke and every stop gets one opacity.
**Example**
```python
b = Circle(fill_opacity=1).set_fill(color=[RED, BLUE]).shift(RIGHT*3)
t = Triangle().set_stroke([RED, BLUE], width=10)
self.add(b, t)
```
**How it was checked**: importer run prints "cannot read color=[RED, BLUE]" and keeps the statement as Python; the later `self.add(b, ...)` also falls to Python.
**Fix**: let the `Color` parameter kind accept a list (add `fill_colors` / `stroke_colors` vectors with per-stop opacity to `VMobject`), use them in `set_color`, `set_fill`, `set_stroke` and the constructors' `color` / `fill_color` / `stroke_color`, and draw separate gradients for fill and stroke in renderer.cpp.

**Status**: fixed (fill_gradient and stroke_gradient on VMobject; the renderer draws both)

### joint_type and cap_style are ignored (medium)
**Manim** (camera/camera.py:45-58, 855-856; three_dimensions.py:583): `apply_stroke` sets line join and cap per vmobject from `joint_type` / `cap_style`; Cube faces use BEVEL.
**Ours** (src/core/renderer.cpp:340-341; extra_kwargs in registry.cpp:220): miter join and butt cap set once per frame; no field in `VMobject`; the keyword only goes to `extra_kwargs`, is exported to Python and never read natively.
**Example**
```python
Square(joint_type=LineJointType.ROUND, stroke_width=20)
Line(LEFT, RIGHT, stroke_width=30, cap_style=CapStyleType.ROUND)
```
**How it was checked**: read both sides; grep finds no `set_cap_style` / `joint_type` use in src/ outside extra_kwargs.
**Fix**: add `joint_type` and `cap_style` enums to `VMobject`, read them in the builders and add `set_cap_style` method; map to cairo join/cap per mobject in the stroke code; set BEVEL in the Cube builder.

**Status**: fixed (per-mobject line join and cap in the renderer)

### Subpath splitting and closing use an absolute 3D tolerance; Manim uses x/y with a relative tolerance (low)
**Manim** (vectorized_mobject.py:1280-1309, camera.py:723, 762-765): `consider_points_equals_2d`, `|a-b| <= atol + 1e-5 * |b|` per x and y, z ignored; used by the camera to split and to close.
**Ours** (src/core/math.h:39 `approx`, src/core/mobject.cpp:109-122): 3D norm < 1e-6.
**Example**
```python
VMobject().set_points([[3,0,0],[3,1,0],[2,1,0],[2,0,0],[2,0,0],[2.5,-1,0],[3,-1,0],[3.00002,0,0]])
```
**How it was checked**: read both; the 2e-5 gap at x = 3 is inside Manim's 1e-6 + 3e-5 and outside ours.
**Fix**: add `approx2d_rel(a, b)` with Manim's formula and use it in `subpaths()` / `subpath_closed` only for the render path (other users of `approx` follow Manim's 3D `consider_points_equals`, which is also np.isclose-like: check each caller).

**Status**: fixed (VMobject::subpaths(camera) / subpath_closed(sp, camera) use approx2d_rel: x and y, atol + 1e-5 * |b|; the renderer uses them)

### Sheen is not implemented for 2D mobjects (low)
**Manim** (vectorized_mobject.py:248-253, 657-715, 755-771; camera.py:788-799): a non-zero `sheen_factor` with one colour adds a lighter second stop; the gradient axis follows `sheen_direction`.
**Ours** (src/core/renderer.cpp:159-162, 272-281): axis fixed to UL; `sheen_factor` only used in the 3D shading path; no `set_sheen` / `set_sheen_direction`.
**Example**
```python
c = Circle(fill_opacity=1).set_sheen(0.3, DR)
v = Circle(sheen_factor=0.4)
```
**How it was checked**: read both; `set_sheen` is kept as Python by the importer; `sheen_factor=` goes to extra_kwargs.
**Fix**: add `sheen_direction` to `VMobject`; in the gradient code build the 2-stop list from `sheen_factor` (clip to 0..1) and use `sheen_direction` in the axis; add the methods to registry.cpp.

**Status**: fixed (sheen_factor/sheen_direction render a two-stop gradient)

### ImageMobject resampling algorithm is not configurable (low)
**Manim** (camera.py:1120-1125; image_mobject.py): `resample=image_mobject.resampling_algorithm`, default bicubic, `nearest` available via `set_resampling_algorithm`.
**Ours** (src/core/renderer.cpp:126): `CAIRO_FILTER_BEST` always; no `resampling` in src/.
**Example**
```python
img = ImageMobject('tiny.png').set_resampling_algorithm(RESAMPLING_ALGORITHMS['nearest'])
```
**How it was checked**: read both; grep for "resampl" in src/ finds nothing.
**Fix**: store the algorithm on the image mobject and use `CAIRO_FILTER_NEAREST` / `BILINEAR` / `GOOD` accordingly at renderer.cpp:126.

**Status**: fixed (set_resampling_algorithm stores PIL's value, the renderer picks the Cairo filter: nearest, bilinear, good for box, best otherwise)

### Point cloud thickness: no adjusted_thickness, minimum of one pixel (low)
**Manim** (camera.py:958, 1275-1310): `thickness = 1 + (sw - 1) * (config pixel sum / camera pixel sum)`, then `int(thickness)`; for `sw < 1` the nudge range is empty and nothing is drawn.
**Ours** (src/core/renderer.cpp:137-156): `max(1, (int)stroke_width)`, no scaling.
**Example**
```python
PointCloudDot(stroke_width=0.5)   # Manim draws nothing, ours 1 px points
```
**How it was checked**: read both; for widths 1..5 at config size the nudges are equal.
**Fix**: compute `t = 1 + (sw - 1) * factor` with `factor = (cfg_w + cfg_h) / (pw + ph)`, `thickness = (int)t`, skip drawing when `thickness < 1`.

**Status**: fixed (thickness = int(1 + (sw - 1) * factor) with Camera.adjusted_thickness factor; below 1 nothing is drawn)

## Uncertain
None.

## Refuted
None.

## Compared and equal
(from the first reader, not repeated by me beyond the findings above)
- Draw order per VMobject (background stroke, fill, stroke).
- Stroke width = width * 0.01 in scene units, incl. the moving-camera zoom case; width 0 and negative skipped.
- Cairo matrix (pw/fw, -(ph/fh), centre offset).
- Default fill rule (winding), miter / butt as the AUTO defaults.
- `extract_mobject_family_members` (z_index stable sort, redundancy removal keeping the last occurrence, only members with points).
- Gradient axis for sheen_direction UL and linspace stops.
- Image corner order, image opacity as orig_alpha * alpha, 0-size image skipped.
- Thickening offsets for int thickness 1..5 and truncated pixel coordinate in point clouds.
- Frame centre handling; background paint at full opacity.

## Not compared
- BackgroundColoredVMobjectDisplayer (`get_background_image`) beyond the notes.
- PIL PERSPECTIVE sampling against Cairo's filter (pixel snapping of the paste box, no downscale antialiasing).
- CAIRO_ANTIALIAS_BEST against Cairo's default coverage.
- `background_image`, `set_background`, `set_background_from_func`, pixel-array API.
- Non-finite points.
- ThreeDCamera, MovingCamera, MultiCamera (other files).
- Manim's premultiplied-alpha misreading of a partly transparent background and point-cloud alpha.
- Multiple rgbas with different alpha per stop.
