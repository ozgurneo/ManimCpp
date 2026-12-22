# mobject-1: manim/mobject/mobject.py lines 1-1250

The first reader's 15 differences were re-checked against Manim 0.22.1's source and against our code. Where a picture or the importer output could settle it, the program was run (scripts and frames are in the scratchpad `audit/mobject-1-verify/`, t1..t8). Result: 15 confirmed, 0 uncertain, 0 refuted, plus 1 difference the second reader added (semicolon-separated statements). Two corrections: "A scene that only adds mobjects and waits" is a deliberate round-trip rule (a lone `self.wait()` is what the exporter writes for an empty timeline), so its impact is lowered to low; the copy() target sharing was not reproduced (importer keeps the needed calls as Python), only read.

## Confirmed

### An updater that calls m.become(<constructor>) does nothing in the engine (high)
**Manim** (mobject.py:1050-1086 update, 1148-1230 add_updater): the updater is any callable; `m.become(Line(ORIGIN, d.get_center()))` rebuilds the line each frame.
**Ours** (registry.cpp:2235-2252 `updater_from_lambda` -> `apply_statements`; `become` takes `Pm("mobject")`, an object id only, registry.cpp:2528): a constructor argument cannot be read. Only `always_redraw` goes through `objects_from_python` (registry.cpp:2261).
**Example**
```python
d = Dot(RIGHT)
line = Line(ORIGIN, RIGHT)
line.add_updater(lambda m: m.become(Line(ORIGIN, d.get_center())))
self.add(d, line)
self.play(d.animate.shift(UP*2))
```
**How it was checked**: reproduced. `import` gives no note; `info` prints one warning per frame "updater: become(Line(ORIGIN, d.get_center())): cannot read Line(ORIGIN, np.array([1, 1.96, 0])) for mobject".
**Fix**: in the `become` method (or in `apply_statements`), when the argument is not an object id, build it with `objects_from_python` (as `redrawn` does, after `live_values`) and call `t.become(*built)`.
**Status**: fixed (apply_method_chain builds a constructor argument of become() with the importer expression reader; also remove_updater keeps updater_sources through become)

### The constructor keyword z_index=... is ignored by the engine (high)
**Manim** (mobject.py:111-122): `self.z_index = z_index`, so `Square(z_index=1)` is drawn above later mobjects of layer 0.
**Ours** (python_import.cpp:896-905, registry.cpp:244): `z_index` is a `post` parameter, the keyword lands in `extra_kwargs`, which only the Python export uses; `apply_common` writes `m.z_index = p.f("z_index", 0)` (0).
**Example**
```python
a = Square(color=RED, fill_opacity=1, z_index=1)
c = Rectangle(color=GREEN, fill_opacity=1, width=6, height=1)
self.add(a, c)
```
**How it was checked**: reproduced (t2.png): the green rectangle covers the red square; in Manim the square is on top.
**Fix**: in the importer, map a `z_index=` keyword of a constructor onto the `z_index` parameter (like `set_z_index`), and make the parameter family-wide (next item).
**Status**: fixed (read_call_args accepts z_index= for constructors; apply_common sets it on the whole family)

### .set_z_index(n) right after a constructor sets only the top mobject (high)
**Manim** (mobject.py:3489-3531): `set_z_index(value, family=True)` sets every submobject recursively.
**Ours** (python_import.cpp:968-984 folds it into the `z_index` parameter; registry.cpp:244 writes `m.z_index` on the top mobject only; the method at registry.cpp:2639 does the family).
**Example**
```python
g = VGroup(Square(fill_opacity=1), Circle(fill_opacity=1)).set_z_index(2)
c = Rectangle(color=GREEN, fill_opacity=1, width=6, height=1).set_z_index(1)
self.add(g, c)
```
**How it was checked**: reproduced (t3.png): the green rectangle (z 1) covers the members (z 0), in Manim they are on layer 2 above it.
**Fix**: in `apply_common` set `z_index` on `m.family()` when the parameter comes from `set_z_index`, or stop folding `set_z_index` into the parameter in the importer so the real method runs. The editor's z_index field exports as `.set_z_index()` (project.cpp:824) so it needs the same meaning.
**Status**: fixed (the z_index parameter is applied to the family in apply_common; set_z_index also takes family=False)

### tg = mob.generate_target() then tg.shift(...) is applied to the mobject itself (high)
**Manim** (mobject.py:1040-1046): returns `self.target`; calls on it shape the target only.
**Ours** (python_import.cpp: `b = a.method()` is "another name for a"; only `name.target.` is redirected, python_import.cpp:1310; project.cpp:269 redirects calls following `generate_target` in the same method list).
**Example**
```python
d = Square()
tg = d.generate_target()
tg.shift(2*UP).set_color(RED)
self.add(d)
self.play(MoveToTarget(d))
```
**How it was checked**: reproduced (t4): at t=0 the square is already up and red (t4a.png); no importer note.
**Fix**: in the importer, when the right-hand side is `x.generate_target()` record `tg` as an alias of `x.target` and rewrite `tg.m(...)` to `x.target.m(...)`.
**Status**: fixed (the importer makes tg an alias of d.target; generate_target accepts use_deepcopy)

### remove_updater does not remove an updater after the mobject called become() (medium)
**Manim** (mobject.py:1232 ff.): removes by function identity; `become` leaves `self.updaters` alone.
**Ours** (mobject.cpp:26-37 `become`: `*this = *c` keeps `updaters` but takes `updater_sources` from the other mobject; registry.cpp:2442-2451 matches on `updater_sources`).
**Example**
```python
other = Line(LEFT, RIGHT, color=YELLOW)
line = Line(ORIGIN, RIGHT)
def upd(m):
    m.become(other)
line.add_updater(upd)
self.add(line)
self.play(other.animate.shift(UP*2))
line.remove_updater(upd)
self.play(other.animate.shift(DOWN*4))
```
**How it was checked**: reproduced (t7.png at t=2.5): the line is at y = -2 (still following `other`); Manim leaves it at y = +2.
**Fix**: in `VMobject::become`, keep `updater_sources` together with `updaters` (`auto keep_src = updater_sources;` ... restore after `*this = *c`).
**Status**: fixed (VMobject::become keeps updater_sources)

### Class.set_default(...) is kept as a Python-code step (medium)
**Manim** (mobject.py:261-310): changes `__init__` defaults of the class for every later instance; `set_default()` restores.
**Ours**: not implemented; importer prints "kept as Python: Square.set_default(fill_opacity=0.5)" (t8).
**Example**
```python
Square.set_default(fill_opacity=0.5)
self.add(Square())
```
**How it was checked**: reproduced with the importer (t8); Manim source read.
**Fix**: in the importer keep a per-class dict of defaults and apply them as parameter values to objects built afterwards (restore on a bare `set_default()`); also needs subclass handling (`cls.__init__` is patched on that class only, subclasses that define `__init__` call it through super).

**Status**: fixed (set_default is a project step; the importer injects the defaults into later constructor calls)

### set(height=..., width=...) is applied in a fixed order (low)
**Manim** (mobject.py:854-855): `setattr` in keyword order; the width / height setters are `scale_to_fit_*` (uniform, stretch False), so the last one wins.
**Ours** (registry.cpp:2358-2362): width first, then height.
**Example**
```python
a = Square(color=RED, fill_opacity=1)
a.set(height=2, width=6)
```
**How it was checked**: reproduced (t5.png at 0.5): the square is 2 wide; Manim gives 6x6.
**Fix**: the importer must keep the order; either two separate `set` calls per keyword or an ordered `extra_kwargs` handled in order in the `set` lambda.

**Status**: fixed (set() applies the keywords in the order given)

### set(z_index=...), set(stroke_width=...), set(fill_color=...), set(depth=...) have no effect (low)
**Manim** (mobject.py:854-855, 994-996; vectorized_mobject.py fill_color / stroke_color properties): setattr, with properties and setters doing real work.
**Ours** (registry.cpp:2363-2372): every other keyword goes into `attrs["@name"]`, non-numbers throw; no reader of `@z_index` exists in src (grep), `scale_to_fit_depth` is not a native method.
**Example**
```python
a.set(z_index=1)
a.set(fill_color=RED)
```
**How it was checked**: both sources read (grep over src finds no consumer of the attribute; the first reader reproduced a frame).
**Fix**: in the `set` lambda, special-case `z_index` (family-wide as set_z_index), `stroke_width`, `fill_color`, `stroke_color`, `fill_opacity`, `depth` and route them to the matching methods.

**Status**: fixed (set() handles z_index, stroke_width, fill/stroke_opacity, fill_color/stroke_color/color; set_width/height/depth added)

### The get_* / set_* compatibility layer is missing (medium)
**Manim** (mobject.py:859-904 `__getattr__`): `set_width(5)` is `setattr(width)` = `scale_to_fit_width(5)`; `get_x()` returns attribute x.
**Ours** (python_import.cpp:2312-2314): `set_height` / `set_width` are renamed only for ManimGL scripts.
**Example**
```python
s = Square()
s.set_width(5)
self.play(s.animate.set_height(1))
```
**How it was checked**: reproduced: "kept as Python: s.set_width(5)" (t5); the `animate` form becomes a zero-length code step.
**Fix**: apply the `gl_names` pairs (`set_width` -> `scale_to_fit_width`, `set_height`, `set_depth`) for CE scripts as well; for other `set_<attr>(v)` map to `set(<attr>=v)`.

**Status**: fixed (set_width/set_height/set_depth, scale_to_fit_depth, stretch_to_fit_depth and the getters are native)

### A scene that only adds mobjects and then waits has no steps and no duration (low)
**Manim**: `self.add(a); self.wait()` renders 1 s.
**Ours** (python_import.cpp:3549-3553): a project with exactly one `self.wait()` of 1.0 s is cleared on purpose, because the exporter writes that for an empty timeline. `Total 0.00 s`, `0 steps` (t6).
**Example**
```python
a = Square()
self.add(a)
self.wait()
```
**How it was checked**: reproduced; code read. Impact lowered: intended round trip, but the duration is lost (`self.wait(2)` is kept).
**Fix**: export an empty timeline as `self.wait(0.01)`-free form, or mark the cleared wait with a flag (`Project::implicit_wait`) so a script that has it written stays 1 s.

**Status**: fixed (the exporter marks its empty-timeline wait with a comment; only that marked wait is cleared on import, a script's own self.wait() keeps 1 s)

### Mobject.insert(index, mobject) is not available (low)
**Manim** (mobject.py:661-707, 491-566). **Ours**: not in native_methods (registry.cpp:2507-2527); "kept as Python: a.insert(0, Circle())" (t8).
**Example**: `g = VGroup(a, b); g.insert(0, c); g.arrange(RIGHT)`.
**How it was checked**: reproduced with the importer.
**Fix**: add an `insert` method (index, mobject) to native_methods: remove an existing occurrence, then `submobjects.insert`.

**Status**: fixed (insert method with list.insert / _insert_submobjects semantics)

### mob.always.<method>(...) is kept as Python (low)
**Manim** (mobject.py:422-456, 3622): `add_updater(lambda m: m.method(*args), call_updater=True)`.
**Ours**: "kept as Python: b.always.next_to(a, UP)" (t8).
**How it was checked**: reproduced with the importer.
**Fix**: in the importer rewrite `x.always.m(args)` to `x.add_updater(lambda m: m.m(args), call_updater=True)`.

**Status**: fixed (the importer rewrites x.always.m(args) chains into add_updater(lambda mob: mob.m(args), call_updater=True), one updater per call)

### generate_target(use_deepcopy=True), a chain on the returned target, and mob.update() are kept as Python (low)
**Manim** (mobject.py:1040-1046, 1050-1086). **Ours**: `generate_target` has no parameters (registry.cpp:2420), `update` is not in native_methods.
**Example**: `d.generate_target(use_deepcopy=True).shift(UP)`; `d.update()`.
**How it was checked**: both sources read (the importer path for the alias is the same as for the generate_target finding above).
**Fix**: accept `use_deepcopy` (ignored: copy() is deep here) and add `update` calling the updaters once with dt = 0.

**Status**: fixed (use_deepcopy accepted, generate_target resets the old target, update(dt, recursive) method added)

### copy() shares target and saved_state with the original (low)
**Manim** (mobject.py:458-465, 1025-1038): deep copy of every attribute, target included.
**Ours** (mobject.cpp:20-24): copy constructor copies the `shared_ptr` members; only submobjects are cloned.
**Example**: `a.generate_target(); b = a.copy(); b.target.shift(2*UP)` moves `a.target` too.
**How it was checked**: code read on both sides (not reproduced: the importer keeps `b.target.shift(...)` as Python).
**Fix**: in `VMobject::copy`, `if (target) m->target = target->copy(); if (saved_state) m->saved_state = saved_state->copy();`.

**Status**: fixed (VMobject::copy copies target and saved_state)

### add_updater: a negative index is clamped to 0, any second lambda argument is treated as dt (low)
**Manim** (mobject.py:1217-1220, 1077, 1222-1228): `list.insert(-1, f)` inserts before the last one; only a parameter named `dt` makes the updater time based.
**Ours** (registry.cpp:2433, 2247).
**Example**: `a.add_updater(f3, index=-1)` with two updaters already.
**How it was checked**: both sources read.
**Fix**: Python insert semantics (negative index counts from the end, clamp after adding `size`), and take `dt_name` only when it is literally `dt`.

**Status**: fixed (list.insert index semantics; a second lambda parameter must be named dt, otherwise an error as in Manim)

### Statements separated by a semicolon are kept as Python (low) (added by the second reader)
**Manim**: `d = Dot(RIGHT); line = Line(ORIGIN, RIGHT)` is two statements.
**Ours** (python_import.cpp, statement splitter): "kept as Python: d = Dot(RIGHT); line = Line(ORIGIN, RIGHT)   (cannot read ; line = ...)" and every later use of `d` / `line` becomes "no object named".
**How it was checked**: reproduced (my first t1 / t5 attempt).
**Fix**: split a logical line at top-level `;` (outside brackets and strings) before `Importer::run` reads it.

**Status**: fixed (the statement scanner splits top-level ';' before reading a line)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Mobject.__init__ (color, name, dim, target); add (dedup keeping the last occurrence, existing members moved to the end); add_to_back; remove; set(width=) / set(height=) alone and `mob.width = x` (scale about the centre, zero length no-op); copy of points, style, z_index, updaters, submobjects; save_state / restore; Mobject.update in evaluate (suspended parents, updaters then submobjects, dt = 0 on the first frame); add_updater append / call_updater; remove_updater removing every instance (without become); clear_updaters, suspend / resume_updating over the family; animation suspend / resume; `become` keeps updaters and z_index as in Manim (mobject.cpp:26-48); Mobject() and Group(...) natively; `.animate(run_time=, rate_func=)`; `g += c`.

## Not compared
Lines after 1250 of mobject.py (shift, scale, rotate, flip, stretch, apply_function, apply_matrix, wag, become internals, `_AnimationBuilder`); animation_override_for / override_animation; get_image / show / save_image; get_updaters and the related getters as script values; `_assert_valid_submobjects` errors; Mobject.set on ImageMobject / PMobject; deepcopy of a mobject appearing twice in its own family; a mobject in the scene both top-level and inside a group being updated twice per frame; `g -= b` (VMobject.__isub__).
