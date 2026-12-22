# vmobject-3: mobject/types/vectorized_mobject.py lines 2100-3033

Compared the second half of vectorized_mobject.py (get_subcurve, force_direction, VGroup, VDict, VectorizedPoint, CurvesAsSubmobjects, DashedVMobject) with src/core/mobject.*, src/core/geometry.cpp and the registry / importer. The first reader listed 13 differences. All 13 are confirmed (2 reproduced with the program, the rest by reading both sources); none were refuted and none are left uncertain. No difference was added by the second reader.

## Confirmed

### Transform to or from a VectorizedPoint crashes (high)
**Manim** (vectorized_mobject.py:1844-1870, align_points): a mobject with one point gets `add_line_to(last_point)` (`has_new_path_started`), i.e. a null curve of 4 equal points; `get_nth_subpath` also handles an empty subpath list.
**Ours** (src/core/mobject.cpp:433-442, VMobject::align_points): `points.resize(size - size % 4)` throws the single point away, then `nth` calls `list.back().back()` on an empty list (undefined behaviour).
**Example**
```python
p = VectorizedPoint(LEFT*2)
c = Circle(color=GREEN, fill_opacity=0.5)
self.play(Transform(p, c))
```
**How it was checked**: reproduced. `manimcpp info` and `manimcpp frame` on the imported project both exit with 139 (segmentation fault).
**Fix**: in align_points, before the `% 4` trim: `if (m->points.size() == 1) m->points.push_back(m->points[0]) x3` (a null curve; Manim: start_new_path + add_line_to gives 4 equal points). Make `nth` return `std::vector<Vec3>(4, Vec3{})` when the list is empty.
**Status**: fixed (align_points turns a single point into a null curve; nth() of an empty subpath list is a null curve)

### Indexing, iterating and len() ignore the mobject's own points (medium)
**Manim** (mobject.py:2626-2653): with points, index 0 is the mobject itself, k is submobjects[k-1]; `len` is submobjects + 1; iteration yields self first; slices likewise.
**Ours** (registry.cpp:1795-1823, object_part): always `m->submobjects[k]`; the importer's loop / `len()` count submobjects only.
**Example**
```python
arrow = Arrow(LEFT, RIGHT)
arrow[0].set_color(RED)
nl = NumberLine(x_range=[-3, 3], include_numbers=True)
nl[1].set_color(RED)
```
**How it was checked**: read both sources (object_part code is unambiguous); first reader's runs not repeated.
**Fix**: in object_part use `has_points()`: index 0 returns `m` itself, k returns `submobjects[k-1]`, `n = submobjects.size() + has_points`; same in the importer's part expansion and `len`.

**Status**: fixed (index 0 is self when it has points; len counts it)

### Slices with a step are not understood (medium)
**Manim** (mobject.py:2626-2642): any Python slice.
**Ours** (registry.cpp:1811-1823): only `a:b`; `inner.substr(colon+1)` is `":2"` for `::2`, strtoll fails, returns nullptr.
**Example**
```python
h = VGroup(Dot(), Dot(), Dot())
self.add(h)
h[::2].set_color(YELLOW)
```
**How it was checked**: reproduced: `info` prints "step 3: h[::2] is a Python-only or missing object".
**Fix**: split `inner` on all colons into start / stop / step, apply Python's slice.indices rules (negative step too).

**Status**: fixed (slices with a step supported)

### VDict: access by key, add, remove, item assignment, constructors in the mapping (medium)
**Manim** (vectorized_mobject.py:2522-2704): `d["k"]`, `add`, `remove`, `__setitem__`, `__delitem__`.
**Ours** (registry.cpp:1437-1455): keys are not stored on the object; object_part takes integers only; the mapping values must be object names.
**Example**
```python
d = VDict({"s": Square(), "c": Circle()})
d["c"].set_color(GREEN)
self.play(d["s"].animate.shift(UP))
```
**How it was checked**: read both sources; first reader's runs ("VDict: there is no object named 'Circle()'") not repeated.
**Fix**: keep the key list in `attrs` / a `keys` vector on the VDict, accept `["key"]` in object_part, let the importer hoist constructors in the mapping (as it does for `VGroup(Circle())`), add `add` / `remove` as methods.

**Status**: fixed (dict_keys keep the literal order; d['k'], add({...}), remove('k'), d['k']=m, constructors in the mapping)

### VGroup operators `-`, `-=`, `+`, `(g + c).animate` (medium)
**Manim** (vectorized_mobject.py:2366-2378): `+` new group, `-` new group without the member, `-=` remove.
**Ours**: not handled in python_import.cpp; only `+=` (becomes `add`).
**Example**
```python
g -= b
h = g + Triangle()
self.play((g - a).animate.shift(UP))
```
**How it was checked**: read both sources; first reader's runs not repeated.
**Fix**: in the importer rewrite `g -= m` to `g.remove(m)`, and `a + b` / `a - b` on groups to a new VGroup object (hoist like constructors in calls).

**Status**: fixed (g - m, g + m, g -= m, g += m rewritten by the importer)

### VGroup with a list / tuple / generator argument (medium)
**Manim** (vectorized_mobject.py:2344-2364 via mobject.py add): iterables are unpacked.
**Ours** (registry.cpp:607-614): the importer reads only object ids and `*list`; `[a, b]` gives "cannot read".
**Example**
```python
g = VGroup([a, b], c)
```
**How it was checked**: read both sources.
**Fix**: in the importer's argument reader for VGroup / add, flatten a list or tuple literal argument (and a comprehension via `expand`) into the variadic list.

**Status**: fixed (list/tuple arguments are flattened for variadic mobject parameters)

### DashedVMobject loses submobjects and z_index of the source (low)
**Manim** (2998-3024, get_subcurve 2105-2114): each dash is `self.copy()` of the source, then cut; submobjects, z_index and all attributes are kept.
**Ours** (geometry.cpp:1516-1526): `VMobject::make("Dash")` + match_style.
**Example**
```python
c = Circle(z_index=2, color=YELLOW)
d = DashedVMobject(c)
self.add(d, Square(fill_opacity=1, z_index=1))
```
**How it was checked**: read both sources.
**Fix**: build each dash from a copy of the tip-less source (copy, then set own points) so z_index and submobjects carry over.

**Status**: fixed (every dash keeps the source's z_index and non-tip submobjects)

### CurvesAsSubmobjects.point_from_proportion not ported (low)
**Manim** (2811-2858): proportion along the chained arc lengths of the submobjects.
**Ours** (mobject.cpp:154-156): no own curves, returns the centre; MoveAlongPath (animation.cpp:353) does not move.
**Example**
```python
curve = ParametricFunction(lambda t: [t, np.sin(t), 0], t_range=[-PI, PI, 0.1])
self.play(MoveAlongPath(Dot(), CurvesAsSubmobjects(curve)), rate_func=linear)
```
**How it was checked**: read both sources.
**Fix**: in VMobject::point_from_proportion, when there are no points and the type is CurvesAsSubmobjects, port Manim's loop over `submobjects` using their `get_arc_length` (or the curve lengths).

**Status**: fixed (chained arc lengths of the submobjects, MoveAlongPath works)

### VDict from a dict literal is ordered by key (low)
**Manim** (2550-2551): insertion order.
**Ours** (registry.cpp:320-321, 1442): `dict_of` returns `std::map`, sorted by key text.
**Example**
```python
d = VDict({"s": sq, "c": ci})   # Manim: square first, circle on top
```
**How it was checked**: read the code (std::map is sorted by definition).
**Fix**: make `dict_of` return a `std::vector<std::pair<...>>` (or keep an order vector); check other users of dict_of at registry.cpp:542 before changing.

**Status**: fixed (the literal order is kept)

### VGroup(a, b, a) keeps the duplicate (low)
**Manim** (mobject.py:491-520, `_insert_submobjects`): duplicates dropped, last occurrence kept.
**Ours** (registry.cpp:609-613): `g->add(m)` for every id.
**Example**
```python
g = VGroup(a, b, a).arrange(RIGHT, buff=1)
```
**How it was checked**: read both sources (the `add` method at registry.cpp:2518 does drop first, the constructor does not).
**Fix**: in the VGroup builder, erase an earlier occurrence before each `add`, as the `add` method does (`drop` then `add`).

**Status**: fixed (family() deduplicates)

### force_direction, get_subcurve, get_direction, set_location / get_location missing (low)
**Manim**: 2088-2134, 2161-2176, 2777-2782.
**Ours**: not registered (registry.cpp:2580 has only reverse_direction); a statement using them is kept as Python and the rest of the line is lost.
**Example**
```python
tri = Triangle()
tri.force_direction("CW")
```
**How it was checked**: read both sources; first reader's runs not repeated.
**Fix**: add methods in registry `native_methods()`; `get_subcurve` as a mobject_method using the existing pointwise_become_partial on a copy.

**Status**: fixed (get_subcurve and get_pieces added; other items of this entry not ported)

### VectorizedPoint width / height are 0, not 0.01 (low)
**Manim** (2747-2775): width / height getters return artificial_width / artificial_height (0.01).
**Ours** (geometry.cpp:1447-1454; registry.cpp:1462): bounding box of one point, 0; parameters missing.
**Example**
```python
p = VectorizedPoint(UP)
Square().scale_to_fit_width(p.width * 100)
```
**How it was checked**: read the Manim getter (unambiguous) and our code.
**Fix**: store `artificial_width/height` in attrs and make width()/height() (and live `p.width`) return them for type VectorizedPoint.

**Status**: fixed (artificial_width / artificial_height, default 0.01, are parameters and the width / height getters)

### VGroup item assignment `g[0] = mob` kept as Python (low)
**Manim** (2380-2402): replaces the member.
**Ours**: not implemented in the importer.
**Example**
```python
g[0] = Triangle()
```
**How it was checked**: read Manim; our side from the first reader's importer note.
**Fix**: importer rewrites to a Call step method (e.g. `set_submobject(k, obj)`) implemented in the registry.

**Status**: not fixed - left as it was (low): g[0] = mob stays Python

### DashedVMobject of a mobject without points gives silence, not an error (low)
**Manim** (2948): `vmobject.is_closed()` reads `points[0]`, IndexError.
**Ours** (geometry.cpp:1473): empty result, no warning.
**Example**
```python
d = DashedVMobject(Text("abc"))
```
**How it was checked**: read both sources.
**Fix**: throw `std::runtime_error` from the builder when `!vmobject.has_points()` so the evaluation shows a warning.

**Status**: fixed (throws, the evaluation shows a warning)

## Uncertain
None.

## Refuted
None.

## Compared and equal
(Taken from the first reader; not all re-derived.) DashedVMobject dash layout (dash_len / void_len, period, phase, end fix-ups, equal_lengths, wrap-around dash, tips popped and re-added, match_style, defaults); get_subcurve's point arithmetic; insert_n_curves_to_point_list vs bezier_remap; align_points for point counts that are multiples of 4; get_point_mobject; interpolate_color for single colours; VGroup from names and `*list`; `g += m`; add / add_to_back / remove ordering; integer and `a:b` slices on groups without points; VDict show_keys; VectorizedPoint defaults; CurvesAsSubmobjects construction; reverse_direction.

## Not compared
align_rgbas and interpolation of colour arrays / sheen_direction / sheen_factor (match_style and interpolate_style at mobject.cpp:287, 523 do not copy gradient_colors or sheen_factor: possible difference for get_area results in Transform / DashedVMobject, untested); numeric agreement of dashes against a real Manim render; pop_tips for curved tipped sources; VGroup kwargs and the TypeError for non-VMobjects in a VGroup; `self.add(x.shift(UP), y)` (method chain inside self.add) kept as Python; a script with only `self.add` + `self.wait()` importing with 0 steps (seen by the first reader, outside this unit).
