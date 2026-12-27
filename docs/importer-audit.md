# Importer and runner: the audit of December 2026

What the importer (`python_import.cpp`) and the runner (`py_run.cpp`, and `tools/flatten_manim.py` with real Python)
read since the audit of December 2026, area by area. The general description is in [importer.md](importer.md).

## Found with the 395 examples of Manim's documentation

- `tracker += 1.5` / `-=` is increment_value, `*=`, `/=`, `//=`, `%=`, `**=` are set_value, `tracker + 1` is a new tracker
  (runner and flatten_manim.py). `+=` on a tracker or a group does not give the name another object, so such a script
  does not need a run because of it.
- `ax.p2c(p)`, `point_to_polar(p)`, `input_to_graph_coords(..)` are arrays of two (three) numbers in the runner, not points.
- `@override_animate(method)` works in the runner.
- A number is never written as a colour: `sum(layers) + 1` stays a number (`fold_colors` folds only what is a colour itself).
- `len([k for k in table.get_rows()])` counts the parts; a comprehension that cannot be counted, and
  `color=getattr(Colors, name)`, leave a note, so the script is run.
- `turn_animation_into_updater(Write(w))` takes `w` as it is at that line: a step, when `w` was arranged before it.
- The engine builds an object just before the next step. What asks it for a length or for points therefore adds a step at
  the end (`probe__`).

## Placing and mapping mobjects

- After the timeline has started, a mobject made inside a call (g.add(Circle()), a.next_to(Square(), UP)) becomes an
  object of the script and the Call step names it; become(Constructor(...)) is still made when the step runs.
- generate_target() and name.target.method() work after the first play (Call steps).
- VGroup(...) + Constructor() is read; Constructor().get_pieces(n) and other mobject-making methods chained on a
  constructor are read (the constructor gets a name of its own).
- For m in g.get_family() / g.family_members_with_points() is unrolled over the parts; not for Graph, VDict or
  SampleSpace members.
- If a.is_off_screen(): is worked out from the object as it is at that point of the script.
- A function given by name where a lambda is expected (np.exp) is read as lambda x: f(x).
- *[x] * n in an argument list is repeated, then unpacked (not when x is a constructor).
- Not converted: apply_points_function_about_point.

## Arcs, circles, attributes of an object

- Positional constructor arguments fill Manim's parameters in the order of Manim's signature (data/manim_api.json), up
  to the first parameter the registry does not have or to *args; the rest follow in the registry's order. Circle(2,
  BLUE), Dot(UP, 0.3, 2, 0.5, RED), Annulus(0.3, 1.6, 0.5, 3, RED), Rectangle(GREEN, 1, 3), RoundedRectangle(0.2),
  Cross(mob, BLUE, 3, 0.8), Text("x", 0.5, 2, YELLOW, 60). The registry's positional parameters must stay in front,
  because the Python export writes those first. set_default counts positional arguments the same way.
- obj.method(Constructor(...)) that becomes a Call step: the constructor is made an object and the step's text names
  it (c.add(dot1)). The engine reads only names in a step.
- The runner (py_run.cpp and tools/flatten_manim.py, the same in both): point_at_angle and stop_angle are value
  methods; s, e = m.get_start_and_end() gives the two points m.get_start(), m.get_end(); Class.from_three_points(...)
  makes a new mobject (Circle, Angle); start_angle, angle, arc_center, inner_radius, outer_radius, corner_radius,
  buff, num_components, side_length are the keyword when the constructor was given it, else a value the engine reads
  (STORED_ATTRS / kStoredAttrs). Side effect: b.side_length /= 2 is now converted.

## Mobjects as state: become, targets, updaters

- generate_target() and calls on a.target / a.saved_state after the first step are Call steps in the script's order;
  `a.target = x` and `a.saved_state = x` become a.set(target=x) / a.set(saved_state=x).
- .animate.<method>(other) with a second mobject uses the chain form.
- animate(remover=, introducer=, reverse_rate_function=, suspend_mobject_updating=) are kept and written back by the
  export.
- A constructor written inside a call after the first step is hoisted into its own object.
- The runner keeps the members of VGroup/Group in Manim's order (add, add_to_back, insert, remove, invert, +, -, item
  assignment) and asks the engine after shuffle/sort and the like; len() and iteration count the shape itself when it
  has points; get_family(), family_members_with_points(), get_updaters(), has_time_based_updater() work in loops.
- `manimcpp value` has a `family:` query next to `len:`.
- Not converted: always_redraw with a star-comprehension; an AnimationGroup with one animation is imported as that
  animation.

## Lines, arrows, tips, angles

- Parts: arrow.tip, arrow.start_tip, line.get_tip(), line.get_tips() are the tips themselves (also as a name: t =
  a.get_tip()). t = a.pop_tips() makes the group of the tips and takes them off a. angle.get_lines() is VGroup(line1,
  line2) of the real lines. Brace.get_tip() is a point.
- Arrow.scale(factor, scale_tips): the second positional argument and the name factor are read for Arrow, DoubleArrow,
  Vector, LabeledArrow.
- Values: get_first_handle, get_last_handle, get_default_tip_length, has_tip, has_start_tip, tip.base / tip_point /
  vector / tip_angle / length, angle.angle_value. An attribute of an object alone or in a list ([a.tip.length, 2, 0],
  Dot(a.tip.base)) is a live value.
- A bool parameter accepts 0 / 1. An index that is integer arithmetic (v[(i+1)%3]) is worked out.
- A placement (move_to, next_to as position) that reads an object defined later is a Call step, not folded into the
  object.
- line.start / line.end / line.buff / line.path_arc assignments, then generate_points() or init_points().
- Runner: f"{obj.get_length():.3f}" asks the engine and formats the number (py_run.cpp and flatten_manim.py,
  compare_flatten: same). len(mobject) and iteration count the mobject itself when it has points. Not converted: len()
  of a list only the engine knows, conditions on has_tip().

## Colours, sheen, groups

- A call before the first animation waits for every later object its arguments read.
- g.submobjects.append / extend / insert / remove / reverse / clear / pop become group calls (runner and
  flatten_manim.py); sort is not converted.
- An updater that changes mob.copy() and ends with mob.become(copy) is read as calls on the mobject.
- g[k] = m is insert(k, m).remove(g[k+1]); g = g + c makes a new group (g_2) and the name points to it.
- a.points = array is set_points; b.joint_type = ... / a.cap_style = ... are set(...).
- color_gradient([..], n) is a colour list, color_gradient(...)[k] one colour.
- get_subcurve makes an object in the runner.
- When Python ran and gave its own reason, the note shows that instead of "Python is not installed".
- Still Python: set_style(**a.get_style()), s.animate.become(x).

## Polygons, labels, boolean operations

- config.background_color counts for the background only at module level; inside construct() it changes only
  BackgroundRectangles (the camera already has its colour), inside another scene's construct() or a function it is not
  read.
- *(expr) with brackets around one expression is not a tuple: the script goes to the runner, which computes it. *(a,
  b) and *[a, b] are still unpacked in place.
- The runner (py_run.cpp and tools/flatten_manim.py, kept the same): a loop over, or len() of, get_vertices /
  get_anchors / get_start_anchors / get_end_anchors / get_all_points / get_vertex_groups (and one group of it) asks
  the engine for the length; other engine values still unpack into three (x, y, z = point). get_vertex_groups is a
  value, not a maker. `.label` is a part, never the constructor keyword. config.background_color set inside
  construct() stays in the body.
- q.set_style(0.9): a number as first positional argument is fill_opacity (BackgroundRectangle's signature).

## Planes, plots, areas

- A lambda may have default values (lambda x, k=k: ...); the defaults are worked out outside the lambda. A function
  can be given by name (ax.plot(np.sin)).
- An f-string with a number of the scene as the text of a Text is kept as a live value and filled in when the object
  is built.
- Values read from the scene: x= / graph= / dx= by name, c2p(*ax.i2gc(x, g)), g.function(t),
  g.get_point_from_function(t), g.underlying_function(x), ComplexValueTracker.get_value() as a complex number; numbers
  of the scene inside the lambda of plot / plot_parametric_curve / plot_polar_graph / plot_implicit_curve.
- get_area takes the keywords of Polygon, get_vector those of Arrow; ParamDef::keep_int keeps the int form of a Float
  parameter (PolarPlane radius_max, radius_step).

## Text, MarkupText, Code

- "\r" in a string literal is decoded (and written back by the export).
- Text's dicts: keys are read as Python string literals (blanks, commas, colons, brackets and escaped quotes belong to
  the key); computed keys (str(i + 1)) and computed colours (rgb_to_color, interpolate_color) are written out; {k: RED
  for k in [...]} over a written-out list is expanded. A PK::Python parameter given as None counts as not given for
  Text, MarkupText and Paragraph.
- Positional arguments after the class's positional fields follow Manim's signature from manim_api.json (Text("x",
  0.5, 2, YELLOW, 60)), except where Manim takes *args that the editor has named fields for.
- Runner (py_run.cpp and flatten_manim.py): Text.text / MarkupText.text is the text without blanks, newlines and tabs,
  .original_text the argument; t[2:] stays a slice (it was written as t[2]).

## Creation, fading, growing

- play(FadeIn(m), shift=UP) does not shift: keywords only the constructor reads are ignored in play(), as in Manim.
- Animation subclasses with interpolate / interpolate_mobject / interpolate_submobject and @override_animation are
  worked out by the runner; one that calls super().interpolate_mobject() plays as its parent, with a note.
- ShowSubmobjectsOneByOne accepts slices and inline groups.

## Transforms

- a.generate_target().shift(UP) is read as a.generate_target() followed by a.target.shift(UP); t =
  a.generate_target()... makes t another name for a.target.
- save_state() and generate_target() are steps in the script's order as soon as something was built from the object (a
  group that was arranged, a copy).
- The length of what a getter returns (m.get_entries(), t.get_rows(), ...) is asked of the engine through the getter's
  text (part_behind_name), so loops and * over it are unrolled; `manimcpp value len:name` does the same for
  flatten_manim.py.
- An animation kept in a variable is made when it is played, not where it is written (matters for FadeTransform
  followed by Restore).

## Pictures, point clouds, SVG

- x.submobjects of an object the engine made is read by the runner (one question to the engine).
- ImageMobject.pixel_array / get_pixel_array() are read and written through tools/flatten_manim.py (Python needed): a
  changed picture becomes a PNG.
- Arguments that are one number or one place are written with all digits; lists and tables keep ten.
- add_points(rgbas=...) takes computed numbers.

## Number lines, axes, graphs of functions

- Functions and constants below the scene class are known to construct().
- Flattened statements carry every digit of a number; only updater tables are rounded to 10.
- A def used as a plotted function is written as one expression, or as an exec() text when it has loops, try or
  recursion; methods, callable objects, partial and vectorize work with one argument.
- Dict comprehensions, [0] * n, range() as a parameter, graph.points and functions in a tuple are read.
- ax.x_range, x_length, y_length and unit_size can be read by a script that computes.
- a.become(b.copy().scale(k)) works with b defined after a, and after .animate.

## Formulas, numbers, matrices, tables

- Accessors with indices (m.get_entries()[0].get_corner(UL), get_rows, get_columns, get_brackets, get_part_by_tex,
  submobjects) can be used inside parameters.
- len(part.points) is evaluated in parameters and in the runner.
- The runner keeps names for parts of objects (Project::aliases, named_object); loops over get_entries / get_rows /
  get_brackets work.
- `manimcpp value` also takes tex:name (its tex_string) and points:name (its number of points).
- Matrix or table rows that are computed (a @ a) send the script to the runner; methods that return animations
  (table.create()) work there.

## Graphs, charts, vector fields

- A def with if / for / += / early return used as a field or plot becomes one expression; module-level lambdas become
  functions; lambdas may slice (p[:2]) and use np.zeros(3) / np.ones(3).
- The runner knows g.vertices, g.edges, the values add_* / remove_* return, layout functions and iterating a graph.
- Not converted: lambda m, dt: v.nudge(m, dt, n) (use get_nudge_updater), an updater that only returns its argument,
  chart.x_labels.

## Scenes and timing

- setup() runs before construct() and tear_down() after it, those of a base class too.
- Animation.set_default / set_run_time / set_rate_func are read; add_subcaption is ignored.
- squish_rate_func(...) and not_quite_there(...) in a variable, or around a lambda, become a lambda.
- Runner: a function with if / else, reassigned names and return becomes one conditional expression; parameter
  defaults keep the value they had when the function was made.
- Runner: self.mobjects is Manim's list, including the empty mobject of a Wait and the Group of an AnimationGroup,
  which get a name when the script reads the list; assigning or changing the list writes self.clear() and
  self.add(...).
- A stored .animate whose mobject changes before it is played is written as generate_target / MoveToTarget.
- Still kept as Python: a scene updater that changes script variables (t[0] += dt).

## Indication, movement, speed

- always_shift, always_rotate, turn_animation_into_updater and cycle_animation return the mobject and can stand inside
  another call; the animation begins at the call.
- The runner writes remove_updater(f) with the lambda f was added as, and keeps index and call_updater of add_updater.
- From manim.animation.xyz import ... is accepted by the runner and by flatten_manim.py.

## Updaters

- Values that functions change (nonlocal, self.t) become attributes of one tracker named state.
- Lambdas see the later value of a number variable (late binding); i=i keeps the value.
- Class methods work as updaters and in .animate; @override_animate is followed.
- Runner: an updater with dt that keeps a state is written as the function itself, with outside values filled in
  (keep_function in py_run.cpp and flatten_manim.py: change both). The limit "an updater that computes with dt" now
  holds only for lambdas, methods, and functions with default arguments, inner functions or f-strings.
- Not read: setattr(...) inside a lambda.

## Colours, random numbers, helper functions

- It has Python's random (MT19937) and np.random (RandomState and Generator) number for number, so a script with a
  seed gives Manim's values; without a seed every import differs.
- The functions of manim.utils are Python text in data/manim_utils.py, read by the runner and by
  tools/flatten_manim.py. Add a missing one there; those below the "# ====" line are the ones `from manim import *`
  does not bring.
- Where a script needs the numbers of a point, a list of points or a colour (np.linalg.norm, center_of_mass, c.points,
  q.get_color().darker()), it asks the engine, several values in one question. Not inside updaters.
- mob.points is an array that remembers its mobject; changing it is written as set_points. Changing it after other
  statements have run gives the script to Python.
- A script that was read completely but calls manim.utils functions is evaluated once; when the drawing reports an
  unreadable expression, the script is run after all.
- The runner knows engine points as arrays, .submobjects changes, animate.shuffle() and TexTemplate objects;
  tools/flatten_manim.py does not.

## The renderer

- A colour of three numbers is 0..1 only when all three are Python floats (i / 10 is, 1 is not); with np.array one
  float is enough. Otherwise it is divided by 255.
- Float variables and np.linspace / np.arange loop values keep Python's repr (1.0, 0.6000000000000001), also in str(x)
  and f"{x}"; endpoint= and num= of np.linspace are read.
- config["x"] = v, config.update({...}), config.a, config.b = 1, 2, quality, frame_size, frame_x_radius and
  frame_y_radius are read; values may use module variables.
- LineJointType, CapStyleType and RESAMPLING_ALGORITHMS are known to the runner; set_default of a base class reaches
  its subclasses.
- Arithmetic on or item assignment to mobject.points, and set_points / append_points of another mobject's points.

## Cameras, vector scenes

- VectorScene and LinearTransformationScene are data/vector_space_scene.py, Manim's classes run by both runners; the
  result is plain Scene statements. The file must be shipped with the program.
- LinearTransformationScene shares moving_mobjects and foreground_mobjects with Scene: what add() gets after a play or
  a wait moves with the next matrix, and the foreground is added again on top at every add.
- __init__(), setup() and tear_down() of the scene class and its bases in the script are read; config in a class body
  runs, in a function that is not called it does not.
- Config is read through attributes, config["x"], update(), frame_size, frame_x_radius / frame_y_radius and quality.
  Size settings changed inside construct() are noted and ignored.
- The C++ runner knows np.uint8 only for a written-out picture (nested list, 0..255).
- self.camera.frame is one object in the runners.

## Manim's documentation examples

- Top = group[-1] and loops over a group name the object itself (not its place) when the script takes members out of
  groups or puts them in before others.
- b[i], b[j] = b[j], b[i] and b[0:2] = [...] on a VGroup are written as one remove and one add;
  submobjects.sort(key=...) is not supported.
- From manim.opengl import * is accepted; rate_functions.__dict__ and __name__ of a rate function work.
- Mobjects made inside an updater are written inline and made at every frame; attributes set on them become
  .set(name=value); self.camera.auto_zoom(...) in a play is an animation of the frame.
- A loop over a group that removes members of that same group while it runs (Python skips every second one).

## Scripts that compute, groups of animations

- Own Animation classes, functions that compute, and updaters with dt or state are written as baked tables.
- element_to_mobject may be any function: the runner makes the entries.
- Library functions written in Python are in src/model/py_lib.cpp; manim_library there is the same text as
  MANIM_FUNCTIONS in tools/flatten_manim.py.
- Known now: generators, with, match (no dict or class patterns), f"{x=}", dataclasses, enum, NamedTuple, collections,
  functools, heapq, bisect, abc, logging, statistics, time (the clock stands still).
- Unseeded random numbers are those of seed 0.
- Endless while loops and exploding recursion end at a budget; the runner takes over.
- Not known: np.uint8, complex numbers, np.fft, einsum, eig, re, os/sys: the script goes to Python.
- compare_manimize.py: the cases heapq and seed_kept_random answer 'nothing to do' now, their expectations should be
  changed.

## Three dimensions

- self.renderer.camera is read as self.camera.
- Phi, theta, focal_distance, gamma, zoom = self.camera.get_value_trackers() names the five trackers; .set_value and
  .animate.set_value on them are camera steps.
- Getters read as values (s = line.get_start(), get_direction, get_depth and the like) no longer give a "did you mean"
  note.
- Not converted: self.camera.light_source.animate / set_x, camera getters (get_phi() and the like) inside expressions,
  tracker.animate.increment_value, self.camera._frame_center.
