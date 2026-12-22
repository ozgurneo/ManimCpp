# mobject-3: manim/mobject/mobject.py lines 2500-3700

The second reader checked the 15 differences of the first reader against Manim 0.22.1 (`mobject/mobject.py`, `animation/transform.py`, `utils/iterables.py`) and against `src/core/mobject.cpp`, `src/model/registry.cpp` and `src/model/project.cpp`. 15 are confirmed, 0 uncertain, 0 refuted; the impact of the `.animate(path_arc=...)` and `set_z_index` entries is unchanged, the Succession entry is raised from "medium confidence" to confirmed (low impact) after tracing `_MethodAnimation.finish`. Four were reproduced with `manimcpp import` (arrange `aligned_edge`, `match_x` with direction, `set_z_index(family=False)`, `.always`); the others are tied to lines on both sides. No extra differences were added.

## Confirmed

### arrange(): no aligned_edge or other next_to kwargs; the importer drops the statement and its group (high)
**Manim** mobject.py:2737-2765: `m2.next_to(m1, direction, buff, **kwargs)` per pair, so `aligned_edge`, `submobject_to_align`, `index_of_submobject_to_align`, `coor_mask` work.
**Ours** registry.cpp:2643-2650: parameters are only `direction`, `buff`, `center`.
**Example**
```python
g = VGroup(Square(), Circle(), Triangle()).arrange(DOWN, aligned_edge=LEFT, buff=0.3)
self.add(g)
```
**How it was checked** `manimcpp import`: "arrange has no parameter 'aligned_edge'", the statement is kept as Python, then "no object named 'g'" and `self.add(g)` is lost too.
**Fix** Add the next_to parameters (`aligned_edge`, `submobject_to_align`, `index_of_submobject_to_align`, `coor_mask`) to the `arrange` schema and pass them on to `next_to` in the lambda at registry.cpp:2646.
**Status**: fixed (aligned_edge, coor_mask, index_of_submobject_to_align; arrange_in_grid not changed)

### A fixed-in-frame mobject that is redrawn loses fixed_in_frame (high)
**Manim** mobject.py:3447-3451: `become` copies only points and colours; the mobject stays in `camera.fixed_in_frame_mobjects`.
**Ours** mobject.cpp:26-48 `VMobject::become` does `*this = *c`, which also overwrites `fixed_in_frame`, `fixed_orientation`, `shade_in_3d` (flags set at project.cpp:333); `always_redraw` calls it every frame (registry.cpp:1477).
**Example**
```python
label = always_redraw(lambda: Square(side_length=t.get_value(), color=RED).to_corner(UL))
self.add_fixed_in_frame_mobjects(label)
```
**How it was checked** Read both sides; the first reader rendered the frame.
**Fix** In `become` keep these flags (see the next entry: keep everything that Manim does not copy).
**Status**: fixed (VMobject::become keeps fixed_in_frame, fixed_orientation, shade_in_3d, saved_state, target, time_updater)

### Indexing a mobject with points and submobjects: index 0 is the mobject itself (medium)
**Manim** mobject.py:2626-2653: with points, `mob[0]` is `mob`, `mob[i]` is `submobjects[i-1]`, `len` and iteration count it, slices include it. `VGroup.__getitem__` (vectorized_mobject.py:2404) only casts.
**Ours** registry.cpp:1793-1823 `object_part` indexes `submobjects` only.
**Example**
```python
sq = Square(color=RED); t = Text('A'); sq.add(t)
sq[1].set_color(GREEN)
sq[0].shift(LEFT * 3)
```
**How it was checked** Read both sides; rendered by the first reader.
**Fix** In `object_part` use `n = submobjects.size() + has_points()`, return `m` for index 0 when it has points and `submobjects[k-1]` otherwise; the same shift in slices and in the importer's unrolling of `for part in mob`.

**Status**: fixed (object_part follows Mobject.__getitem__: index 0 is self when it has points)

### .animate: methods are not applied to the real mobject at the end (medium)
**Manim** transform.py:443-451 `_MethodAnimation.finish` calls every method on `self.mobject`; built at mobject.py:3611-3619. z_index, `DecimalNumber.number`, `.set()` attributes, added submobjects survive.
**Ours** animation.cpp:289-294 `Animate` is a Transform to a copy; registry.cpp:2685-2697, 2753-2760 give nothing at finish.
**Example**
```python
self.add(c, s)
self.play(c.animate.set_z_index(1))
```
**How it was checked** Read both sides; rendered by the first reader.
**Fix** Give `Animate` a `finish` hook that runs the method list on the real mobject (the same `apply` closures) after the interpolation, before the final `interpolate(1)` as in Manim.

**Status**: fixed (the Animate class applies its methods at finish)

### .animate(path_arc=...) is ignored (medium)
**Manim** mobject.py:3573-3582, 3616-3617: every anim arg is `setattr` on the animation.
**Ours** registry.cpp:2689 and 2759 call `mc::Animate` without `path_arc` (animation.cpp:289 already accepts it); the importer leaves it in `extra_kwargs`.
**Example**
```python
self.play(a.animate(path_arc=PI).shift(RIGHT * 6))
```
**How it was checked** Read both sides; the first reader rendered half time (dot in the middle of the straight line).
**Fix** Read `path_arc` (and `lag_ratio`) from the animate parameters and pass it as the third argument of `mc::Animate`.

**Status**: fixed (path_arc is applied by apply_path_params)

### Transform from a mobject with points and submobjects to a group: pairing (medium)
**Manim** mobject.py:3211-3216 `push_self_into_submobjects` does `self.add(copy)` (appends).
**Ours** mobject.cpp:475-480 inserts at `begin()`.
**Example**
```python
self.play(Transform(arrow, VGroup(Circle(color=GREEN), Square(color=BLUE))))
```
**How it was checked** Read both sides (the one-line difference is unambiguous); rendered by the first reader.
**Fix** `submobjects.push_back(c)` in `push_self_into_submobjects`.

**Status**: fixed (family order now appends self (push_self_into_submobjects) like Manim)

### arrange_in_grid: only rows, cols, one buff (medium)
**Manim** mobject.py:2767-3020: tuple `buff`, `cell_alignment`, `row_alignments`, `col_alignments`, `row_heights`, `col_widths`, `flow_order`, ValueError when `rows*cols < len`.
**Ours** registry.cpp:2651-2673: `rows`, `cols`, `buff` only.
**Example**
```python
h.arrange_in_grid(rows=2, buff=(0.1, 0.6), col_alignments="lcr")
```
**How it was checked** Read both sides; same importer behaviour as for `arrange` (statement kept as Python).
**Fix** Port the remaining parameters from the Manim source into the same lambda; throw on too few cells.

**Status**: fixed (full port: rows, cols, buff tuple, cell_alignment, row/col alignments, row_heights, col_widths, flow_order)

### A mobject twice in a family is moved or scaled twice (medium)
**Manim** mobject.py:2667-2735: `get_family` ends with `remove_list_redundancies` (utils/iterables.py:330, keeps the last occurrence); `family_members_with_points` builds on it, and shift, scale, rotate use it.
**Ours** mobject.cpp:51-58 `family()` has no de-duplication; `apply_points` iterates it.
**Example**
```python
g = VGroup(a, VGroup(a, b)); g.shift(UP * 2)
```
**How it was checked** Read both sides; rendered by the first reader (a at y=4).
**Fix** De-duplicate `family()` (keep the last occurrence, guard against cycles like `_iter_family`); check the cost for large families (use a pointer set).

**Status**: fixed (family() removes redundancies like remove_list_redundancies)

### become() replaces everything, not only points and colours (medium)
**Manim** mobject.py:3321-3451: per family member `points` and `interpolate_color` only (copies the style fields listed in vectorized_mobject.py); `saved_state`, `target`, attributes, updaters, z_index and the class stay.
**Ours** mobject.cpp:26-48: `*this = *c`, then only updaters, suspension and z_index are restored.
**Example**
```python
sq.save_state(); sq.become(Circle().shift(RIGHT * 3)); self.play(Restore(sq))
```
**How it was checked** Read both sides; the first reader reproduced "Restore: the object has no saved state".
**Fix** Keep `saved_state`, `target`, `attrs`, `type_name`, the fixed-in-frame flags and the other non-style fields; copy only points, colours, widths, sheen. Fixes the fixed_in_frame entry as well.

**Status**: not fixed - our attrs/type_name carry geometry data (tip_index, arrow flags, glyph info) that must follow the drawn points; saved_state, target, flags, updaters and z_index are kept

### match_x / match_y ignore direction; match_width / match_height take no kwargs (medium)
**Manim** mobject.py:2565-2601: `match_coord(mobject, dim, direction)`; `match_dim_size` passes `**kwargs` to `rescale_to_fit` (about_point, about_edge, stretch).
**Ours** registry.cpp:2393-2409: one parameter, centre only.
**Example**
```python
d = Dot().match_x(a, LEFT)
```
**How it was checked** `manimcpp import`: "too many positional arguments", `d` unknown afterwards.
**Fix** Add `direction` to `match_x` / `match_y` (`set_coord(t, o->get_coord(dim, dir), dim, dir)`), and `stretch`, `about_point`, `about_edge` to the width / height variants.

**Status**: fixed (match_x/y/z take a direction; match_width/height/depth take stretch and about_* kwargs)

### Methods that are not native: sort, shuffle, invert, match_depth, match_z, match_coord, match_dim_size, match_points, set_z_index_by_z_Point3D, get_pieces (medium)
**Manim** mobject.py:3022-3113, 2565-2601, 3453-3472, 3532-3542, 2535-2544.
**Ours** no entry in `native_methods` (registry.cpp:2285-2675).
**Example**
```python
s2 = s.copy(); s2.invert(); s2.shift(DOWN)
```
**How it was checked** Grep for the names in src/ (no matches in the registry); the first reader saw the Python-code steps.
**Fix** Add `Mth` entries: `invert` reverses `submobjects`, `sort` with the default x key (a lambda key through `Lambda`), `match_z` / `match_depth` like `match_x`, `match_points` copies points; add `arrange_submobjects`, `sort_submobjects`, `shuffle_submobjects` as aliases.

**Status**: fixed (sort, shuffle, invert, match_depth, match_z, match_coord, match_dim_size, match_points, set_z_index_by_z_Point3D, get_pieces added)

### set_z_index(value, family=False) is not accepted (low)
**Manim** mobject.py:3489-3530.
**Ours** registry.cpp:2639-2640: always the family.
**Example**
```python
g.set_z_index(3, family=False)
```
**How it was checked** `manimcpp import`: kept as Python.
**Fix** Add a `family` bool parameter (default true); set only `t.z_index` when false.
**Status**: fixed (family bool parameter)

### become(other, match_height / match_width / match_depth / match_center / stretch) (low)
**Manim** mobject.py:3321-3445. **Ours** registry.cpp:2528-2532: only `mobject`.
**Example**
```python
e.become(c, match_height=True, match_center=True)
```
**How it was checked** Read both sides.
**Fix** Add the flags; scale and move the copy of `other` (not `other` itself) before `t.become`.
**Status**: fixed (match_height, match_width, match_center, stretch; match_depth is accepted and ignored: 2D engine)

### Two .animate animations of one mobject in a Succession (low)
**Manim** mobject.py:3561-3563 (`generate_target()` in each builder init replaces `mobject.target`), 3611-3614 (`build`) and transform.py:432-434: `Succession.__init__` builds both after both builders exist, so both read the second target; the `finish` calls apply the methods to the mobject first and `super().finish()` then sets the points from the target again, so the square ends at (3, 0).
**Ours** animation.cpp:289-294, 169-177: the target is made at `begin` from the current state; the square ends at (3, 2).
**Example**
```python
self.play(Succession(a.animate.shift(UP * 2), a.animate.shift(RIGHT * 3)))
```
**How it was checked** Followed the calls in Manim by reading; ours rendered by the first reader.
**Fix** Rarely written on purpose (it is a Manim pitfall). If wanted: make the target at construction time in the builder and let the last builder win.

**Status**: not fixed - Manim's result depends on the shared mutable mobject.target that every builder overwrites at construction; here each animation computes its own target at begin() from the state at that time (stateless evaluate), so sharing a builder-time target across animations of one play() / Succession would need a cross-animation pass that does not exist; it is a Manim pitfall that scripts avoid

### Slices with a step and get_x / get_y / get_z with a direction (low)
**Manim** mobject.py:2626-2642, 2503-2513.
**Ours** registry.cpp:1811-1823 (one colon only), 1928-1930 and 1951-1955 (no argument).
**Example**
```python
tex[::2].set_color(RED); Dot().set_x(tex.get_x(LEFT))
```
**How it was checked** Read both sides; the first reader saw the evaluation warnings.
**Fix** Parse a third slice field in `object_part` using Python's `slice.indices`; let `live_value` read the `direction` argument of `get_x/y/z` and use `get_critical_point`.

**Status**: fixed (any Python slice with a step is understood; getters with a direction are native)

### mob.always.<method>(...) is kept as Python (low)
**Manim** mobject.py:3622-3637: `add_updater(lambda m: getattr(m, name)(*args), call_updater=True)`.
**Ours** no handling of `.always` in python_import.cpp.
**Example**
```python
d.always.next_to(a, UP)
```
**How it was checked** `manimcpp import`: kept as Python.
**Fix** In the importer rewrite `x.always.m(args)` to `x.add_updater(lambda mob: mob.m(args), call_updater=True)`.

**Status**: fixed (importer rewrite to add_updater(..., call_updater=True))

## Uncertain
None.

## Refuted
None.

## Compared and equal
Taken from the first reader and spot-checked by the second reader where the first reader's findings touched them: arrange without kwargs (pairwise next_to, then center); arrange_in_grid with rows / cols / one buff; align_to; match_width / match_height without kwargs; match_x / match_y without direction; set_z_index with family=True; add_n_more_submobjects; align_submobjects; align_data order; get_point_mobject; interpolate; become keeping updaters and z_index; .animate with run_time / rate_func and chaining; get_start / get_end / get_x / get_y / get_z without arguments; has_points and family_members_with_points filtering (apart from the duplicates).

## Not compared
VMobject overrides outside this range (align_points, align_points_with_larger, interpolate_color details such as sheen_direction, VMobject.match_style family pairing, VGroup.__getitem__ / add); shuffle's random order; get_z_index_reference_point; override_animate for Graph.add_vertices (graph.py); Group with ImageMobject members in arrange; null_point_align when the point-less side has no submobjects (ours skips the push at mobject.cpp:483); become's side effect on the other mobject; match_color on groups; redrawn fixed-in-frame mobjects whose family size changes. Seen outside this part: `self.add(Dot(UP * 2))` and `self.add(ThreeDAxes())` are kept as Python-code steps.
