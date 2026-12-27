# Matching Manim: the audit of December 2026

Every class and function of Manim 0.22.1 was compared with the engine: the numbers of the objects and the pixels of the
frames. This is what turned out to be different from what one would expect, area by area. All of it is copied from Manim
on purpose; read the area before you change it. The older list is in [engine.md](engine.md#matching-manim); where the two
disagree, this file is right.

## Placing and mapping mobjects

- The box of a Group / Mobject / PGroup, an image or a point cloud counts every point, handles included
  (Mobject.get_points_defining_boundary); only a VMobject uses its anchors. VMobject::is_vmobject() decides; the
  outermost object decides for its whole family. get_boundary_point follows the same rule. FadeIn / FadeOut of several
  mobjects and a slice of a Group are Groups.
- SurroundingRectangle / BackgroundRectangle are centred on Group(*mobjects), i.e. the all-points box. Underline is
  match_width (all points) then next_to(DOWN) (critical point). Cross is replace(stretch=True): width / height, then
  the critical-point centre.
- apply_function / apply_complex_function: a VMobject drops about_point / about_edge and scales the handles by 0.01
  around the map; a Group uses about_point / about_edge and maps every point directly.
- apply_matrix: any shape up to 3 x 3 placed into the identity; entries are expressions; np.array, rotation_matrix,
  np.identity / np.eye, np.diag and scalar * matrix are read; m @ m is not.
- mob[index] (index_of_submobject_to_align in next_to and arrange): the mobject itself is item 0 when it has points.
- arrange_in_grid: buff is a number or (h, v); row_heights / col_widths accept [..] * n, [..] + [..], *[..] * n,
  np.array(..); a negative size swaps the sides of the cell.
- to_edge / to_corner keep the z part of the direction (target z = 0).
- Circle.surround's fourth positional argument is buffer_factor; limit: a positional 0.25 there is taken as the
  default 1.2.
- replace(stretch=True) uses the width / height properties (VectorizedPoint: 0.01).
- set(a=.., b=..) is one setattr per keyword in the order written (the importer splits it into one set call per
  keyword); depth is a setter (scale_to_fit_depth).
- A method that throws while .animate builds its target is a warning; the play keeps its time.
- New methods: arrange_submobjects, arrange(submobject_to_align=), set_coord, rescale_to_fit, apply_to_family(lambda
  m: m.method(...)), sort(submob_func=lambda m: number). New values: get_coord, length_over_dim, is_off_screen.

## Arcs, circles, attributes of an object

- Attributes of an object are values wherever a number, point or colour is expected (keyword, positional, inside a
  list, in arithmetic): width, height, side_length, radius, start_angle, angle, arc_center, inner_radius,
  outer_radius, num_components, corner_radius, buff, fill_opacity, stroke_opacity, stroke_width, z_index, color,
  fill_color, stroke_color. They are read when the object that uses them is built.
- The arc attributes are what Manim's __init__ stored, not geometry: scale() leaves them. Sector(radius=2).radius is 1
  (Arc's default; outer_radius is 2). Annulus.radius is the outer radius. AnnularSector.radius is 1. ArcBetweenPoints
  / CurvedArrow / TangentialArc: radius is the distance of the start to the centre (the absolute value of a given
  radius), start_angle 0, arc_center ORIGIN. Dot.arc_center is the point. They are kept in attrs as "@radius",
  "@angle", ..., the same store mob.set(name=value) uses.
- Color is the property get_color() (fill colour when the fill is visible), not the constructor's colour. fill_opacity
  / stroke_opacity / stroke_width are what set_fill / set_stroke stored last.
- num_components reaches Arc.__init__ from Circle, Dot, Ellipse, ArcBetweenPoints, CurvedArrow, CurvedDoubleArrow,
  AnnotationDot, LabeledDot, TangentialArc, Circle.from_three_points, and from the dicts of ArcPolygon's arc_config.
- ArcBetweenPoints and Line(path_arc=...) start from Arc(start_angle=0) and are turned by put_start_and_end_on; that
  matters when the ends differ in z.
- TangentialArc: corner multiplies the unit vectors. The angle comes from their directions, the tangent points and the
  orientation from the scaled vectors.
- Circle.surround(mobject, dim_to_match, stretch, buffer_factor): the fourth positional argument is the factor.
  Mobject.surround has buff there. Both are stored as null when not given.
- Wiggle: each family member with points is reset, then scaled and rotated together with its submobjects (an Arrow
  through Arrow.scale) about the centre of the whole mobject as it is at that moment. The frame before therefore
  matters; Wiggle::interpolate replays every frame of the play from the start state, so evaluate() stays stateless.
- DrawBorderThenFill / Write outline: a member with points sets stroke colour and width on its whole family, parent
  first, so submobjects of a mobject with points get the parent's stroke colour for the outline. A VGroup has no
  points and changes nothing.
- arc_config (and every dict parameter read by py_dict_items) may be written as dict(key=value) or as a | b.
- get_first_handle() / get_last_handle() are values (points[1], points[-2]; DashedLine: of the first / last dash).
- Known limit: Circle().add_tip() is a gigantic circle in Manim (rounding noise of a closed path); here the circle
  stays.

## Mobjects as state: become, targets, updaters

- become() and restore() write into the existing family: submobjects are aligned (null_point_align,
  add_n_more_submobjects), then only points and colours are copied per member. Updaters, z_index and other attributes
  stay.
- A remover (remover=True, Uncreate, ...) leaves the mobject in its end state; only FadeOut and ShowPassingFlash put
  it back.
- wait() updates every mobject once with dt=0 before its first frame.
- The end of an animation runs resume_updating(), which is one update with dt=0 (once more for an AnimationGroup); an
  AnimationGroup suspends its mobjects before the children begin.
- Rotate is a Transform to the rotated copy along circles (path_arc); Rotating is become(start) plus a rotation about
  the current centre.
- .animate replaces mobject.target.
- Group.set_fill / set_stroke do nothing (Mobject's versions).
- partial_bezier with the end before the start gives the reversed part.
- New native methods: align_data, align_points, align_submobjects, null_point_align, push_self_into_submobjects,
  add_n_more_submobjects, interpolate, interpolate_color, reset_points, force_direction; new parameters:
  set_opacity/fade family=, clear_updaters recursive=, add_background_rectangle buff=.

## Lines, arrows, tips, angles

- Tips: position_tip is Manim's. Anchor is get_start() / get_end() (the point of a tip already there), handle
  points[1] / points[-2] (DashedLine: of its first / last submobject). A line without length turns the tip to the
  LEFT. The tilt out of the plane happens once per line (attrs "tip_axis" = Manim's _init_positioning_axis).
- self.tip / self.start_tip: the tip add_tip put there last (attrs at_start 0 / 1). An older tip at the same end stays
  a submobject with at_start 2 / 3 and is not popped by Arrow.scale. current_tip(m, at_start) in geometry.h is the one
  place that decides.
- The "scale" field of an object means obj.scale(k): for an arrow that is Arrow.scale (tips kept, stroke width
  limited). surround ends with it too.
- Arrow() keeps Line's ln_* attributes (start, end, buff, path_arc); DashedLine has them too. set_path_arc,
  set_points_by_ends, generate_points, init_points work on every line and change only its own points. The buff is
  measured against get_length() with tips.
- Line, DashedLine, TangentLine take tip_length and tip_style (kept for later add_tip calls; the style is the text of
  hidden part "tip_style"). TangentLine takes buff and path_arc.
- Angle: radius / dot_radius None is NaN in geometry.h (a negative radius is a value). line_intersection is parallel
  only when z == 0 exactly. Parallel lines: angle_value 0.
- DashedLine always goes through DashedVMobject; partial_bezier (math.h) uses Manim's portion matrix, because the
  number of dashes is a ceil on the length of the shortened line.
- Wiggle replays the frames from the start (needs fps, like PhaseFlow): each member with points is reset, then scaled
  and rotated with its family about the mobject's centre of that moment; Arrow.scale for arrows. Families over about
  2e8 point operations are done from the starting state only.
- coordinate_label: entries are str() of the floats ("2.7", "1.0") or rounded integers without "-0"; other keywords go
  to Matrix.
- color=[RED, BLUE] in a constructor stays one colour on purpose: Manim draws the first colour only.

## Colours, sheen, groups

- Colours are Manim's rgba rows (fill, stroke, background stroke). A colour list and an opacity list of different
  length are stretched as update_rgbas_array does (row i of n is row int(i/n*m)); one colour with a sheen factor gets
  the lighter second row; set_sheen(0) keeps the rows it had.
- set_sheen on a group sets stroke and fill of every member to the group's first colour (white for a VGroup), as Manim
  does.
- Rotate / flip / Rotating turn sheen_direction; Rotate and Transform / .animate interpolate sheen factor and
  direction linearly, and the colour rows row by row.
- Sheen directions the constructors leave: Text and MarkupText DL, MathTex / Tex DL with parts UL, DecimalNumber
  glyphs UL, triangle arrow tip (1,-1,0), ArcBetweenPoints turned as put_start_and_end_on does.
- match_style is set_style(**get_style(), family=False): sheen only when the other has one. copy_style is the exact
  copy (restore, DashedVMobject).
- Text / MarkupText: color, t2c and gradient colour the fill only; glyph strokes stay white.
- shade_in_3d in a 2D scene: the gradient runs between points[0] and the point Manim's camera takes, not across the
  bounding box.
- fill_opacity / stroke_opacity written as attributes (m.fill_opacity = x, set(fill_opacity=x)) draw nothing
  different.
- Equal rows are stored as one colour (only matters for a later shorter list).
- A mobject is a member of a group once: VGroup(a, a) keeps the last, adding a member again moves it.
- VDict: d[key] = m replaces the member, show_keys also labels members added later, zip(...) and lists of pairs are
  accepted.
- New methods and keywords: family= on set_opacity / fade / match_style, force_direction, append_vectorized_mobject,
  scale_handle_to_anchor_distances, set_anchors_and_handles, set_location / get_location, get_num_points, shade_in_3d,
  make_smooth_after_applying_functions, pre_function_handle_to_anchor_scale_factor, background_stroke_color as a list,
  opacity lists on set_fill / set_stroke.
- joint_type and cap_style written as attributes apply to that mobject alone.

## Polygons, labels, boolean operations

- Boolean operations follow pathops: Union puts all contours in one path and simplifies it (opposite directions leave
  the overlap empty); Intersection / Difference / Exclusion use non-zero winding per operand; Intersection of several
  is pairwise in order. Straight sides on one line are joined, CLOSE adds a zero-length line, a contour starts at an
  operand's first point when that is a vertex. Not Skia's: contour order, start points where Skia chooses, loop
  pairing at crossings (Create / Transform of such results can differ).
- Rectangle's positional order is color, height, width. RoundedRectangle: corner_radius first, may be a list of four;
  grid_xstep / grid_ystep work on RoundedRectangle, SurroundingRectangle, BackgroundRectangle. Grid lines take only
  `color` from the rectangle.
- Cross has its own stroke_color (second positional), applied to both lines.
- RegularPolygon / RegularPolygram / Star: n and density are not clamped (n <= 0 is an error); Star(start_angle=None)
  is 0 for even n, TAU/4 for odd n; Polygram() and one-vertex groups are kept.
- BackgroundRectangle.set_style(fill_opacity, **kwargs): black, stroke width 0, that opacity, the rest ignored.
- A BackgroundRectangle without a colour takes config.background_color (Project::config_background, "" = black), not
  self.camera.background_color. The export writes a module-level config.background_color when it is set. One value per
  project (a change in the middle of construct() applies to all).
- Label: box_config = BackgroundRectangle's keywords, frame_config = SurroundingRectangle's, label_config = MathTex's;
  values are Python expressions; buff may be a pair; unknown keys give a warning. MathTex quirk measured in 0.22.1:
  stroke_color alone also sets the fill, fill_color alone leaves the stroke WHITE whatever `color` says.
- ConvexHull is QuickHull (utils/qhull.py) with `tolerance`; the vertex set is Manim's, the start (leftmost vertex)
  and direction (counter-clockwise) are ours because Manim's change with PYTHONHASHSEED.
- Parts: rect.grid_lines[i], line.label, label.frame / background_rect / rendered_label, arrow.tip / start_tip,
  text.background_rectangle. Attributes: start_angle, corner_radius, buff (numbers), side_length with += and /=.
  add_background_rectangle takes buff (also a pair), stroke_width, stroke_opacity, corner_radius.
- Live expressions: len(obj.get_vertices()) and obj.get_vertex_groups()[i][j] are evaluated.

## Planes, plots, areas

- PolarPlane: radius numbers have 1 decimal place unless radius_max and radius_step are both ints in the script (the
  step is an item of a NumPy array). azimuth_units=None is a value of its own (plain fractions, 1 ray). x_axis_config
  / y_axis_config are taken.
- faded_line_style changes only the keys it names: the faded lines are Line() (white, width 4) and Circle() (red,
  width 4). Line styles take colour lists, fill keys and sheen.
- NumberPlane: x_range=None is [-7, 7, 1]; a reversed range puts its first end at the origin; LogBase scaling is kept;
  axis_config stroke_opacity applies to the line and the ticks, not the tip.
- Lines from an axis (get_vertical_line, get_horizontal_line, get_lines_to_point, get_line_from_axis_to_point,
  get_vertical_lines_to_graph, get_T_label): any line class and any line_config key; color (white) and stroke_width
  (2) are written into line_config.
- get_T_label: label_color only for a string or number label.
- get_area: Polygon(**kwargs).set_opacity(opacity).set_color(color): opacity and color win over fill_opacity /
  stroke_color keywords.
- plot_implicit_curve is stretched by the unit sizes and shifted to the origin: it does not turn with rotated axes;
  the axis scaling is applied to the function's arguments; one-point curves are kept.
- get_riemann_rectangles: base line from the raw y range (LogBase); any mobject as graph when x_range is given.
- ComplexPlane.add_coordinates / get_coordinate_labels: one VGroup on the plane (x numbers, then imaginary); the unit
  i stays for every number after the first imaginary one; direction and buff reach the numbers.
- PolarPlane.add_coordinates adds VGroup(x_axis, angle labels); the x axis is in the plane twice, and VMobject::copy
  keeps it one mobject (attr shared_parts).
- np.arange is first + k * (second - first), np.linspace k * step + start with the last value exact.
- Parts known by name: plane.coordinate_labels, secant group dx_line / df_line / dx_label / df_label / secant_line,
  graph label .dot (marked with attrs part_<name>).

## Text, MarkupText, Code

- Text is a port of Text._text2settings + manimpango.text2svg: one Pango layout per styled range and per line, drawn
  at (30 + widths before it, 20 + line_spacing * line). So there is no kerning or ligature across the edge of a t2c /
  t2f / t2s / t2w range, gradient and t2g shape every character alone, and a t2f font sits by its own ascent (top
  aligned, not on the baseline).
- Each glyph outline is taken at the origin (Cairo rounds to 1/256 there) and moved by the pen position as a double;
  the start of each layout is rounded to 1/256 like cairo_move_to. One submobject per glyph, not per cluster.
- Glyphs of Text, MarkupText and Paragraph have the fill colour only; the stroke colour stays white. The top object
  has the colour in both. set_color, MarkupText gradient= and the <gradient> / <color> tags colour both.
- Colours of t2c, gradient and t2g are truncated to 8 bits (to_hex). Two styles on one character raise Manim's
  "Ambiguous style" error.
- A piece of text wider than config.pixel_width points wraps (FrameConfig.pixel_width, set by evaluate; default 1920),
  so the result depends on the project's pixel width, as in Manim.
- should_center=False leaves the text at its SVG position, which starts at (30, 20).
- disable_ligatures: the dots for blanks have 36 points, fill and stroke opacity 0, and are skipped by the style
  keywords (attrs text_space).
- MarkupText is drawn with pango_cairo_show_layout on an in-memory Cairo SVG surface and read with parse_svg, as Manim
  does: underlines (single, double, low, error), overlines, strike-through, their colours, <span background> boxes (a
  submobject before the glyphs), hex boxes, and no submobject for a colour emoji. Text takes the same route only when
  a character has no font. This needs Cairo's SVG surface (present in vcpkg, Homebrew and the Linux packages); without
  it the old run loop is used.
- Paragraph passes every keyword except line_spacing and alignment to Text (color, t2c, gradient, tab_width, width,
  height ...). New: _set_line_alignment, _set_all_lines_alignments, _set_line_to_initial_position,
  _set_all_lines_to_initial_positions, .lines_text, .lines_chars.
- Code: paragraph_config goes whole to Paragraph (disable_ligatures is True by default; with False the colours are
  applied by character index over glyphs without blanks, as Manim does). Tokens with no span in Pygments' HTML
  (Token.Text) keep the foreground fill and the white stroke. background_config reads stroke_opacity. Unread keys
  print a note. The token cache key changed, so media/Code files are made again.
- become(): the parts of both objects are aligned as for a Transform (Manim does not pass skip_point_alignment down);
  the other object keeps the added curves. Only the script-level become method, not always_redraw.

## Creation, fading, growing

- get_sub_alpha is not limited to 0..1: a rate function that does not limit itself runs past the end with lag_ratio.
- FadeOut.clean_up_from_scene is interpolate(0): with reverse_rate_function, or a rate function that does not start at
  0, the object stays faded; it also runs when remover=False.
- ShowSubmobjectsOneByOne and the cursor of UntypeWithCursor depend on what earlier frames left; the engine replays
  the calls of the play up to the frame.
- int_func takes np.floor / ceil / round / trunc or a lambda; a negative count is a Python slice.
- Members without points are never interpolated: FadeIn leaves the opacity of a DecimalNumber itself alone, and
  set_value() paints its digits with it.
- SpiralIn takes its places from a copy made at construction; updaters of the members do not move them.
- A MathTex / Tex itself has fill and stroke opacity 0, its parts are plain VGroups (fill opacity 0, stroke width 4),
  only the glyphs take fill_opacity=.
- A glyph made with color=BLACK keeps a white stroke of width 0, which Write draws first (also the label of
  LabeledDot).
- Unwrite ignores rate_func, as in Manim.
- Known limit: FadeIn(n) together with ChangeDecimalToValue(n) can differ by a fraction of a pixel.

## Transforms

- FadeTransformPieces stretches a piece to mobject.width / height, which is 0.01 for the VectorizedPoint that fills up
  a mobject without members.
- play() sets path_arc, path_func and path_arc_centers on the finished animation (setattr); TransformMatching... is a
  group, so play(..., rate_func=) is the group's rate function.
- FadeTransform and TransformMatchingShapes replace the saved state of their mobjects.
- The updaters of a Transform's target run while the animation plays.

## Pictures, point clouds, SVG

- ImageMobject.set_opacity changes only the picture; fade(d) is set_opacity(1 - d) and then fades the submobjects.
- Images are drawn with PIL's perspective transform (nearest / bilinear / bicubic), no longer with a Cairo filter.
- image_mode takes RGBA, RGB and L; a 16-bit grey PNG is cut at 255 as Pillow does.
- Point clouds: align_points stretches the shorter array (point int(i / n * had)); Transform blends rgbas point by
  point; set_color replaces every row with alpha 1.
- SVGMobject: constructor style keywords stay with the empty parent; id_to_vgroup_dict["name"] is a part reference
  (attrs "svg_group:<name>" on the shapes).
- Known limit: an edge of a picture exactly on a pixel boundary may gain or lose one line of pixels.

## Number lines, axes, graphs of functions

- A NumberLine step of 1.0 (float) gives its numbers one decimal place, 1 gives none.
- fill_color / fill_opacity of a NumberLine (also in axis_config) go to its ticks; its tip is filled with the line's
  colour.
- Whether the last tick is drawn depends on include_tip of the constructor, not on a tip added later.
- Plotted points and p2n use Manim's interpolate(), (1 - t) * a + t * b, term by term; get_area compares them with its
  limits to the last bit.
- ThreeDAxes numbers take the axis colour, and the sheen of an axis is drawn in a 2D Scene too.
- A function the small evaluator (expr.cpp) cannot read is run by the runner's interpreter (set_lambda_runner).
- Not matched: the draw order of an always_redraw group that gains submobjects during a play; Manim's process-wide
  digit cache.

## Formulas, numbers, matrices, tables

- A formula or SVG has its own colour and nothing visible of its own (fill opacity 0, stroke width 0); its parts are
  plain white VMobjects that no keyword reaches; only the glyphs are drawn.
- sheen_* and background_stroke_* keywords of a formula or SVG stay on the mobject and do not reach the glyphs. Brace
  turns its own sheen direction.
- DecimalNumber gives its style to its whole family.
- mob_class of DecimalNumber takes MathTex, Tex, Text and SingleStringMathTex. Manim's cache of digits is global, so
  in Manim the first class used for a character wins; this is not copied.
- The updater of a Variable sits on its value.
- element_to_mobject takes any class or lambda in every matrix and table; bracket_config takes all keywords of
  MathTex.
- Brace.get_tip() is a point.
- Manim leaves t2g out of the file name hash of a Text: clear media/texts before comparing two texts that differ only
  in t2g.

## Graphs, charts, vector fields

- During a play, objects with equal z_index are drawn in the order of Manim's moving-mobject lists, which can differ
  from the order at rest.
- Labels and vertex_mobjects given to a Graph are the objects themselves, not copies.
- anim_args / .animate(...) arguments of graph edits apply to the parts and to the group; edit animations suspend the
  graph's updater.
- kamada_kawai follows scipy's L-BFGS-B, spectral LAPACK's dgeev; repeated eigenvalues can still give another basis.
- StreamLines in field colours, strokes and fills, are multiplied by a background image of every fifth pixel, enlarged
  bicubically.
- BarChart: the y step is round(max / y_length, 2) as Python rounds it, labels are str(value).
- ObjectTypes (project.h) is a guard inside evaluate that tells which class an object has; it holds nothing between
  frames.

## Scenes and timing

- A play has ceil(run_time/(1/fps)) frames and a still wait int(duration/(1/fps)), in float arithmetic; run times keep
  all their digits.
- run_time, rate_func and lag_ratio given to play win over those of a group.
- The Group of an AnimationGroup is a mobject of the scene: nested groups update a member with an updater twice;
  updaters of what an introducer in a group brings in are not suspended before its copy is made.
- AnimationGroup(group=g) leaves g in the scene.
- All .animate of one mobject share the last target, also inside nested groups.
- Indicate(color=None) is stored as "none": no colour change.
- Rate function values may go over 1; their parameters can be given by name.
- Stop conditions are resolved at the project's fps. Plays in next_section(skip_animations=True) write no frames.
- An updater whose function has a parameter named dt gets dt, also with a default.

## Indication, movement, speed

- A play is evaluated frame by frame when MaintainPositionRelativeTo, FocusOn(mobject) or MoveAlongPath follows
  something that is animated in the same play, or a Blink shares its mobject: what comes later in the play has not
  moved yet, so they are one frame behind.
- Rotate and Rotating put the style of the start back at every frame.
- Rotate ignores about_edge; path_arc / path_arc_axis / path_func replace the circle it moves on.
- Blink is a Succession: its Group goes on top of the scene, and after its last child it leaves the mobject alone.
- Flash: the lines are one group in the scene; rate_func and lag_ratio in the call belong to the single flashes.
- Circumscribe: run_time is that of the two halves; lag_ratio shortens the whole.
- ChangeSpeed: np.piecewise answers in the type of its argument, so at alpha = 1 a result of 0.999... becomes 0 and
  the animation can end at its start (e.g. speedinfo={0.5: 2, 1: 2}). Copied from Manim on purpose.
- Homotopy's apply_function_kwargs have no effect in Manim (VMobject.apply_function does not pass them on), so they
  are ignored.
- Indicate(color=None) keeps the colours (stored as "None"); a colour list is a gradient in Indicate, Flash and
  FocusOn, the first colour in Circumscribe.

## Updaters

- What is drawn before the first moving mobject is one static picture per play / wait: a mobject there that an updater
  moves shows its new place only in the next play.
- Scene.add_updater runs after the mobjects' updaters; it is a Call step on self.
- wait_until and stop_condition end with the first frame at which the condition is true; the importer works out that
  duration.
- Attributes set on a mobject (m.velocity) are kept as VMobject::attrs, arrays as numbered items.
- Updater tuples may hold walrus items, (x_was := m.get_x(), m.shift(...)), to keep a value read before a call.
- Step boundaries have a tolerance of 1e-9.

## Colours, random numbers, helper functions

- m.animate.shuffle() shuffles twice, the target and then the mobject itself when the animation ends.
- A colour tuple that is not all floats is 0..255, so ManimColor((1.0, 1, 0)) is nearly black; an HSV's darker /
  lighter / invert work on h, s, v.
- bezier([...])(t), squish_rate_func(f, a, b)(t), not_quite_there(f, p)(t), center_of_mass([...]),
  line_intersection(l1, l2) and the keywords of rate functions are read.
- tex_template takes TexFontTemplates.<name> (table in src/core/tex_fonts.h) and calls on a template (.copy(),
  .add_to_preamble(...), .add_to_document(...)).
- Colour channels outside 0..1 are stored clamped to 8 bits.

## The renderer

- The background is written as bytes, int(value * 255), not multiplied with its opacity; a transparent PNG is Manim's
  raw pixel array.
- A computed colour is kept with 16 bits a channel ("#RRRRGGGGBBBB" inside a project, ManimColor((r, g, b)) in the
  Python export).
- Glyph outlines and positions are rounded to 6 decimals like Cairo's SVG file, then flipped, centred, closed and
  scaled in Manim's order; this is what makes text edges identical.
- color=[A, B, C] with sheen_factor in a constructor is three rows of A, the last one lighter; fill_color= /
  stroke_color= lists stay.
- When the script sets the frame or a size that is not 16:9, the camera is exactly config.frame_width wide
  (CameraConfig::fixed_width) and the height follows the pixels.

## Exact and fast render

- The list "Where it is NOT the exact render" is out of date. Points (1) Wiggle next to other animations and (2)
  TracedPath no longer differ.
- The exact render plays every frame (stepping, one_pass) also without updaters when a frame depends on the one
  before: two animations of one mobject or of a group and its member, UpdateFromFunc that adds up, MoveAlongPath next
  to an animation of its path, ChangingDecimal / ChangeDecimalToValue, TypeWithCursor, a Succession whose rate
  function runs back. A new animation of that kind goes into reads_live / runs_back in evaluate.
- one_pass is now only switched off by a play too short for one frame. TracedPath, frozen waits and
  frame_center=mobject no longer do it. EvalOptions::traces / no_traces and TraceMemo are not used any more.
- The camera trackers stand still in wait(frozen_frame=True), and a step of n frames turns them (n - 1) / fps.
- move_camera(frame_center=mobject) reads the centre when it is called.
- Wiggle writes only points, never style.
- The time in a play is k * (1 / fps), not k / fps.

## Cameras, vector scenes

- config.background_color changed inside construct() holds for later background rectangles only; earlier ones keep
  their colour.
- The camera step has background_color, valid from that moment.
- ZoomedScene: the zoomed frame's height is its width times the display's pixel height / width; the display frame lies
  inside the display; the zoomed camera has its own background colour and opacity; the pop-out sees only what moves;
  FadeOut of the display leaves its picture opaque.
- Frame settings of a plain Scene's camera have no effect after the first picture.
- camera.frame starts as config.frame_width by that width over the aspect ratio; default ranges of NumberLine and Axes
  follow config.

## Manim's documentation examples

- After move_camera the camera's trackers stay in the scene, so a later play that moves something that was there
  before them redraws everything (depth-sorted), not only what moves; stop_ambient_camera_rotation,
  stop_3dillusion_camera_rotation and clear take them out.
- Dot([p]) with a one-row list is the point p; *p works in lambdas, in calls and in lists.

## Scripts that compute, groups of animations

- A group of animations only applies what has started; its run_time is the group's, also with one animation.
- Several .animate of one mobject in a group go to the last target.
- Rotate takes its centre when it is made.
- Dashes are counted with Manim's rounding; frame times and dt are Manim's to the last digit.
- The target of a Transform is updated too; UpdateFromAlphaFunc keeps the members of a group.
- LaggedStartMap passes keywords and rate_func to the animations.
- ManimColor made from numbers: Manim's rounding, to_hex truncates.
- Points can be kept on a mobject (m.vel = np.array(...)).

## Three dimensions

- The Cairo context of Manim's camera is cached: when the frame centre of a ThreeDScene changes after the first drawn
  frame, the Cairo matrix keeps the first centre and only project_points uses the new one. Camera3D::cairo_center
  copies that; evaluate recomputes it from the timeline.
- A shaded mobject (shade_in_3d) with several fill or stroke colours keeps its first two rows, each lit at its corner
  (ThreeDCamera.modified_rgbas); one colour is used twice.
- self.camera.should_apply_shading = False is a camera step ("should_apply_shading") and turns the shading off.
- Polyhedron: the graph has Graph's updater too, so edges follow moved vertices, in the next play. Neither updater
  takes dt, so a wait before it is a still picture. graph_config vertex_type accepts Dot and Dot3D.
- resolution=None is (24, 12) for Sphere and Dot3D and (24, 24) for Torus. set_fill_by_value without a colorscale
  changes nothing.
- get_direction() of Cone / Cylinder / Line3D / Arrow3D is the attribute `direction` as it was given, not normalized.
  depth and get_depth() are read like width and height.
- Known limits: ConvexHull3D's order of faces and number of graph edges is random in Manim (salted hashes), ours is
  fixed. Faces with equal depth up to rounding can show a thin border differently (up to about 36 in a channel).
- LabeledPolygram: many places can be equally far from the edges, and Manim takes the one Python's heapq hands out first.
  polylabel copies heapq's steps and NumPy's order of operations, without fused multiply-add (Clang on ARM): 400 of 400
  polygons agree (323 before). What still differs, with pictures: docs/differences/README.md.
