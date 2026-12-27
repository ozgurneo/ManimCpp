# Python importer notes

How `Project::from_python` (`src/model/python_import.cpp`) turns a Manim script into a project without running Python.
See also [engine.md](engine.md) for the runtime side (`Lambda`, `live_values`, `apply_statements`), and
[importer-audit.md](importer-audit.md) for the list, area by area, of what is read since the audit of December 2026.

- **Python both ways.** The editor's Python window is editable: "Apply to timeline" runs `Project::from_python`.
  Statements it cannot map become Python-code steps, so nothing is lost. Before applying, unknown classes,
  parameters, methods, colours and rate functions are listed with a suggestion; autocomplete (Ctrl+Space or
  while typing) offers classes, parameters with defaults, methods, constants and object names.
- **Unrolling.** The importer does not run Python, it unrolls (`Importer::run` in python_import.cpp): a variable is the text it stands
  for (`Importer::vars`: numbers are folded, also `p = ax.c2p(1, 2)`, lists, lambdas and one-line `def`s, module-level constants), put in
  place by `subst`; `for` (over `range`, lists, `enumerate`, `zip`, `np.linspace`, the parts of an object; `g.vertices` / `g.edges` of a graph are dicts, so the loop gets the names / `(u, v)` pairs, `.values()` the mobjects, `.items()` both, and `for (u, v), e in g.edges.items()` unpacks nested targets), `while` and `if` / `elif` /
  `else` run their body per item / branch when the items and conditions can be worked out; list comprehensions (`expand`), f-strings,
  `len()`, `a if c else b`, list `append` / `extend` / slices likewise. An object assigned in a loop is named `d_<i>` (`sq_<i>_<j>` nested)
  and the variable points to it; a constructor in a list a variable holds becomes an object once (`hoist`). A block that cannot be
  unrolled (`random`, `break`, a condition on a mobject's size) is kept whole as a Python-code step, preceded by the values of the
  variables it assigns.
- **Helper functions.** A `def` with several statements is unrolled at each call that stands as a statement (`call_function`: its
  objects get names with a call counter). Inside a lambda, or given by name (`always_redraw(get_dot)`, `add_updater(update)`,
  `axes.plot(signal)`, `UpdateFromFunc(dot, update)`), it is read as values instead (`symbolic` / `sym_block`): every local variable is
  the expression it stands for, a condition that is only known at each frame becomes `a if c else b`, and the result is one lambda
  (`lambda mob: mob.a(...).b(...)` for a function that calls methods on its argument). So the runtime needs: `Expr` with `a if c else b`,
  `"a" + "b"`, `str()`, `format()` and f-strings (`{x:,}` too); constructors inside the expression of an `always_redraw`
  (`objects_from_python`, built inner first by `redrawn`); method chains whose calls read the scene one after the other
  (`apply_method_chain` puts the live values in call by call, and leaves the lambda of an `add_updater` alone).
  `always_shift`, `always_rotate`, `always`, `f_always`, `turn_animation_into_updater`, `cycle_animation` and `ChangeSpeed.add_updater` statements are
  rewritten into `add_updater` calls (see docs/engine.md, "Updater helpers"). `auto_zoom(group)` takes one object name as a list of one.
- **Scene helper methods given by name.** `ParametricFunction(self.func, ...)`, `ax.plot(self.f)`: `subst` drops the `self.` of a scene method that
  became a function, so the lambda is made as for a plain `def`. **A chain on an unnamed group of objects**, `VGroup(ax, g).scale(0.6).to_edge(LEFT)`,
  becomes `v_group1 = VGroup(ax, g)` and the chain on it (only when every member is an object of the script).
- **The `@` operator.** For objects of the script: `ax @ (x, y)` is read as `ax.c2p(x, y)`, `nl @ x` as `nl.n2p(x)`, `p @ ax` as `ax.p2c(p)`, `p @ nl` as `nl.p2n(p)` (`rewrite_matmul`, applied by `subst`). `ax @ mobject` stays Python.
- **State, other objects, one-sided branches in a function.** A function given by name may also assign attributes
  (`mob.t += dt` becomes `mob.set(t=mob.t + dt)`: Manim's `set` is `setattr`; the engine keeps numbers and booleans in
  `VMobject::attrs["@t"]`, read back by `live_value`, `hasattr`, `getattr`), call methods on other objects, and do something in one
  branch only. Then the lambda is a tuple, run item by item by `apply_statements` (registry.cpp):
  `lambda mob: (mob.set(on=not mob.on), other.set_stroke(opacity=(1 if mob.on else 0)), mob.set_color(RED) if mob.t > 1 else None)`.
  `Sym::Call` / `either` (python_import.cpp) build it. An error at a frame is an evaluation warning.
- **Classes of the script.** Read in the pre-scan of `Project::from_python`. The other methods of the scene class (and of the scene
  classes it extends) are functions, called as `self.helper(...)`. Any other class is a mobject class (`define_class`): `__init__` is
  a function that returns the object (`super().__init__(...)` becomes `box = Base(...)`, `self` is the class name in lower case),
  a method `m` is the function `Box__m(object, ...)` (`class_calls` rewrites `box.m(...)`), `self.rect = ...` is remembered per object
  (`attrs_`; `subst` puts it in for `box.rect`), `**kwargs` is a dict variable. The object takes the name the script assigns it to
  (`adopt`). `b = a.shift(UP)` is the call and another name for `a`.
- **NumPy arrays.** `array_value` (expr.h): `np.linspace`, `np.arange`, arithmetic, masks `a[(a > 1) & (a < 3)]`, slices, `np.sort`,
  `np.unique`, `np.concatenate`, `np.where`, `np.full_like`... The importer keeps such a variable as the text it was written as; a
  `PK::FloatList` parameter holds it as `{"py": ...}` (more than 32 numbers) and `ParamReader::raw` evaluates it when the object is built,
  after the live values are put in (`plot_line_graph(x_values=xs, y_values=2 * np.abs(np.cos(PI * d / xs)))`).
  As Matrix / Table entries, NumPy values (`x_vals`, `np.exp(x_vals)`, `M * 2`) are evaluated to literal lists, and unquoted number expressions in MathTex entries become `str(value)`.
- **ManimGL.** `from manimlib import *` sets `Importer::gl`: `gl_names` renames what has another name in Manim CE (`ShowCreation`,
  `TexText`, `Tex`, `set_height`...), `gl_camera` turns `frame.set_euler_angles` into `set_camera_orientation` / `move_camera`.
- **Colour expressions.** `color_text` (python_import.cpp) evaluates what Manim accepts as a colour: names in any case
  (`"red"`), `#hex` and `0x` hex (3 / 4 digits doubled), `ManimColor(str | int | tuple)`, `ManimColor.from_rgb / from_rgba / from_hex`,
  `rgb_to_color`, `average_color`, `invert_color`, `interpolate_color`, `X.darker(k)`, `.lighter(k)`, `.interpolate(o, a)`, `.invert()`,
  `.contrasting()`, 0..1 float tuples and 0..255 integer tuples (all floats = floats, as in Manim), and variables that hold them
  (`col = BLUE_E.darker(0.3)`). The result is stored as `#RRGGBB`; opacity (`.opacity()`) and the six namespaced palettes
  are read: `XKCD.AQUA`, `X11.ALICEBLUE`, `SVGNAMES`, `DVIPSNAMES`, `BS381`, `AS2700` (`src/core/color_palettes.cpp`, generated from
  Manim's `utils/color/*.py`), also names imported with `from manim.utils.color.XKCD import AVOCADO` / `import *` and module aliases.
  Opacity (`.opacity()`) is not read.

VGroup / VDict operators are rewritten: `g -= m` (`g.remove(m)`), `g + m`, `g - m` (a new group), `d["k"] = m`; `VGroup([a, b])`
flattens the list; `Class.set_default(...)` injects the defaults into later constructors; ManimGL `set_backstroke` becomes
`set_background_stroke`.

## Scene methods

`self.pause(d)`, `self.wait(d, frozen_frame=...)`, `self.wait_until(cond, max_time=m)` (a wait of `max_time`: the condition cannot be
evaluated, a note says so), `self.clear()`, `self.bring_to_back(...)`, `self.bring_to_front(...)`, `self.add_foreground_mobject(s)`,
`self.remove_foreground_mobject(s)`, `self.replace(a, b)` become steps. `LaggedStart(..., rate_func=f)` keeps `f` on the group
(its children keep theirs); other group keywords are reported as ignored. `self.add_updater(lambda dt: obj.method(...))` becomes an
updater of `obj`. `.animate(path_arc=...)` and the `path_*` keywords of the Transform family are read.

## Scripts that compute: Python, once

A script whose objects come out of a computation (a fit with NumPy / SciPy, helper functions with defaults and `**kwargs`,
`VGroup(*[... for ...])` over data, a nested function that returns a tuple, updaters that index an array) cannot be unrolled
from its text. For these `import_script` (`src/app/tasks.cpp`; the editor, and every command that takes a script) does this:

1. The importer reads the script as always. No "kept as Python" note: done, Python is not started.
2. Otherwise `python tools/flatten_manim.py script.py -o flat.py --baked baked.json --manimcpp <the program>` runs the
   script. `manim` is a stand-in module there (classes made from `data/manim_api.json`): nothing is drawn, every
   constructor, method call and `self.play` is written down as one plain statement with its values worked out. Manim is
   not needed, only what the script imports besides it.
   (The importer's own first reading asks `number_of` / `vector_of` / `array_value` about every argument, and for
   a loop that is written out step by step those are the same texts hundreds of times. A text that is not a formula
   is remembered in `formula_of` (python_import.cpp) and `array_value` (expr.cpp): the parser says no by throwing
   through a dozen nested calls, which on macOS cost two thirds of the time of reading such a script. Only "this text
   does not parse" is kept, never a value.)
   Which Python: `find_python` (tasks.cpp) tries the configured command and then the usual places (Homebrew,
   python.org, the Microsoft Store and the Python install manager, Anaconda / Miniconda and every environment in conda's
   list, pyenv, uv, the system's; on Windows also every Python in the registry; `python_candidates`, listed in
   docs/editor.md under "Python finder") and takes the first that has what the script imports. Each Python is started once, whatever its names are, and only
   looks for the packages (`importlib.util.find_spec`, `ask_python`): importing NumPy and SciPy for the question would
   cost as much as the run needs for it again. When the run then fails and that Python cannot import one of them after
   all (a broken installation), the next one is tried. On macOS `/usr/bin/python3` is not started while Apple's developer tools are missing (it would
   only open Apple's install window). When the run fails, the first note is `python_failed_note`'s: Python missing, a
   package missing, or an error in the script, with the commands that put it right; the editor shows that note in a
   window of its own (`python_problem`), with a field for another Python and "Try again". A failed run is not cached.
3. The flattened text is imported; it is straight-line code, which the importer reads without loss.

What only the engine knows stays an expression in the flattened text (`Sym`): `ax.c2p(1, 2)`, `line.get_end()`,
`text.width`. When the script needs such a value as a number (`if formula.width > 4.3:`, `len(tex)`), the tool asks the
program: `manimcpp value so_far.py probe__` evaluates the statements so far plus a `ValueTracker` that is given the
expression (`Engine.ask`; each question starts the program once, which replays the scene so far: 0.2 s to about 1 s).
The answers are kept on disk in `manimcpp_import/<script name>/flatten_answers` next to the script (beside `images/`; `import_folder` in tasks.cpp), one file each, named by a hash of the
text handed to the program, the question, the program (path, size, date) and the size and date of every file the text
names (a picture made again with other pixels has another size). Evaluation is stateless, so an answer depends on
nothing else: after a small change to the script the questions before the change are answered from there and only the
ones after it are asked again (the script still runs from the start; Python's own part is seconds). Over 20000 files, the
oldest go. Only the scene that is opened is run (`--scene`; with none asked for, the one the importer took), not every
scene of the script.

Updaters. One that only calls methods with scene values is written as a lambda, as before. One that computes
(`mob.set_points_as_corners(ax.c2p(model(tracker.get_value())))`) is run in Python for every value its `ValueTracker` has
at a frame (`manimcpp trackers` gives them), and what it did is kept per value as statement text: a `BakedTable`
(`registry.h`; `add_baked_table` / `baked_table`). In the project the updater is
`lambda mob: (baked('<id>', tracker.get_value()))`; `apply_statements` takes the row of the nearest key. The id is a hash
of the content, so a table never changes: the tables are kept for the run (up to 768 MB, oldest dropped) and are shared by
every copy of the project (undo, the render threads); `Project::save` writes the ones the project names into the file,
`from_json` registers them. `mob.set_points_as_corners([ax.c2p(x, y), ...])`, which is what such a row usually is, is read
directly (`apply_corners_of_coords`), the rest the general way. A table is easily 20 MB of text, so an N x 2 or N x 3 array of floats
given to `c2p` is written in one go (`nums`), with the same text as number by number (`num`). `m.update()` in the script writes what the updaters do at
that moment as statements.

Functions handed to animations (`UpdateFromAlphaFunc(m, f)`, a graph's function, a rate function) are written as a
lambda: a one-line one as written, a `def` of plain statements (names set once, calls, a last `return`) with its local
names written into the places that use them and its calls as a tuple (`statements_as_lambda`). An `UpdateFromAlphaFunc` whose function the engine cannot run is run in Python for alpha at 60 steps a second
(`bake_alpha`) and becomes `lambda m, a: (baked('<id>', a))`, a row of statements per alpha. Two cases: a flip-book of
pictures (an `ImageMobject` of the script's own class whose function swaps `pixel_array`: each picture becomes a PNG in
`manimcpp_import/<script name>/images`, the row `mob.become(ImageMobject("..."), stretch=True, match_center=True)`), and a function that is not one
plain lambda, for example one that calls another function of the script (`lambda m, a: set_lam(m, 1 - a)` with
`def set_lam(group, lam): group.become(cache[i])`: the row is what it did, `mob.become(vgroup_57)`). When every row is one
`become`, the engine applies the row of the current alpha alone (`UpdateAnimation::last_only`), not every frame before
it. An `UpdateFrom...Func` that plays next to other animations makes the project evaluate frame by frame only when its
function (or its table) names an object that another animation of the same play moves (`evaluate`, `function_reads`).

Limits, each reported as a note: an updater that computes with `dt`, with two trackers or with none; `always_redraw` whose
function computes; an engine value needed as a number inside an updater. The tables are made for the frame rate the
script has; at another one the nearest row is used. The result of the last run is remembered (`g_flat`), so reading the
same text again (Follow file, a save without a change) does not start Python. The progress lines for the import box come from a thread that
looks every 0.1 s which line the script is at (`Progress`). `MANIMCPP_NO_PYTHON=1` switches the step
off (the tool sets it for the program it starts), `MANIMCPP_IMPORT_LOG=1` prints the command and its output.

## The runner

A script the importer leaves Python code in is run by ManimCpp itself (`run_script`, src/model/py_run.cpp), and what that writes is
imported instead. It is the C++ counterpart of tools/flatten_manim.py: it executes the script with stand-ins for Manim's
classes and gives one plain statement per object, method call and scene call, with the tables of the updaters that compute.

- `py_syntax.*`: Python text to a syntax tree, and back (`unparse`, for functions that are written into the text).
- `py_array.cpp`: NumPy arrays (floats, whole numbers, booleans, objects; views, broadcasting, indexing) and about 120 functions.
- `py_run.cpp`: Python's statements, values and built-in functions, `math`, `itertools`, `functools`, and Manim's stand-ins.

**It never guesses.** Whatever it does not know throws `Unsupported`, and the script goes to a real Python as before: other
libraries (SciPy, pandas), `open`, `random`, `np.random`, `with`, `yield`, `match`, dataclasses, complex numbers, computed
pictures. An error of the script (`PyError`) ends there too. `MANIMCPP_IMPORT_LOG=1` prints why; `MANIMCPP_NO_RUNNER=1` turns the
runner off, `MANIMCPP_NO_PYTHON=1` the Python after it.

Several updaters that compute have their tables made side by side (`bake_together`): each thread runs the script with a runner of
its own and makes some of them. Three rows of every table are made again in the usual order; when one differs (an updater that
remembers its calls), all are made one by one. `MANIMCPP_IMPORT_LOG=1` also prints the time of each part.

**Stack.** The editor reads scripts on a thread, which has 512 KB of stack on macOS (1 MB on Windows, 8 MB on the main thread of
macOS and Linux: the command line hides a problem). So everything that calls itself has a limit: calls in the runner 300 KB,
brackets in each other 100 levels in the importer's readers (`Expr`, and `Parser` / `ArrayParser` in expr.cpp) and 60 in
py_syntax.cpp. A one-line function that calls itself is not put into the text by the importer (`endless_`); its note makes the
runner start. The test runs these on a thread.

**A change in flatten_manim.py belongs in py_run.cpp as well, and the other way round.** `python tools/compare_flatten.py
script.py ...` runs both and says where the text or a table differs.

## The Manimizer

`tools/manimize.py` (`manimize_script` in tasks.cpp; File > Manimize, `manimcpp manimize scene.py [--force]`) writes two files:

- `scene_manimized.py`: the text of the script, in which every statement that computes is replaced by its result
  (`x, y = Values.x, Values.y`). A statement computes when it is directly in `construct()` or in the module, has nothing to
  do with Manim, and uses another library, something from outside (`open`, `np.loadtxt`, `np.random`) or a function of the
  script that only computes (`Manimizer.walk`). The script is run once with the stand-in `manim` of flatten_manim.py and a
  call after each such statement that records its variables (`capture`; the scene is left after the last one). Functions,
  imports and settings that only served the computing are taken out; module settings that both sides use move to the values.
  A result that is not numbers / text / arrays / lists stays a computation when the scene needs it, and a use of another
  library inside a drawing statement stays too: both are reported. While the script runs, the data in all variables is
  compared before and after each statement (`fingerprint`), so that what a statement changes without assigning it is
  written down as well: `rng.shuffle(d)`, `heapq.heapify(h)`, a list a function fills, a second name for a list. Random
  generators count as such data (`np.random` as one name): a line stays when later lines that stay draw after it.
  Limits: helper methods of the scene class, class attributes, a computation that changes a variable of the module or needs
  a line that draws. Large arrays keep 8 significant digits of their spread, small ones 12.
- `scene_value_updater.py`: the computing statements word for word, with all they read (`computing_part`), and `main()`, which
  rewrites the text between `# >>> values` and `# <<< values` in the scene file. Nothing else in that file is touched, line
  ends and a byte order mark included. Its own names get a `_` where the script uses them (`save_`).
  When the block for ManimCpp (below) no longer fits the text, it then starts `manimcpp manimize scene_manimized.py`, which makes
  only the block again; where the program is stands in `~/.manimcpp/program.txt`, written at every manimizing.
  `--check` only compares; the tool runs that once to see that the updater gives the same values.

The runner reads most manimized scenes, also after they were changed by hand, so they need nothing more. For the others (another
library is still used in a drawing statement, or something the runner does not know) there is a comment block at the end of the
file (`# >>> manimcpp`): the flattened script of every scene and its tables,
compressed, with the CRC-32 of the text above. `read_manimized` (src/model/manimized.cpp, with its own small inflate, so that no
library is added) reads it in `import_script` before anything else; when the text was changed it is as if it were not there, and
Python runs the script once (NumPy is enough). Manimizing `scene_manimized.py` itself makes only the block again. Tables of
curves on axes are stored as whole numbers, about a ten thousandth of their range, as differences to the row before:
peak_fitting is 0.6 MB instead of 20 MB, opens in 0.6 s, and the pictures are the same to the eye (PSNR above 50 dB).
Files that are there are not overwritten without `--force`. Tests: `python tools/compare_manimize.py`
(61 small scripts, needs NumPy and SciPy), and `--window manimize` with `--screenshot` for the menu.

## Not converted

Kept as Python code steps:

- blocks it cannot unroll (see "Unrolling"), functions that contain loops when they are given by name, attributes that hold something else than a number or a boolean, classes with `*args`, properties or class attributes, `ZoomedScene.get_zoom_factor`.

## Statements and functions (animations audit)

- A line `a = Dot(); b = Dot()` is split at the top-level `;` (not for `if x: a; b`).
- `def f(pos): x, y, z = pos; ...`: a tuple target binds each name to `value[i]` (or the item of a list / tuple literal).
- `VectorField.scale_func(f, k)` / `VectorField.shift_func(f, v)` on a lambda give the composed lambda.
- `rate_func=squish_rate_func(smooth, a, b)` / `not_quite_there(f, p)` / a lambda is stored as a lambda; `PGroup(p1, p2)` is a group.
- `ImageMobject(np.uint8([[...]]))` / `np.array([[...]])`: the nested list is stored as the parameter.
- A scene class `LinearTransformationScene` / `VectorScene` is noted and written back as the base class; its setup and helpers stay Python.
