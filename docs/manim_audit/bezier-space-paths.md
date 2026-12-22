# bezier-space-paths: utils/bezier.py, utils/space_ops.py, utils/paths.py, utils/rate_functions.py, utils/simple_functions.py, utils/iterables.py

The second reader tried to refute the 13 differences listed by the first reader against the Manim 0.22.1 source and our code. 12 are confirmed (several only by reading both sources; none were rerun in the program by this reader, the first reader's reproductions were accepted where the code on both sides is unambiguous), 1 is uncertain, 0 are refuted. No new differences were added.

## Confirmed

### rate_func given as a call with arguments or a lambda is silently ignored natively (medium)
**Manim** (utils/rate_functions.py:258-291, any callable accepted as rate_func): the animation runs with the given curve (squish_rate_func, not_quite_there, lambdas, `there_and_back_with_pause(t, 0.5)`).
**Ours** (src/model/python_import.cpp:818-826): `PK::RateFunc` accepts only a bare identifier that `has_rate_func`; anything else returns false and the text ends up in extra_kwargs, used only by the Python export. Preview and native render use the class default.
**Example**
```python
self.play(Create(c), rate_func=squish_rate_func(smooth, 0.2, 0.8))
self.play(c.animate.shift(RIGHT), rate_func=lambda t: t**2)
```
**How it was checked**: read both sides (importer case PK::RateFunc, rate_func handling at lines 3100-3108); first reader ran the importer and saw no warning.
**Fix**: in the importer, either evaluate calls/lambdas through `Lambda` (expr.cpp) and store an expression as the rate_func, or at least emit a warning and mark the step Python-only. Add `squish_rate_func`, `not_quite_there`, `smooth(t, inflection)` to rate_functions.cpp as parametrised functions.
**Status**: fixed (lambdas and squish_rate_func(...) / not_quite_there(...) become a lambda; smooth(t, k), there_and_back_with_pause(t, ratio), running_start, wiggle, exponential_decay work inside lambdas)

### Gradient colours are not interpolated by Transform (medium)
**Manim** (vectorized_mobject.py:1945-1988): rgbas lists are aligned and interpolated, so at alpha=1 the mobject has the target colours.
**Ours** (src/core/mobject.cpp:523-532 `interpolate_style` does not touch `gradient_colors`; renderer.cpp:159-170 lets a non-empty `gradient_colors` override fill and stroke colour; the only producer is graphing.cpp:1258-1262 `set_colors`, used by get_area / Riemann rectangles): the start gradient stays after the Transform.
**Example**
```python
area = ax.get_area(g, x_range=[0,3], opacity=0.8, color=(BLUE, GREEN))
self.play(Transform(area, Square(color=RED, fill_opacity=1)))
```
**How it was checked**: grep shows `gradient_colors` is never assigned elsewhere (no interpolation, no clearing in Transform finish); first reader rendered the final frame.
**Fix**: in `interpolate_style`, if either side has a gradient, stretch both colour lists to the longer length and interpolate per stop (clear when both are empty); copy the target list at alpha == 1.
**Status**: fixed (interpolate_style stretches and blends the colour lists)

### apply_function never smooths planes (medium)
**Manim** (vectorized_mobject.py:1229, coordinate_systems.py:2779/2810/3049/3103): NumberPlane, ComplexPlane and PolarPlane have `make_smooth_after_applying_functions=True`, so `apply_function` ends with `make_smooth()` over the family.
**Ours** (src/core/mobject.cpp:397-408): only the handle-preserving mapping; no flag; `make_smooth` exists (line 410) but is not called.
**Example**
```python
plane = NumberPlane()
self.play(ApplyPointwiseFunction(lambda p: p + 0.5*np.sin(p[1])*RIGHT, plane))
```
**How it was checked**: read both sides; the flag does not exist in mobject.h. Behaviour on prepared lines (many curves) not rendered.
**Fix**: add a `make_smooth_after_applying_functions` bool to VMobject (set by the plane builders in registry.cpp), and call `make_smooth()` at the end of `apply_function` when it is set. Also port `prepare_for_nonlinear_transform`.
**Status**: fixed (NumberPlane, ComplexPlane and PolarPlane call make_smooth at the end of apply_function; prepare_for_nonlinear_transform is not ported)

### Lambda evaluator lacks space_ops / bezier helpers (medium)
**Manim**: `rotate_vector`, `complex_to_R3`, `spherical_to_cartesian`, `interpolate`, `midpoint`, `angle_of_vector`, ... are plain functions usable in lambdas.
**Ours** (src/core/expr.cpp:146-180): none of them (grep finds no `rotate_vector`, `complex_to_R3`, `midpoint` in src). Evaluation warns "function X() ... is not supported" and the object is not drawn.
**Example**
```python
ParametricFunction(lambda t: rotate_vector(RIGHT*2, t), t_range=[0, TAU])
```
**How it was checked**: grep of src; first reader ran the lambdas.
**Fix**: add the functions to the function table in expr.cpp (rotate_vector via `rotate_vec`, complex_to_R3, R3_to_complex, midpoint, interpolate, angle_of_vector, spherical/cartesian).
**Status**: fixed (rotate_vector, angle_of_vector, angle_between_vectors, complex_to_R3, R3_to_complex, midpoint, interpolate, spherical_to_cartesian, cartesian_to_spherical, get_norm)

### Transform has no path_func / path_arc_centers (low)
**Manim** (animation/transform.py:139-158, utils/paths.py:79-155): custom paths and `path_along_circles`.
**Ours** (registry.cpp:3163-3181; animation.cpp:259): only `path_arc`, `path_arc_axis`, and spiral through SpinInFromNothing. grep for `path_func` / `path_arc_centers` finds only a comment.
**Example**: `Transform(c, sq, path_arc=PI, path_arc_centers=ORIGIN)`.
**How it was checked**: grep of src and read of the registry.
**Fix**: add `path_arc_centers` (port `path_along_circles`) and a `path_func` choice of the named paths (straight, arc, clockwise, counterclockwise, spiral) to Transform; warn on other values.
**Status**: fixed (path_func and path_arc_centers parameters)

### Arc length samples 12 chords, Manim 9 (low)
**Manim** (vectorized_mobject.py:1517-1525): `np.linspace(0, 1, 10)`, 9 chords per curve.
**Ours** (src/core/mobject.cpp:127-136, used at 150 and 159): 12 chords.
**Example**: `dot.move_to(graph.point_from_proportion(0.37))` on a graph with unequal curves.
**How it was checked**: read both; no note in docs says otherwise.
**Fix**: default `samples = 9` in `curve_length` (chords at i/9).
**Status**: fixed (9 chords per curve)

### 2-curve loop treated as open, absolute closed test (low)
**Manim** (bezier.py:1270-1292): 3 anchors with `is_closed` use the closed solver; closed test is per component with relative tolerance.
**Ours** (mobject.cpp:359): `n >= 3` curves required and a norm-based test.
**Example**: `m.set_points_as_corners([UL, DR, UL]); m.make_smooth()`.
**How it was checked**: read both; closed solver with N=2 not run.
**Fix**: use `n >= 2` and `np.allclose`-style per-component test (atol 1e-8, rtol 1e-5); check the Sherman-Morrison code handles n == 2 (u[0] and u[n-1] must be distinct indices, which they are).
**Status**: fixed (closed test per component, np.allclose, and two curves use the closed solver)

### STRAIGHT_PATH_THRESHOLD (low)
**Manim** (utils/paths.py:30, 208, 367): 0.01.
**Ours** (mobject.cpp:545, 556): 1e-6.
**Example**: `Transform(a, b, path_arc=0.005)`.
**How it was checked**: read both.
**Fix**: change the two constants to 0.01.
**Status**: fixed (0.01)

### there_and_back_with_pause slope (low)
**Manim** (rate_functions.py:223): `a = 2.0 / (1.0 - pause_ratio)`.
**Ours** (rate_functions.cpp:33): `a = 1.0 / pause_ratio`. Equal only at the default 1/3.
**Example**: `rate_func=lambda t: there_and_back_with_pause(t, 0.5)` (not reachable natively until the rate_func finding is fixed).
**How it was checked**: read both and compared the formula.
**Fix**: `double a = 2.0 / (1.0 - pause_ratio);`.
**Status**: fixed

### Zero axis in rotate_vec / path_along_arc (low)
**Manim** (space_ops.py:264-267, `rotvec = angle*normalize(axis)`, zero vector gives identity; paths.py:210 uses `fall_back=OUT`).
**Ours** (math.h:42-46, mobject.cpp:546/557): zero axis gives `v*cos(angle)`.
**Example**: `sq.rotate(PI/2, axis=ORIGIN)`.
**How it was checked**: read both.
**Fix**: in `rotate_vec` return `v` when the axis norm is 0; in path functions use `axis.normalized()` with OUT as fall-back.
**Status**: fixed for rotate_vec (zero axis is the identity)

### proportion_from_point and Bezier point-lookup helpers missing (low)
**Manim** (vectorized_mobject.py:1685-1740, bezier.py:1967-2082).
**Ours**: no MethodDef (grep `proportion_from_point` has no hit in src); kept as Python code.
**Example**: `alpha = circle.proportion_from_point(dot.get_center())`.
**How it was checked**: grep of src.
**Fix**: add a method in registry.cpp reusing `curve_length` and a closest-point-on-curve search.
**Status**: fixed (proportion_from_point method)

### input_to_graph_point bisects 60 times (low)
**Manim** (simple_functions.py:20-76): stops when the interval is <= 1e-4 and returns the mid of the last interval.
**Ours** (graphing.cpp:1157-1169): 60 halvings. Result can differ by up to ~1e-4 of the proportion.
**Example**: `ax.input_to_graph_point(2, graph)` on a non-`plot` graph.
**How it was checked**: read both. Note Manim's version also returns None for non-bracketing input, ours throws.
**Fix**: loop `while (hi - lo > 1e-4)` with the same midpoint and early-exit rules.
**Status**: fixed (binary_search with tolerance 1e-4, ported literally)

## Uncertain

### pointwise_become_partial pads with degenerate curves (low)
**Manim** (vectorized_mobject.py:1990-2086): the partial mobject has exactly the needed curves; zero curves returns self unchanged (line 2033).
**Ours** (mobject.cpp:308-332): pads to the source's point count (a deliberate comment says it keeps alignment) and clears the points when the source has none.
The zero-curve difference is real but harmless (both are empty when self is a copy of the source). Whether the padding changes a visible result depends on whether Transform skips `align_points` when point counts match; settling it needs a frame of `Transform` of a half-drawn `Create` mobject whose point count equals the target's, compared against Manim's alignment by subpaths.
**Status**: fixed (no padding: only the needed curves, like Manim)

## Refuted
None.

## Compared and equal
(taken from the first reader, not re-checked by this reader) All 45 rate functions except the parameterised there_and_back_with_pause; partial_bezier_points; integer_interpolate; insert_n_curves_to_point_list; open and closed smooth-handle systems; 2-anchor case; interpolate_color; point_from_proportion algorithm; get_unit_normal; z_to_vector; regular_vertices and compass_directions; shoelace direction; line_intersection; rotate direction; path_along_arc centre formula and PI case; spiral_path formula; make_even / add_n_more_submobjects; align_points subpath handling; sigmoid, clip.

## Not compared
space_ops quaternion functions, angle_of_vector / angle_between_vectors numerics, earclip_triangulation, perpendicular_bisector, get_winding_number, cross2d, find_intersection; get_quadratic_approximation_of_cubic; numerical equality of the Thomas / Sherman-Morrison solution with Manim's memoised solver (argued, not run); iterables helpers without an engine counterpart (adjacent_pairs, batch_by_property, list_update, remove_list_redundancies, uniq_chain, tuplify, resize_*); null_point_align's non-empty condition; expr.cpp operator semantics; animation.cpp lag_ratio scheduling. This reader did not run the program, so no finding here was reproduced independently.
