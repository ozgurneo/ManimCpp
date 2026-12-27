# Engine notes

How the engine works and what it does to match Manim. Read the part you touch before changing `src/core`,
`src/model/registry.cpp` or `src/model/project.cpp` (`evaluate`). See also [importer.md](importer.md) and [editor.md](editor.md).

## Model

- **Stateless evaluation.** `evaluate(project, t)` rebuilds every object from its parameters and
  replays the timeline up to `t`. Nothing is carried between frames, so scrubbing, the preview and
  export all use the same code, and frames can be rendered in any order or in parallel.
  Keep `evaluate` free of shared mutable state.
  The one memory it has is of pure results (`redraw_memory` in registry.cpp, next to the Text / Tex outline caches): a scene with
  updaters is replayed frame by frame for every frame rendered, so an `always_redraw` function is asked with the same values
  again and again. Kept are the object entries a Python expression parses to, and the mobject an expression builds when it
  reads nothing but its own text (`redraw_is_pure`: no object of the scene, no `self`, file or random number; a result with
  updaters, a target or a warning is not kept). A hit is handed out as a copy. Emptied by `Registry::rebuild` and above 256 MB.
  Asking for one frame after the other costs (frames)² / 2 updater passes (`frame`, the exact playback cache). The exact video
  does not: see the next point.
- **The exact video uses one pass where that is the same.** `EvalInfo::one_pass` (after an evaluation of the whole timeline) says
  that `each_picture` gives exactly what `evaluate(p, time)` gives for every frame: the scene has updaters, so both play every
  frame, and has none of what the two treat differently (a TracedPath, a frozen wait with something that follows the time
  itself, a camera that turns to a mobject, a play shorter than a frame). `export_video` then takes the path of the fast render.
  Otherwise it evaluates per frame, but a wait of which all frames are the same (`EvalInfo::step_frozen`) once. A new
  difference between `picture()` and the end of `evaluate` must be added to `one_pass`; tests/test_core.cpp compares the two.
- **`EvalOptions::only_picture`** (exact video, `frame`) stops at t. Without it the later steps are built too, for their durations
  and for the editor (it knows their objects). An object of a later step may change earlier ones (`VGroup(a, b).arrange()`),
  so the contents of every mobject are kept when t is reached and put back after the last step (`keep_at_t`).
- **`TraceMemo`** (`EvalOptions::traces`): a TracedPath needs its point at every frame before; the threads of an export and of
  the exact playback cache evaluate each of those once and share them.
- **The fast render: one pass.** `EvalOptions::each_picture` (`manimcpp render --fast`, "Fast render" in the editor) makes ONE
  evaluation (t = 1e18) hand out every video frame on the way: `picture()` in `evaluate` does what the end of the function
  does for the one time t (camera at that moment from the camera at the start of the step, foreground order, moving mobjects,
  camera frame, time updaters, traces), but on a copy (`picture_copy`: the family without updaters / target / saved state;
  `view_of` and `moving_from` point at the copies), so other threads can draw it while the evaluation goes on. A wait that
  writes frozen frames gives one picture with `repeat`. The scene is evaluated frame by frame (as with updaters) also when it
  has none. The pictures are those of the exact render ([matching-manim.md](matching-manim.md), "Exact and fast render"). Any change to
  the end of `evaluate` must be made in `picture()` too. Check: `manimcpp fastcheck scene.py [folder]`, which compares every
  frame without a video in between.
- **A text that changes in every frame** (`always_redraw(lambda: Text(f"{tracker.get_value():.1f}"))`) is a new string each
  time, so the cache of outlines in `Text` does not help and Pango lays it out. `build_text` keeps one recording surface and
  one Pango context for all texts: making a context per text was 1.2 ms of the 1.4 ms, and half of the time of playing such a
  scene once. The outlines are the same (the test videos are byte-identical).
- **What is not drawn again.** Two things, both giving the same pixels as drawing everything (checked on the 16 test scenes:
  the videos are byte-identical with and without them):
  - *The coverage of long strokes* (`stroke_path` in `renderer.cpp`, every mode). Stroking a path of thousands of curves is
    what Cairo takes longest for (one 41,188-point plot: 89 ms per frame at 1080p, 78% of the drawing of that scene). Which
    pixels the line covers depends only on the points, the line and the camera, so a path of 2000 points or more that is
    stroked a second time with the same ones gets its coverage kept (8 bits per pixel, only the box the line is in, 384 MB at
    most, the one unused longest goes first) and is then only put through the colour. Rules that keep it exact: the coverage
    is drawn by the same Cairo context as a group (a path copied to another context is rounded on the way and moves single
    pixels by one level); an opaque colour is blended as `_fill_xrgb32_lerp_opaque_spans` in Cairo does (`lerp8x4`), a
    translucent one with `cairo_mask_surface`; a gradient or `color_field` stroke, a dashed line and a clipped context are
    left to Cairo (a gradient through a mask differs by one level here and there). `MANIMCPP_STROKE_CACHE=0` turns it off,
    `=all` uses it for every plain stroke from the first time on: `manimcpp frame` with `=all` and with `=0` must give the
    same file.
  - *The bottom of the picture* (fast render and fast preview only). `draw_entries` gives the draw order with a fingerprint of
    everything `draw_one` reads; `LayerPlanner` (`tasks.cpp`) finds the mobjects at the bottom of that order that stay the
    same from frame to frame (same camera, at least 200 points and 5% of the work, at rest for 6 frames), `LayerStore` draws
    them once and `render_layer` draws the rest over a copy. It is small in practice (1-2% of the work is at the bottom,
    though about 80% is unchanged somewhere in the order), which is why the strokes are kept by themselves.- **Parameters.** `ParamDef` describes one constructor parameter (kind, default, slider range,
  positional / variadic / post). A `null` value means "Manim's default" and is left out of the
  Python export. Parameter names must be Manim's exact names: the Python export, the default sync
  from `manim_api.json` and the coverage report all match on the name.
- **Native vs Python-only.** `MobjectDef::native` / `AnimationDef::native`. The preview skips
  Python-only entries and `EvalInfo` counts them.
- **Methods.** `MethodDef` in the registry (`native_methods()`: `shift`, `next_to`, `arrange`, `set_fill`...). An object
  carries a list of `MethodCall`s applied after construction (`.shift(UP).set_color(RED)` in Python), and every
  method is also available as an `animate.<method>` animation.
- **Object or point.** A `PK::Mobject` parameter with `or_point` (`Pmp(...)`: `Flash.point`, `FocusOn.focus_point`,
  `next_to`'s `mobject_or_point`) holds an object id or `[x, y, z]`; read it with `point_of`.
- **Composite animations.** `AnimationGroup` and `Succession` are C++ classes used inside other animations (`Flash`,
  `Broadcast`, `Circumscribe`'s fade variants). When a builder has already put `run_time` / `rate_func` where Manim
  puts them (on the children), it sets `own_timing` so the common handling does not apply them again.

## Features

- **LaTeX.** `latex` and `dvisvgm` must be on `PATH` (MiKTeX here; its first run installs packages and can take a
  minute). A LaTeX error becomes an evaluation warning with TeX's message. Each string of a `MathTex` is wrapped in
  `\special{dvisvgm:raw <g id=...>}` exactly like Manim 0.22, which is how the glyphs of a part are found again.
- **Lambdas and nested animations.** A `PK::Python` parameter holding `lambda x: ...` is evaluated by `Lambda`
  (`FunctionGraph`, `ParametricFunction`, `ApplyPointwiseFunction`, `Homotopy`). The children of `AnimationGroup` /
  `LaggedStart` / `Succession` are stored as Python expressions (`"Create(sq)"`, `"c.animate.shift(UP)"`) and parsed
  with `animation_from_python` when the group is built.
- **Method calls as animations.** `obj.animate.a(...).b(...)` is the animation `animate` (its `methods` parameter holds the calls as
  text; `method_chain_from_python` parses them). `ApplyMethod`, `ApplyFunction`, `UpdateFromFunc` and `UpdateFromAlphaFunc` use the same
  parser, so their lambdas must be method calls on the argument (`lambda m, a: m.set_fill(GREEN, a).shift(UP * a)`). The updater
  animations replay every frame up to the current one from the state at the start of the animation.
- **Images.** `VMobject::image` (`ImageData`, premultiplied BGRA) makes a mobject a picture: `points[0..2]` are its upper left,
  upper right and lower left corner, `fill_opacity` its opacity. Only PNG is read (Cairo); there is no JPEG decoder in the build.
  `draw_image` follows `Camera.display_image_mobject`: an upright picture goes to its corners rounded down to whole pixels (as
  `points_to_pixel_coords` truncates), so pictures side by side meet without a seam; edges are clamped (`CAIRO_EXTEND_PAD`), as
  PIL's resize does. A turned or sheared one (3D) is drawn through its exact corners. `ImageMobject(array)` in a script that
  computes is saved by `tools/flatten_manim.py` as `manimcpp_import/<script name>/images/array_<hash>.png` next to the script (`import_folder`) (its pixels as text would be megabytes); the
  engine keeps up to 1 GB of decoded pictures in memory.
- **Moving and zoomed cameras.** There is no scene-class flag: an object of type `CameraFrame` (`self.camera.frame`; the importer names
  it `frame`) makes the project a `MovingCameraScene`, `ZoomedCameraFrame` / `ZoomedDisplay` (`self.zoomed_camera.frame`,
  `self.zoomed_display`; their parameters are the arguments of `ZoomedScene.__init__`) a `ZoomedScene`. They are exported as
  `frame = self.camera.frame` and so on, so everything else refers to them like to any object. `evaluate` copies the camera frame into
  `Camera3D::moving_*`; the renderer scales x and y separately, strokes included (Manim's line width is in scene units). A Camera step
  `activate_zooming` sets the display's `VMobject::view_of` and keeps frame and display in front (foreground mobjects);
  `capture_views` (renderer.cpp) then renders the scene without the display through that frame, at the display's pixel size, into the
  display's `image`, as Manim's `MultiCamera` does. `auto_zoom`, `get_zoom_in_animation` and `get_zoomed_display_pop_out_animation` are
  animations with `mobject_method`, exported as `self.camera.auto_zoom(...)` / `self.get_...()`. `move_camera(added_anims=[...])` is a
  Play step that also has `method` / `params`.
- **Code.** `Code()` (tex.cpp) follows Manim 0.22's `Code`: a `Paragraph` per token colour with the ` pA1` alignment suffix on the first
  and last line taken away again. The tokens come from Pygments through `python` (`MANIMCPP_PYTHON` overrides; a script written to
  `media/Code`, results cached there and in memory); `builtin_tokens` is the fallback and sets a warning through `BuildCtx::warnings`.
  The importer turns a triple-quoted string into one line (`join_triple_quoted`). An empty line is laid out as a space: Pango gives an
  empty line another height, manimpango's line distance is fixed.
- **Lambdas that read the scene.** `set_expr_external` (expr.h): inside a lambda, `axes.c2p(u, v, w)`, `n2p` and `p2c` are answered by the
  innermost `LiveScope` (`Surface(lambda u, v: axes.c2p(u, v, f(u, v)))`).
- **3D.** `Project::three_d` makes the scene a `ThreeDScene`; `StepKind::Camera` steps (`Step::method`, `Step::params`) call
  `set_camera_orientation`, `move_camera` (takes time, `smooth` or `Step::rate_func`), the ambient / 3D-illusion rotations and
  `add_fixed_..._mobjects` (`use_static_center_func` / a constant `center_func` set `VMobject::fixed_center`). The importer maps
  `set_to_default_angled_camera_orientation(**kw)`, `self.camera.set_phi(v)`, `self.camera.<x>_tracker.set_value(v)` and
  `play(self.camera.<x>_tracker.animate.set_value(v), ...)` to these steps, and `self.camera.light_source.move_to / shift` to the
  `light_source.move_to` / `light_source.shift` camera methods (`Camera3D::light_source`). Like `Scene.play`, the renderer draws the
  static mobjects of a play first, sorted among themselves, then the moving ones (`Camera3D::moving_from`: the first scene mobject that
  is animated, has updaters or is in the foreground, and everything after it), sorted among themselves; a moving camera or an ambient
  rotation makes everything moving.
  Camera details as in Manim: ambient rates add, `about` is lower-cased, a finished step integrates `run_time - 1/fps`, a tracker
  that a `move_camera` animates is skipped by the ambient / illusion rotation meanwhile (theta and phi illusion trackers are separate,
  `stop_ambient_camera_rotation(about=...)` stops that one), `frame_center` may be an object. `class X(SpecialThreeDScene)` sets
  `Project::special_3d` (`Camera3D::exponential_projection`); the importer expands `self.get_sphere(**kw)`, `self.get_axes()` (without
  the radius-1 axis pieces) and `self.set_camera_to_default_position()`.
  `evaluate` returns the camera in `Scene::camera` (`Camera3D`); callers copy it into `CameraConfig::view` before `render_mobjects`.
  **Near-plane clipping is a ManimCpp option, not Manim's behaviour** (`Project::near_clip`, JSON `near_clip`, off by default;
  Scene settings and every camera step, "Near-plane clipping (ManimCpp only)"). Manim's `ThreeDCamera.project_points` does not
  clip: a point behind the camera gets the factor `10**6`, so lines that reach the camera are lost (and
  `Camera.adjust_out_of_range_points` exists but is never called). With the option on, `clip_near` in `renderer.cpp` cuts curves
  at depth `0.98 * focal_distance`; fills are closed along the cut, strokes keep the gap. It adds an evaluation warning and a
  comment in the Python export, and has no effect with `SpecialThreeDScene` (exponential projection).
  The renderer then does what Manim's `ThreeDCamera` does: `shade_in_3d` mobjects first, sorted by the depth of their centre
  (everything else is drawn on top, in scene order), every point projected, fill and stroke as a two-stop gradient between the
  first corner and the corner at `(n - 1) / 6 * 3`, each lit by `get_shaded_rgb`. Manim subtracts the camera's frame centre twice
  (projection and Cairo matrix); so does this. In an ordinary `Scene` the 3D mobjects are drawn flat and unshaded, as in Manim.
  Quirks kept from Manim: `Cone` adds two `VectorizedPoint`s (the second one misplaced for directions that are not unit length)
  and its base circle is not shaded; `Surface` pulls the handles to 1e-5 before mapping; the tips of `ThreeDAxes` have stroke width 2.
- **Updater helpers and StreamLines flow.** `always_shift`, `always_rotate`, `always`, `f_always` are rewritten by the importer into the
  `add_updater` call Manim's function makes (`Importer::updater_helper`). `turn_animation_into_updater` / `cycle_animation` become
  `add_updater(lambda mob, dt: __animation_updater__(Anim(...), cycle=.., delay=..))`: `updater_from_lambda` builds the animation at the
  first frame and drives it (`to_python` writes `turn_animation_into_updater(...)` again). `ChangeSpeed.add_updater(m, f)` is
  `add_updater(f, speed_aware=True)` (dt becomes `speed_state().dt` while a ChangeSpeed plays; `to_python` writes the Manim call).
  `suspend_mobject_updating` is an animation parameter (default per class, see `A()` in registry.cpp). `StreamLines.start_animation` adds an
  updater that moves each line's flash (state in the line's `attrs` `time` / `run_time` / `duration` and a hidden part `stream_full`);
  `end_animation()` and `create()` are animations (`mobject_method`); `stream_lines.virtual_time / flow_speed` are read in `self.wait`.
- **Updaters.** `VMobject::updaters` (the `add_updater` method, `always_redraw`). The lambda must call methods on its argument;
  `live_values` (registry.cpp) replaces what it reads from the scene (`tracker.get_value()`, `dot.get_center()`, `sq.width`, a second
  lambda argument `dt`) by the current value as text, then `method_chain_from_python` parses the calls, at every frame. A project
  that has an updater anywhere is evaluated frame by frame (`stepping` in `evaluate`): per frame the animations are interpolated, then
  the updaters of every scene mobject run, with `dt = 0` on the first frame of a play / wait and once more after a play, as in Manim.
  The mobject of a running animation is suspended, but the copies the animation interpolates between keep their updaters
  (`Animation::update_mobjects`), which is why an animated mobject still follows its updater in Manim. Not an `always_redraw`:
  its updater is `lambda _: mob.become(func())`, which draws the original again also when a copy is updated, so the copies
  stay as they were at the start (a FadeIn fades; checked against Manim's video of SSOCTfull, whose first second creates them).
- **Coordinate systems.** `NumberLine` and the axes of `Axes` / `ThreeDAxes` / `NumberPlane` carry `attrs` `x_min`, `x_max`, `x_step`;
  `coords_to_point` / `point_to_coords` (graphing.h) are computed from where the axis lines are now, so they stay right after the axes are
  moved. A graph made by `axes.plot` keeps its function (`VMobject::curve`, `underlying_function`), which `get_area`, the Riemann
  rectangles, `i2gp` and the derivative graphs need. `curve` holds the axes object and asks `coords_to_point` every time (Manim's
  `graph.function` closes over the axes), so after the axes move the helpers land on the moved axes; the points of the graph itself move only
  with the graph. A coordinate left out of `coords_to_point` (NaN) adds nothing: `c2p(a)` is a point of the x axis.
  `NumberLine(const NumberLineOptions&)` (geometry.h) is Manim's `NumberLine.__init__`: centred, `[tip, ticks, numbers]`, the options kept in
  `nl_*` attrs so that `add_numbers` / `add_labels` / `add_ticks` / `add_coordinates` use the axis configuration; `Axes(x_options, y_options)`
  and `NumberPlane(NumberPlaneOptions)` build on it (any NumberLine keyword works in `axis_config`; `label_constructor` gives an
  evaluation warning, and so does `scaling` on a NumberPlane). A NumberPlane is `[faded_lines, background_lines, x_axis, y_axis]`, centred on the middle of its ranges; the parts are
  reachable as `plane.background_lines`, `.faded_lines`, `.x_lines`, `.y_lines`, `.axes`, `ax.get_x_axis()`, and `nl.ticks`, `.numbers`, `.tip`,
  `.labels`. ComplexPlane: `n2p` / `p2n` take and return complex numbers, the imaginary numbers carry the unit `i`. Labels of the
  axis / graph label methods may be a string, a number or any constructor expression (`Tex("t").scale(0.7)`). A NumberLine / Axes `rotation=` keyword
  is the constructor argument (rotate before the numbers are added, so they stay upright); the generic post `rotation` (`.rotate()`) is not added
  to a class that has its own. `scaling=LogBase(base, custom_labels)` / `LinearBase(scale_factor)` (scale.py): `x_min`, `x_max`, `x_step` stay the
  positions on the line, `nl_scale_base` / `nl_scale_factor` hold the scale; `number_to_point` goes through `inverse_function` (log of a value <= 0 throws),
  `point_to_number`, tick values, numbers, `LogBase` custom labels (`10^{k}` Integers, in `add_coordinates` too), the Axes origin shift and
  `plot` / `ParametricFunction` sample times follow it, and a log axis keeps its origin tick.
  `plot(colorscale=, colorscale_axis=)` samples the colour per point (`plot_colorscale`) into a stroke gradient towards RIGHT (Manim needs an
  `x_range` for it, and so do we); `plot_surface(colorscale=)` runs `fill_by_value` (the code of `set_fill_by_value`). `plot_derivative_graph` /
  `plot_antiderivative_graph` take the plot keywords; `angle_of_tangent`, `slope_of_tangent`, `i2gc` are live values. `plot_line_graph` is a VDict
  with the keys `line_graph` and `vertex_dots`. `Axes(x_length=None)` is the unit size (the importer keeps the explicit `None`, the export
  writes it back). `x_range=[-10, 10, 2]` keeps its integers (`Value::is_int`, JSON integers, exported without `.0`: Manim's `str(2)` gives no
  decimals); a stored `2.0` still counts as the integer 2 for the label decimals. `ThreeDAxes(axis_config, x/y/z_axis_config, z_normal,
  light_source)` builds the three axes from `NumberLineOptions`; `get_y_axis_label` / `get_z_axis_label` take `rotation` / `rotation_axis`.
  `PolarPlane(radius_config, background_line_style, faded_line_style)` builds the radius axes from `PolarConfig::radius`;
  `add_coordinates(r_values, a_values)` and `ComplexPlane.add_coordinates(*numbers)` (floats on x, complex numbers on y) are ported;
  `prepare_for_nonlinear_transform(n=50)` and `plane.get_vector(coords)` exist. `get_line_from_axis_to_point(index, point, line_config=...)`
  (`dash_length`, `dashed_ratio`, `buff`, `path_arc`; also on `get_vertical_line` / `get_horizontal_line` / `get_lines_to_point`),
  `get_graph_label(dot_config=...)`, `plane.get_coordinate_labels()` / `get_radian_label(number)` (made on a copy: the plane is not changed) and
  the live values `pt2pr` / `point_to_polar` and `get_point_from_function(t)` exist. `input_to_graph_point` on a graph without a function is
  Manim's `binary_search` (tolerance 1e-4). The importer reads `ax.get_x_axis()`, `get_axes()`, `ax.axes`, `plane.background_lines`, `nl.numbers` ...
  as parts in statements. np.arange lengths are numpy's `ceil((stop - start) / step)` (no fudge); ThreeDAxes' sheen gradient asks the axis for its
  edge centres at draw time.
- **Mobjects made by a method.** `MobjectDef::mobject_method` (`graph = ax.plot(...)`, `area = ax.get_area(graph)`, `d2 = dot.copy()`,
  `ax.get_axis_labels()`, `get_vertical_line`, `get_riemann_rectangles`, `plot_surface`, ...): an object entry whose type is the method name
  and whose parameter `mobject` is the object it is called on. Exported and imported as `owner.method(args)`.
- **Values read from the scene.** A parameter value `{"py": "ax.c2p(1, 2)"}` (also as an item of a point list) is evaluated when the object,
  method call or animation is built: `ParamReader::raw` runs `live_values` with the context of the innermost `LiveScope` (set by `evaluate`).
  The importer stores an argument that way when it mentions `object.` for an object of the script (`looks_live`).
- **Built where the script defines them.** `Step::defines`: the objects defined between two steps are built just before the next step, so
  `d2 = dot.copy()` after a play copies the dot as it is then. Objects defined before the first step are built at the start. (They are also
  built for the steps after `t`, with the scene as it is at `t`: the durations of later steps need them.)
- **Parts of objects.** Wherever an object id is expected, `tex[0]`, `group[1][2]`, `group[1:3]`, `ax.x_axis` and `sq.target` work
  (`object_part`; the lookup of `evaluate` resolves them). A method call on a part (`tex[0].set_color(RED)`) is always a Call step.
- **Constructors inside calls.** `VGroup(Circle(), Square())`, `Create(Circle())`: the importer makes objects (`circle1`, `square1`) and
  passes their names; they are dropped again when the statement cannot be imported.
- **Colour lists.** `VMobject::gradient_colors` (`get_area`'s default `(BLUE, GREEN)`): fill and stroke are a linear gradient along Manim's
  `sheen_direction` UL.
- **Fonts.** A family that is not installed is replaced by an installed relative (`available_family` in geometry.cpp: `Menlo` ->
  DejaVu Sans Mono / Consolas...), where Pango, and Manim on the same machine, would fall back to a proportional Sans.
- **Call steps.** `StepKind::Call`: `objects[0].code`, e.g. `sq.set_color(GREEN)` between two plays (before the first step the
  importer puts such calls into the object's method list instead). Takes no time.
- **Animations returned by a method.** `AnimationDef::mobject_method` (`banner.expand(direction="left")`): exported and imported
  as `object.method(args)`. `Create(banner)` is Manim's override (`SpiralIn` of the shapes, `FadeIn` of the M); `Unwrite` inverts
  the order of the submobjects, recursively, while it runs (drawing order included), like Manim's `Write(reverse=True)`.
- **Time-dependent mobjects.** `VMobject::time_updater` (`AnimatedBoundary`) is called at the end of `evaluate` with the time the
  mobject has been in the scene, minus one frame for every play / wait begun since (Manim's updaters get `dt = 0` there).
  `TracedPath` is filled in by `evaluate` too: it evaluates the project at every earlier frame (`EvalOptions::no_traces` stops the
  recursion), so a frame with a trace costs as many evaluations as the trace has frames.
- **Point clouds.** `VMobject::point_cloud` (`PointCloudDot`): the renderer writes `stroke_width` pixels per point, unblended.
- **Stroke colour by position.** `VMobject::color_field` (Manim's `color_using_background_image`, used by `StreamLines`): the renderer
  takes one colour per curve and squares the coverage at the edges, as Manim's image multiplication does.
- **Matrix and Table parts.** The layout is kept in `attrs` and flags (`m_rows`, `t_rows`, `t_elements`, `t_hline`, `h_buff`...), so the
  accessors (`get_rows()`, `get_columns()`, `get_entries()`, `get_brackets()`, `get_horizontal_lines()`, `get_labels()`... in
  `matrix_table_part`) work as object parts (`t.get_columns()[1].set_color(RED)`), `set_column_colors` / `set_row_colors` /
  `add_highlighted_cell` are methods, `get_cell` / `get_highlighted_cell` build the cell, `Table.create()` is the `create`
  animation of a Table and `VMobject::scale` scales `h_buff` / `v_buff` like `Table.scale`. `element_to_mobject_config` reaches
  `make_entry` as an `EntryConfig`; entries are read by `rows_of` (Python escapes decoded, `np.array(` unwrapped, calls kept as text).
- **Brace tips.** A Brace keeps `tip_index`: `get_tip()` / `get_direction()` are live values, `get_text` / `get_tex` build the label
  and `put_at_tip(mob)` moves one (`next_to` the tip along `round(direction)`, buff 0.25).
- **SVG.** `svg_path_points` reads arcs (`A` / `a`) as svgelements does (quadratics from `approximate_arcs_with_quads`); `parse_svg`
  applies `<style>` rules (`*`, tag, `#id`, `.class`, `tag.class`), every CSS colour, `rgba` / `hsl` / 8-digit hex (the alpha goes into
  the opacities), `display:none`, and scales the stroke width with the transform (`implicit_stroke_width`).

- **Text styling.** `TextOptions` (geometry.h) carries `t2c` / `t2f` / `t2g` / `t2s` / `t2w` (also the long `text2color`... names,
  renamed by the importer), `gradient`, `disable_ligatures`, `tab_width` and `color`. Keys are words or `"[a:b]"` slices, counted in
  characters of the text (spaces and newlines count, tabs are `tab_width` spaces). Fonts, slants and weights become Pango attributes on
  the range; colours are set per glyph from the cluster's character index. `Text` takes `color` as the default colour of the characters no
  setting covers (it is no longer applied to the whole family afterwards). `disable_ligatures` turns ligatures off in Pango and builds
  Manim's `_gen_chars` list: one submobject per character of the original text, an invisible zero-radius Dot for each whitespace.
  `line_spacing=-1` is the default (1.3 lines); any other value gives `1 + line_spacing`. `Paragraph` takes `line_spacing` too.
- **New formulas are compiled several at a time** (`prepare_formulas` in project.cpp, called wherever a project has been opened).
  Outside Windows `run_in_dir` (tex.cpp) starts the commands with `posix_spawn`, not `std::system`: macOS lets only one
  thread at a time inside `std::system`, which made the eight threads wait for each other (16 formulas on an M1: 9.6 s
  with `system`, 2.4 s without).
  LaTeX and dvisvgm take about a second for each. A `TexRecorder` (tex.h) makes `compile` write down a formula that is not in
  `media/Tex` and give an empty one; an evaluation at t = 0 under it builds every object, the later steps included, so it finds
  them all; `compile_all` then makes them on up to 8 threads. Windows: 16 new formulas 18 s -> 4.9 s. If a new cache keeps mobjects
  that can contain formulas, it must do nothing while `TexRecorder::current()` is set, as `redrawn` does. Formulas that only
  appear while the timeline plays (`always_redraw` with a new text) are still compiled one by one; digits are not: when numbers
  change in the scene, all ten are made.
- **MathTex parts.** `VMobject::tex_matches` keeps every string and isolated substring with the compiled glyphs it covers (glyph
  leaves carry `attrs["tex_glyph"]`, so the match survives later edits such as BulletedList's dots). `set_color_by_tex`,
  `set_opacity_by_tex` and `set_color_by_tex_to_color_map` compare exactly, as Manim does (`MathTex("x^2")` has no part "x" unless it
  is in `substrings_to_isolate`). `color=` only recolours the glyphs LaTeX left black; `tex_to_color_map` is applied after and wins; a
  Title's underline and a BulletedList's dots stay white.
- **tex_template.** `TexTemplate` (tex.h): documentclass, preamble, post_doc_commands, placeholder, `tex_compiler` (`latex`,
  `xelatex`, `lualatex`...) and `output_format` (`.dvi` / `.xdv`; `.pdf` is not supported). The parameter is a Python expression,
  `TexTemplate(preamble=...)` or `TexTemplateLibrary.default / threeb1b / ctex / simple` (the `TexFontTemplates` are not ported). The importer
  reads `tpl = TexTemplate()`, `tpl.add_to_preamble(...)`, `tpl.add_to_document(...)`, `tpl.tex_compiler = ...` and `config.tex_template = tpl`
  itself and writes the template inline into each `tex_template=` it is used for.

- **Arcs, lines, tips and 3D solids.** Line keeps `ln_*` attrs (start, end, buff, path_arc) for `set_path_arc`, `set_points_by_ends` and
  the rebuild of a zero-length line in `put_start_and_end_on`; Angle keeps `angle_value` (`get_value(degrees=...)`) and the two lines
  (`get_lines()`). `arc_center` is a parameter of Circle, Ellipse, Annulus, Sector and AnnularSector; Sector is `AnnularSector(0, r)`. The tips of an
  arrow take the shaft's `get_color()` (the stroke colour while the fill is invisible); the style keywords of the constructor do not reach them.
  Classmethods are registered under their dotted name (`Circle.from_three_points`, `Angle.from_three_points`, `Line3D.parallel_to`,
  `Line3D.perpendicular_to`). `faces_config` / `graph_config` (vertex_config, edge_config) style a Polyhedron; `o.faces[i]` and `o.graph[i]` are its
  first two submobjects. Cone and Cylinder keep `cur_theta` / `cur_phi` so `set_direction` can undo the old rotation. Dot3D, Line3D and Arrow3D
  hand their style keywords on to the Sphere / Cylinder / Cone; the faces of a Surface carry `u_index` / `v_index` (`set_fill_by_checkerboard`).
  A Polyhedron has Manim's `update_faces` updater (the face points follow the vertex dots; `evaluate` steps frame by frame for it) and one edge line per
  ordered vertex pair. `Line3D(resolution=)` is `(2, n)` for an int and `(u, v)` for a tuple; `Surface(should_make_jagged=True)` calls `make_jagged()`.
  `to_original_color` restores the colour kept in `attrs["orig_color_r/g/b"]` (the `color` argument, else the class's own colour).

## Matching Manim

The audit of December 2026 (every class and function of Manim 0.22.1 against the engine, numbers and pixels) has a file of
its own, [matching-manim.md](matching-manim.md), sorted by area. Read the area there first; where the list below says
something else, that file is right.

- **Text glyphs and TeX strings.** Every glyph of `Text` / `MarkupText` ends with Manim's closing curve (a zero-length curve when the contour was closed already, `manim_close_glyph`), so curve counts match when morphing. `MarkupText` handles `<gradient offset="a,b">` and the deprecated `<color col=>` like Manim (colours first, then gradients). `MathTex` runs `_modify_special_strings` on the joined string (`\left` / `\right` counts, filler, stray `array`). `index_labels(mobject)` is a native object.
- **Matching Manim.** Things that were wrong once and are easy to get wrong again: default `rate_func` is `smooth`
  unless Manim's class says otherwise; `Text` is laid out at `font_size / 4.8` pt and scaled by 0.05 exactly like
  manimpango (glyph advances depend on the layout size); line joins are Cairo's default (miter); a mobject inside
  a group in the scene is drawn once; arrow tips have stroke width 0 and `Arrow` limits its own stroke width;
  tips are submobjects added by `add_tip` (geometry.cpp, `TipableVMobject`): `get_start` / `get_end` are the tip points, and
  `Arrow` / `DoubleArrow` / `Vector` carry `attrs` (`arrow`, `tip_length`, `max_tip_ratio`, `max_stroke_ratio`,
  `initial_stroke_width`) so that `scale`, `put_start_and_end_on`, `set_length` and `scale_to_fit_*` go through `arrow_scale`
  (Arrow.scale: the tips keep their size, `scale_tips=True` scales them); the stroke width of a `DoubleArrow` is limited by the
  shaft without both tips, as in Manim; `Line` / `DashedLine` / `Arrow` take a mobject as start or end (its boundary point towards
  the other end), `buff` is ignored for a line shorter than `2 * buff`; `Circle.surround` takes `buffer_factor`; `Cube(color=...)`
  only colours the strokes (the fill stays `fill_color`); `Line3D.get_start/get_end` are the stored attributes, `Arrow3D.get_end`
  and `Cone.get_start/get_end` follow their `VectorizedPoint` children;
  centres, edges and corners (`get_critical_point`) use the anchors only, widths and heights every point;
  `apply_function` (`Homotopy`, `ApplyWave`) pulls the handles to 1% of their distance before mapping the points;
  `Scene.play` adds the mobject of every animation that is not an introducer (`Animation::setup_scene`);
  `set_fill` / `set_stroke` leave what is not given as it is (Manim's defaults are None);
  `set_opacity` also sets the fill opacity, so `Blink` and `ShowIncreasingSubsets` fill unfilled shapes, as in Manim;
  `SVGMobject` ignores `color` and its shapes keep the default stroke colour of the Manim class they become (white, red for
  circles); a tip class on its own has its base shape's colour (triangle blue, circle red); a mobject that is in the scene
  twice (itself and inside a group) is drawn once, where it comes last; `Succession` shows the mobjects of its later,
  non-introducing animations from the start; `NumberLine` ticks start at 0 and go outwards when the range contains 0;
  `ApplyComplexFunction` moves on straight lines (Manim 0.22 never calls its `_init_path_func`); `ChangeSpeed` only changes the
  rate function and the run time of the animation it wraps; `VDict(show_keys=True)` adds the key label to the member itself;
  `become` copies points and colours only, so a mobject keeps its own `z_index` (and its updaters): the layer set on an
  `always_redraw` mobject stays at every frame (the same for `saved_state`, `target`, the fixed-in-frame flags and the updater texts);
  `m.become(Line(ORIGIN, d.get_center()))` inside an updater builds the mobject from the expression; a colour list
  (`gradient_colors`) is replaced by `set_color` / `set_fill` / `set_stroke` and interpolated by `Transform`; the `z_index` parameter and
  the constructor keyword `z_index=` set the whole family (`set_z_index(family=False)` only the mobject); `generate_target()`
  returns `obj.target` (`tg = d.generate_target(); tg.shift(UP)`); `arrange` takes `aligned_edge`, `coor_mask`,
  `index_of_submobject_to_align`; the path-building methods (`start_new_path`, `add_line_to`, `add_cubic_bezier_curve_to`,
  `add_smooth_curve_to`, `close_path`, `set_points`, ...) follow Manim's dangling-point rules; a `VectorizedPoint` aligns as a null curve.
  Scene settings: `config.background_color` / `background_opacity` / `transparent`, `config.frame_width` / `frame_height`
  are read by the importer (`Project::background`, `background_opacity`, `frame_width`, `frame_height`). With a frame setting the
  camera is `frame_width` wide and `frame_width / aspect` high (as Manim's `resize_frame_shape`; `frame_height` itself is not read by
  the camera but by `to_edge` and the other constants through `frame_config()`, which `evaluate` sets for the project); a project
  without them keeps the editor's rule (8 high). `Exclusion` is two differences; the renderer sorts every family member by `z_index`, not only the top-level mobjects;
  `MarkupText` is laid out with metric hinting off (Manim draws it on an SVG surface) and ignores `line_spacing` (Manim passes it
  to manimpango in an unused argument); a single networkx shell starts at angle pi; the edges of a `DiGraph` run between
  `get_boundary_point`s (the farthest anchor, label included), so they are not exactly radial.
  `Graph` / `DiGraph` keep `graph_info` (vertex names, edge pairs; the submobjects are the vertices, then the edges), so `g[1]`, `g["a"]`,
  `g[(1, 2)]`, `g.vertices[k]` and `g.edges[(u, v)]` find them by name (`object_part`; `GraphInfo::vertex_slot` / `edge_slot` say which submobject is which, because `add_vertices` / `add_edges` append like Manim's `add`); an updater (`graph_update_edges`, Manim's `update_edges`,
  straight edges because Manim reads `buff` / `path_arc` from the whole dict) keeps the edges on the vertices, so a project with a Graph is
  evaluated frame by frame. `vertex_config`, `edge_config` (with `tip_config`), `labels` as a dict (MathTex / Tex / Text), `label_fill_color`,
  `layout_config`, `partitions` and `root_vertex` are read; layouts: circular, shell (`nlist`, `rotate`), spring and random (`seed` uses numpy's
  legacy generator, no seed a fixed start), spiral, spectral, kamada_kawai (L-BFGS), partite and tree (Manim's code), planar (`planar_layout`: networkx' left-right planarity test and `combinatorial_embedding_to_pos`, ported line by line, with CPython's int-set order imitated where networkx uses `set.pop()`; a graph that is not planar raises like networkx). `add_vertices`, `add_edges`, `remove_vertices`, `remove_edges` and `change_layout` are methods (graphing.cpp `graph_*`); `g.animate.add_*` / `remove_*` are `GraphEditAnimation` (the parts are created / uncreated; the graph is edited when the animation begins, an added vertex joins the graph when it is over, as in Manim's `_on_finish`). A DiGraph edge made by `add_edges` is a plain Line without a tip, as in Manim (which then fails in `update_edges`; here the edge just follows its vertices).
  `Variable` keeps its `ValueTracker` as a hidden part (`VMobject::hidden_parts`, copied with the mobject, not in the family); `v.tracker`,
  `v.value`, `v.label` are parts. `BarChart` keeps its values in `attrs` for `change_bar_values` / `get_bar_labels`; `increment_value` exists for
  `ValueTracker` and `DecimalNumber` (the importer folds `t += x` / `t -= x` into it); `t *= x`, `/=`, `//=`, `%=`, `**=` are the methods `__imul__`, `__itruediv__`, `__ifloordiv__`, `__imod__`, `__ipow__` (Manim's names; the Python export writes them as such).
  `DecimalNumber` / `Integer` take `edge_to_fix`, `include_background_rectangle` and complex numbers (`DecimalNumber(1+2j)`: "1.00+2.00i"); `set_value` only merges the keys it recomputes into `attrs` (script attributes stay), and `d.font_size = 96` is the `set` method's `font_size` (scale by new / current). `ComplexValueTracker` keeps (re, im) in `points[0]` (a complex literal is read as `[re, im]`, `ParamDef::or_complex`, exported as `complex(re, im)`). `BarChart` takes `axis_config` / `x_axis_config` / `y_axis_config` / `tips` (the axes are built from `NumberLineOptions`; the bar names use the x axis font size and `line_to_number_buff`), `chart.bars` is its first submobject. `SampleSpace[i]` indexes the last horizontal (else vertical) division; `add_title`, `get_side / top / bottom_braces_and_labels` (the braces and labels are kept on the parts group and `add_braces_and_labels` adds them), `get_horizontal_division` / `get_vertical_division` exist.
  Boolean operations (`closed_curves` / `boolean_curves` in graphing.cpp) first turn every operand loop to Skia's `fix_winding`
  orientation (outer loops counter-clockwise, holes clockwise). Where an edge of one shape lies on an edge of the other, both are
  cut at the other's ends, and the piece is kept by the side the two interiors are on: same side keeps it once for union and
  intersection and drops it for difference; opposite sides drop it for union and intersection and keep A's piece for difference.
  `Label`, `LabeledLine`, `LabeledArrow` and `LabeledPolygram` take `label` as a string (MathTex) or an object (a `String` parameter with
  `ParamDef::or_object`: the project stores `"@id"`), plus `label_config` / `box_config` / `frame_config` dicts (`LabelConfig`
  in tex.h; the keys read are font_size and color for the label, color, buff, fill_opacity, stroke_width, stroke_opacity,
  corner_radius for the boxes). `set_sheen(factor, direction)` sets `sheen_factor` and `sheen_direction` on the family; in a plain 2D
  scene the renderer draws the gradient colour to colour + factor along that direction (Manim's two-row rgbas), in 3D the shading uses
  it. `banner.create()` is a registered animation (`create`, `mobject_method`); on any other mobject it is a plain `Create`.
  After touching geometry or animations run `tools/compare_manim.py` (needs a Python with Manim; `--skip-manim`
  reuses the reference images).

- **Transform paths and `.animate` (scene-removal audit).** `path_arc`, `path_arc_axis`, `path_func` (`utils.paths.clockwise_path()`,
  `spiral_path(a)`, `path_along_arc(a)`, `path_along_circles(a, centre)`, `straight_path()`) and `path_arc_centers` (one centre) are
  parameters of every Transform-like animation, `.animate(...)` and `ApplyMethod` included (`apply_path_params`, registry.cpp). The
  straight-path threshold is Manim's 0.01. `.animate` runs its methods on the mobject itself when it ends (`Transform::on_finish`,
  Manim's `_MethodAnimation.finish`), so `set_z_index`, `set_value` etc. stay. `remover`, `introducer`, `reverse_rate_function` are
  parameters of every animation; `Write(reverse=True)` only inverts the order (Unwrite adds `reverse_rate_function`);
  `int_func=np.floor / ceil / round`. `FadeIn(a, b)` is one Transform of `Group(a, b)` (shift, scale, rate and lag act on the
  group); an Arrow keeps its tip size in `scale=` and in `Grow*` (`Arrow.scale`), `GrowArrow` scales the tips too.
  `TransformMatching*` gives `rate_func`, `lag_ratio`, `run_time`, path parameters to every child, `key_map` pairs parts by hand.
  `Step::group` / `group_rate_func` hold the keywords of `LaggedStart` / `AnimationGroup` itself; `Step::frozen_frame` is `pause()` /
  `wait(frozen_frame=...)`; Add / Remove steps carry the Scene method in `method` (`bring_to_back`, `add_foreground_mobject`,
  `remove_foreground_mobject`, `replace`, `clear`).
- Mobject core (audit mobject-1/3, vmobject-1/2/3): `family()` drops duplicates (last kept) and `push_self_into_submobjects` appends;
  `g[0]` is the mobject itself when it has points, slices with a step work, a VDict keeps its keys in `dict_keys` (`d["k"]`,
  `add({...})`, `remove("k")`). Colour lists make `fill_gradient` / `stroke_gradient`; `joint_type`, `cap_style`, `sheen_*` and
  `background_stroke_*` are VMobject fields drawn by the renderer. `arrange_in_grid` has all Manim parameters; `match_*`, `sort`,
  `shuffle`, `invert`, `make_jagged`, `insert_n_curves`, `get_subcurve` and the point getters are native; `rate_func=lambda ...` is kept.

Shapes: `Rectangle` / `Square` take `grid_xstep` / `grid_ystep` (the lines are a nested VGroup, `r.grid_lines`); `round_corners(radius,
evenly_distribute_anchors, components_per_rounded_corner)` is `Polygram.round_corners` (`mc::round_corners`, the radius list is paired
with the vertices from the second one, as in Manim); `SurroundingRectangle` / `BackgroundRectangle` take several mobjects and
`buff=(x, y)` (a `ParamDef::or_list` Float parameter); `BackgroundRectangle`'s `pointwise_become_partial` only fades the fill
(`attrs["original_fill_opacity"]`); `Polygram` vertex groups may be expressions (`np.sqrt(3)`, `LEFT + UP`); `Polygon(*sq.get_vertices())`
is a live starred item; `sq.side_length = 3` is `scale(3 / sq.side_length)`; `LabeledArrow(color=...)` colours the tip too.

- **Text and Tex sizing.** `Text` / `MarkupText` take `height`, `width`, `should_center` (`place_text` in geometry.cpp: centre or keep the SVG position, height, width; without height and width the 0.05 scale stays); `MathTex` / `Tex` / `Title` / `BulletedList` take `height`, `width`, `should_center`, `organize_left_to_right` (`TexLayout` in tex.h; a height replaces the font_size scale). `t.font_size = x` is the `set` method's `font_size` for Text, MarkupText and the Tex classes and Typst (`text_initial_height` / `tex_initial_height` in `attrs`). `Typst` / `MathTypst` refresh the weight of their lines after every `scale` (`typst_refresh_strokes`) and only recolour black parts with `color`. `.chars` of Text / Paragraph, `Code.code_lines / line_numbers / background`, `Title.underline` and `m.get_part_by_tex("..")` are parts the importer and `object_part` resolve; `fade_all_but` and `sort_alphabetically` are native methods.

- **mobject-core details.** `get_color()` / `get_fill_color()` / `get_stroke_color()` and `get_fill_opacity()` / `get_stroke_width()` /
  `get_stroke_opacity()` read the mobject's own values, not the family's. The alpha of a colour is never drawn (an 8-digit hex colour is
  opaque, as `to_rgba_with_alpha(opacity)` replaces it). `point_from_proportion(alpha)` as an expression fails outside [0, 1] and for a
  mobject without points; `CurvesAsSubmobjects` uses the chained arc lengths of its parts. `VectorizedPoint` has `artificial_width` /
  `artificial_height` (0.01) as its `width` / `height`. `DashedVMobject` keeps `z_index` and submobjects of the source and fails for a
  mobject without points. `copy()` also copies `target` and `saved_state`. `insert(index, mobject)`, `update(dt, recursive)` and
  `x.always.method(...)` (importer: one `add_updater(..., call_updater=True)` per call) exist; an updater's second lambda parameter must be
  called `dt`. The camera splits and closes subpaths with `approx2d_rel` (x, y, `atol + 1e-5 * |b|`); `ImageMobject.set_resampling_algorithm`
  picks PIL's filter, nearest / bilinear / bicubic (`attrs["resampling_algorithm"]`, PIL's numbers); point clouds use `Camera.adjusted_thickness`. The exporter marks
  its empty-timeline `self.wait()` with `# manimcpp: empty timeline`; only that marker makes the importer drop the wait.

- **Colours and shapes (shapes-colours audit).** `Color::to_hex` truncates like `ManimColor.to_hex` (`to_hex_nearest` rounds, for folded
  colours and the picker); `parse_color` raises for an unknown name. `BackgroundRectangle` fills with the project background
  (`FrameConfig::background`). `RoundedRectangle` is `Rectangle` + `round_corners`. Boolean operations read only a mobject's own points.

## Thin native classes

From the coverage step of "Porting a Manim class" in CLAUDE.md:

Some of them are thin: `ArrowTip`, `ShowPartial`, `TransformAnimations` and `ApplyPointwiseFunctionToCenter` only raise in Manim, so their builders throw and
the evaluation shows Manim's message as a warning; `AddTextWordByWord` is Manim's "currently broken" Succession (a letter has
no submobjects, so the text is just there for 0.065 s per letter). `Typst` / `MathTypst` (tex.cpp) compile through the `typst`
Python package (`python` or `MANIMCPP_PYTHON`, like Pygments for `Code`; then the `typst` program) into `media/Tex/typst_*.svg`;
`{{ part : label }}` groups are typeset as their contents and `select()` is not ported. `ImageMobjectFromCamera(self.zoomed_camera)`
is a 16:9 picture 3 high with `view_of` the zoomed frame (the importer makes that frame object). `VMobjectFromSVGPath` takes the
string inside `se.Path("...")`. `manimcpp coverage` also counts `always_redraw`, `expand`, the mobjects made by a method and the
camera frame objects, which are not classes in Manim's API.

Scene membership is family-aware like Manim's `Scene.add` / `remove` / `replace`: `Scene::restructure` dissolves a top-level group that holds a removed or re-added member (its other members take its slot), and `replace` recurses into submobjects. `FadeIn` / `FadeOut` take `target_position`; `play(..., lag_ratio=r)` sets `lag_ratio` on each animation instead of building a LaggedStart.

Scene.play order (scene-removal audit): `Animation::add_to_scene` (`add_mobjects_from_animations`) runs for every animation of a play first, then `setup_scene` + `begin` one by one; `AnimationGroup::add_group` (LaggedStart, AnimationGroup, Succession) adds `Group(*non-introducer mobjects)` as one top-level mobject, so the members go to the end of the scene in animation order. `CyclicReplace` / `Swap` animate a temporary Group that is added the same way (only a Group / VGroup class is used as the group itself). `TransformFromCopy` is `Transform(target, source)` with `interpolate(1 - alpha)`. A wait is a frozen frame (no updater runs, not even the final `update_mobjects(0)`) unless a mobject has an updater that takes `dt`, `frozen_frame=False` or a `stop_condition` (`Step::stop_condition`) is given. `EvalInfo::step_frames` is the whole number of frames Manim writes per step (play: ceil, at least one; static wait: floor) and the video export samples those frames; the time axis of `evaluate` stays continuous. `Succession::begin` hides the members of `ShowIncreasingSubsets` children first (Manim does it at construction).

## Matrix / Table / BraceLabel options (matrix-svg audit)

- `element_to_mobject` may be a class name or `lambda s: Text(s, font_size=24, color=RED)`: the constructor and its font_size / color /
  num_decimal_places are used; anything else warns and falls back to MathTex.
- Table: `line_config` (color, stroke_width, stroke_opacity), `arrange_in_grid_config` (cell_alignment, row_alignments, col_alignments),
  `add_background_rectangles_to_entries`, `entries_background_color`, `include_background_rectangle`, `background_rectangle_color`.
- BraceLabel / BraceText: `brace_config` (sharpness and style), a list `text`, `.brace` / `.label`, `creation_anim`, `shift_brace`,
  `change_label`, `change_brace_label`.
- `SVGMobject(height=None)` is stored as `height: 0` (no scaling); `null` is the default 2.

## Animations audit (other-animations, image-points-fields, moving-zoomed-camera, indication, bezier)

- `Rotate` rotates about the centre and ignores `about_edge` (Manim's `Rotate.__init__` sets `about_point`); `Rotating` passes it on.
- `rate_func` can be a lambda or a call: `squish_rate_func(smooth, 0.2, 0.8)` and `not_quite_there(...)` are written as a lambda;
  `smooth(t, k)`, `there_and_back_with_pause(t, ratio)`, `running_start`, `wiggle`, `exponential_decay` work inside lambdas
  (`rate_function_call`). The lambda evaluator also knows `rotate_vector`, `angle_of_vector`, `angle_between_vectors`, `complex_to_R3`,
  `R3_to_complex`, `midpoint`, `interpolate`, `spherical_to_cartesian`, `cartesian_to_spherical`.
- `TracedPath(f)`: `f` may be any zero-argument callable whose body reads objects (`lambda: d.get_center() + UP`); it is evaluated
  against the objects of every sampled frame (`eval_point_expression`).
- Vector fields keep their function on the object (`tex_string`): `nudge`, `nudge_submobjects`, `get_nudge_updater` (an updater source
  `field.get_nudge_updater(...)`), `start_submobject_movement`, `stop_submobject_movement`, `fit_to_coordinate_system`. `z_range` /
  `three_dimensions` add a third loop, `vector_config` goes to the `Vector` builder. `np.arange` lengths are numpy's (no tolerance).
- `ImageMobject(np.uint8([[...]]))` makes the picture from the pixel list; a name is looked up as given, in `./` and in `assets/` with
  the extensions .jpg .jpeg .png .gif .ico (the first readable PNG). Transform between two same-size images blends the pixels.
- `apply_function` on NumberPlane / ComplexPlane / PolarPlane ends with `make_smooth()` (`make_smooth_after_applying_functions`).
- `camera.auto_zoom(..., animate=False)` is a method of the frame (a Call step); the animation is `auto_zoom` with `animate=True`.
  `activate_zooming(animate=True)`: the camera step only registers display and frame (foreground); the zoom-in play adds the frame, the
  pop-out play the display; the export is `activate_zooming(animate=True)` again.
- `Project::scene_base`: a scene class the engine does not run (VectorScene, LinearTransformationScene) is kept as the base class of the export.
- Point clouds (PMobject): `VMobject::point_colors` is Manim's `rgbas` (one colour with alpha per point; empty = `stroke_color`).
  `add_points`, `set_stroke_width`, `thin_out`, `filter_out`, `sort_points`, `set_color_by_gradient`, `set_colors_by_radial_gradient` and
  `Mobject1D.add_line` are methods; `Point` is a one-point cloud (BLACK, stroke 4). `fade` and `set_opacity` do nothing to a point cloud and
  `set_opacity` does nothing to a `Group` / `PGroup` node (Manim's Mobject has neither); `ImageMobject.set_color` tints the pixels.
- `stroke_opacity=[a, b]` on a `TracedPath` (`VMobject::stroke_opacities`): one opacity per colour row, a gradient along the sheen direction.
- `MoveAlongPath` and `PhaseFlow` keep the updaters of their mobject (`suspend_mobject_updating=False`); `Homotopy` and its subclasses suspend them.
  `Circumscribe` is always a `Succession`; `FocusOn(mobject)` follows the object; `Wiggle` reads the centre of the live mobject per member.
- Importer: `self.camera.frame_center = x` is `frame.move_to(x)`, `frame_width` / `frame_height` assignments are `stretch_to_fit_width` /
  `stretch_to_fit_height`; `X.__name__` of a Manim class is its name and `A is B` between classes is decided (Indications scene);
  `zoomed_camera_config` / `zoomed_camera_image_mobject_config` colours and the display frame config are read.
- `pointwise_become_partial` keeps only the needed curves (no degenerate padding); the arc length uses 9 chords per curve; a two-curve loop
  is smoothed as a closed curve; the path functions fall back to OUT for a zero axis.
