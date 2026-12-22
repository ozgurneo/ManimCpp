# three-d: mobject/three_d/three_dimensions.py, polyhedra.py, three_d_utils.py

The second reader re-read the Manim 0.22.1 sources (Surface, Cube, Cone, Cylinder, Line3D, Arrow3D, Polyhedron, Graph edge construction, VMobject/Mobject `__init__`, the Cairo camera's joint map) against `src/core/three_d.cpp` and the 3D entries of `src/model/registry.cpp`, and reproduced the importer side with `manimcpp import`. All 14 findings of the first reader were checked: 14 confirmed, 0 uncertain, 0 refuted (impacts adjusted for none; two low findings keep "low"). No extra difference was added.

## Confirmed

### get_start() / get_end() of Line3D, Arrow3D and Cone return ORIGIN (high)
**Manim** (three_dimensions.py:1083-1101, :1281-1282, :737-741): `Line3D.get_start/get_end` return `self.start` / `self.end`; `Arrow3D.get_end()` is `end_point.get_center()`; `Cone.get_start/get_end` are the centres of its two VectorizedPoints.
**Ours** (registry.cpp:1927, :1939 `live_value`; mobject.cpp:124-125): `m.start_point()` / `m.end_point()` of the group node, which has no points, so `ORIGIN`. No warning.
**Example**
```python
line = Line3D(start=[0, -2, 0], end=[0, 2, 1], color=YELLOW)
arrow = Arrow3D(start=[-2, 0, 0], end=[-2, 2, 2])
d = Dot3D(point=line.get_end(), radius=0.3, color=RED)
e = Dot3D(point=arrow.get_end(), radius=0.3, color=GREEN)
self.add(line, arrow, d, e)
```
**How it was checked** Both sources read. The first reader's frame shows the dots at the origin; the code path (a pointless group, `points.empty() ? ORIGIN`) is unambiguous.
**Fix** In `live_value` (registry.cpp), for `type_name` Line3D / Arrow3D / Cone return the stored start/end: either keep `attrs["start"/"end"]` in `Line3D()` / `Arrow3D()` (Arrow3D: end = the VectorizedPoint child, so it follows transforms) or, generically, use the centre of the child `VectorizedPoint`s for Arrow3D/Cone, and for Line3D the parameters (or the transformed endpoints stored as VectorizedPoints).
**Status**: fixed (Line3D keeps start / end attrs, Arrow3D.get_end and Cone.get_start / get_end read their VectorizedPoint children)

### Cube(color=...) / Prism(color=...) recolours the faces; in Manim the fill stays BLUE (high)
**Manim** (three_dimensions.py:561-575; vectorized_mobject.py:107-171; mobject.py:127-131): `Cube` always passes `fill_color=fill_color` (default BLUE) to `VMobject.__init__`. `Mobject.__init__` first does `self.color = RED` (a property, `set_color`, on the still empty group), then `generate_points`, then `init_colors` (faces get RED fill and stroke), and finally `VMobject.__init__` ends with `self.fill_color = BLUE` (`set_fill`, family) which turns every face BLUE again. Result: a blue cube whose (width 0) stroke is RED; with `stroke_width=2` the edges are red.
**Ours** (registry.cpp:1277-1294 `solid_style`): `m.set_color(color)` on the whole family after building: fill and stroke both RED.
**Example**
```python
cube = Cube(color=RED)
prism = Prism(dimensions=[1, 2, 3], color=GREEN)
self.add(cube, prism)
```
**How it was checked** Followed the call order in the Manim source (above); first reader's render shows red / green.
**Fix** In `solid_style` replace `set_color(color)` by: set only the stroke colour of the family to `color` (when `stroke_color` is not given) and leave the fill at `fill_color` (default BLUE); `fill_color`/`stroke_color` keep their current handling.
**Status**: fixed (solid_style colours only the strokes with color; fill stays fill_color)

### Dot3D, Line3D and Arrow3D ignore the style keyword arguments handed on to the surface (medium)
**Manim** (:519-528, :1000-1052, :1243-1274, :173-204): `**kwargs` of Dot3D go to `Sphere` then `Surface` (fill_opacity, stroke_width, checkerboard_colors...), Line3D's go to `Cylinder`, Arrow3D's to the line and to the `Cone`. `Dot3D.set_color` keeps the opacity.
**Ours** (three_d.cpp:53-61, :148-172; registry.cpp:1272-1276, :1311-1322; containers set at registry.cpp:403-413): the builders make a fresh `SurfaceConfig`; Dot3D reads only the resolution from `surface(p, 8)`. `apply_common` runs with `family=false` for these "containers", so fill_opacity etc. end up on the empty group node only.
**Example**
```python
d = Dot3D(point=[0, 0, 2], color=RED, fill_opacity=0.2, radius=0.5)
self.add(d)
```
**How it was checked** Both sides read; `Dot3D(... fill_opacity=0.2)` renders opaque (first reader's frame); the importer keeps the value as a normal parameter with no note.
**Fix** Build a `SurfaceConfig` with `surface(p, ...)` in the Dot3D / Line3D / Arrow3D builders and pass it through (extend `Dot3D()`, `Line3D()`, `Arrow3D()` signatures with a `SurfaceConfig`, as `Cylinder` / `Cone` already take one).
**Status**: fixed (the style keywords build a SurfaceConfig that goes to the Sphere / Cylinder / Cone, with checkerboard_colors too)

### Polyhedron.faces / Polyhedron.graph are not parts of the object (medium)
**Manim** (polyhedra.py:124-129, docs example :86-95): `faces` (VGroup of polygons) and `graph` (Graph: vertices then edges) are attributes; `o.faces[2].set_color(YELLOW)`, `o.graph[0].set_color(RED)` are in Manim's own documentation.
**Ours** (three_d.cpp:184-218): the two children are submobjects 0 and 1 without names; the importer does not resolve `.faces` / `.graph`.
**Example**
```python
o = Octahedron(edge_length=3)
o.faces[2].set_color(YELLOW)
o.graph[0].set_color(RED)
self.add(o)
```
**How it was checked** Reproduced: "kept as Python: o.faces[2].set_color(YELLOW)", "kept as Python: o.graph[0].set_color(RED)".
**Fix** Teach the importer / part resolver the attributes `faces` -> submobject 0 and `graph` -> submobject 1 of the Polyhedron family (same mechanism as `ax.x_axis`), indexing into them afterwards.
**Status**: fixed (the importer and object_part resolve .faces and .graph of the polyhedra: submobjects 0 and 1, indexing works afterwards)

### faces_config / graph_config of Polyhedron and the solids / ConvexHull3D are silently ignored (medium)
**Manim** (polyhedra.py:98-117, :145): `faces_config` is merged into the `Polygon` keyword arguments, `graph_config` into the `Graph` (vertex_type, vertex_config, edge_config). The solids forward `**kwargs` (their docs use them).
**Ours** (registry.cpp:1332-1350; three_d.cpp:198-214): no such parameters; the importer stores them in `extra_kwargs`; the builder uses fixed fill_opacity 0.5, Dot3D vertices, invisible edges.
**Example**
```python
t = Tetrahedron(faces_config={"fill_opacity": 1, "fill_color": RED, "stroke_opacity": 0})
self.add(t)
```
**How it was checked** Reproduced: JSON has `"extra_kwargs": "faces_config={\"fill_opacity\": 1, \"fill_color\": RED}"` and no note is printed.
**Fix** Add `faces_config` (dict: fill_opacity, fill_color, stroke_*), and optionally `graph_config` (vertex radius/colour, edge stroke) parameters to the Polyhedron family in registry.cpp and pass a small config struct to `Polyhedron()`; warn on unsupported keys.
**Status**: fixed (faces_config and graph_config (vertex_config: radius, colour, opacity...; edge_config) on Polyhedron, the four solids and ConvexHull3D; other keys give a warning)

### Surface.set_fill_by_checkerboard is not a native method (medium)
**Manim** (:209-232): face `(u_index + v_index) % n` gets colour `i`, optional opacity.
**Ours**: not in `native_methods`; the importer keeps `s.set_fill_by_checkerboard(RED, BLUE, opacity=0.5)` as Python.
**Example**
```python
s = Sphere()
s.set_fill_by_checkerboard(RED, BLUE, opacity=0.5)
self.add(s)
```
**How it was checked** Reproduced ("kept as Python: s.set_fill_by_checkerboard...").
**Fix** Add a native method next to `set_fill_by_value` (registry.cpp ~2454): iterate the Surface's face children (not the Cone/Cylinder bases and VectorizedPoints) with their grid index (store u/v index in `attrs`, or compute from child order `i * nv + j`).
**Status**: fixed (native method; the faces keep u_index / v_index)

### set_fill_by_value(axes, colors=[...]) is kept as Python (medium)
**Manim** (:288-294): `colors` is accepted as the old name of `colorscale` when `colorscale` is None (any other extra kwarg raises ValueError).
**Ours** (registry.cpp:2454-2456): parameters axes, colorscale, axis only.
**Example**
```python
s.set_fill_by_value(axes=axes, colors=[(RED, -0.5), (YELLOW, 0), (GREEN, 0.5)], axis=2)
```
**How it was checked** Reproduced: "set_fill_by_value has no parameter 'colors'" and the statement is kept as Python.
**Fix** Alias `colors` to `colorscale` in the method's parameter list / importer argument mapping.
**Status**: fixed (colors is accepted as the old name of colorscale)

### Line3D / Arrow3D between two mobjects is not imported (medium)
**Manim** (:1021-1081): `start` / `end` may be mobjects (`pointify`: centre, then `get_boundary_point` towards the other one).
**Ours** (registry.cpp:1311-1322): `start` / `end` are vectors only.
**Example**
```python
d1 = Dot3D(point=[0, 0, 1])
d2 = Dot3D(point=[2, 0, 0])
l2 = Line3D(d1, d2, color=YELLOW)
self.add(d1, d2, l2)
```
**How it was checked** Reproduced: "kept as Python: l2 = Line3D(d1, d2, color=YELLOW) (cannot read d1 for start)", and the later `self.add(d1, d2, l2)` becomes a Python step ("objects the editor does not know"), so all three disappear from the preview.
**Fix** In the Line3D/Arrow3D builders accept an object name for start/end (as other classes take mobject parameters through `ctx.lookup`) and compute the centre / `get_critical_point`-style boundary point in the direction of the other end.
**Status**: fixed (start / end are mobject-or-point parameters, resolved like Line._set_start_and_end_attrs)

### Cone.set_direction / Cylinder.set_direction, Line3D.parallel_to / perpendicular_to are missing (medium)
**Manim** (:773-783, :942-954, :1103-1203): `set_direction` undoes the stored `_current_phi/_theta` rotation about ORIGIN and applies the new one; `parallel_to` / `perpendicular_to` are classmethods building a Line3D (default length 5).
**Ours**: `rotate_to_direction` (three_d.cpp:93-100) is only used in constructors and stores no current angles; the importer reports "Line3D.parallel_to is not a Manim mobject class" and keeps `cyl.set_direction(RIGHT)` as Python.
**Example**
```python
line1 = Line3D(RIGHT * 2, UP + OUT, color=RED)
line3 = Line3D.parallel_to(line1, color=YELLOW)
cyl = Cylinder()
cyl.set_direction(RIGHT)
```
**How it was checked** Reproduced the importer output for both; Manim source read.
**Fix** Store `_current_theta/_phi` in `attrs` in `rotate_to_direction`, add `set_direction` as a native method; add the two Line3D classmethods as builders (parallel_to: `Line3D(point - dir*length/2 ... )` as in the source).
**Status**: fixed (set_direction undoes the stored cur_theta / cur_phi rotation and applies the new one; Line3D.parallel_to / perpendicular_to as constructors)

### Line3D / Arrow3D resolution given as a tuple is ignored (low)
**Manim** (:1010-1012): `(2, resolution)` for an int, the tuple itself otherwise.
**Ours** (registry.cpp:1311, :1318; three_d.cpp:151): `Pi("resolution")`, `u_resolution` fixed to 2.
**Example**
```python
line = Line3D(start=ORIGIN, end=[2, 2, 2], resolution=(4, 24))
```
**How it was checked** Reproduced: JSON has `"extra_kwargs": "resolution=(4, 24)"` and `"resolution": 24`.
**Fix** Use the `resolution(...)` Python parameter plus `surface()` as for Cylinder; give `Line3D()` a u resolution.
**Status**: fixed (an int is (2, n), a tuple is (u, v); Line3D, Arrow3D, parallel_to, perpendicular_to)

### Surface(should_make_jagged=True) is ignored (low)
**Manim** (:128, :156-157): `make_jagged()` after `apply_function`: straight edges.
**Ours** (three_d.cpp:18-41; registry.cpp:1230-1246): no option, no note.
**Example**
```python
s = Surface(lambda u, v: np.array([np.cos(u) * np.sin(v), np.sin(u) * np.sin(v), -np.cos(v)]), u_range=[0, TAU], v_range=[0, PI], resolution=4, should_make_jagged=True)
```
**How it was checked** Both sources read (`make_jagged` is `change_anchor_mode("jagged")`); visible only at low resolution.
**Fix** Add the Bool parameter and, after `apply_function`, set every face's handles to the chord thirds (the engine's jagged anchor mode, if present).
**Status**: fixed (should_make_jagged parameter: make_jagged() after the function)

### Arrow3D shorter than its tip: Manim's cone points backwards (low)
**Manim** (:1263-1274): `set_start_and_end_attrs(start, end - height * direction)` recomputes `self.direction` from the shortened (reversed when length < height) vector; the cone then uses the flipped direction.
**Ours** (three_d.cpp:159-166): the cone uses the original direction.
**Example**
```python
a = Arrow3D(start=ORIGIN, end=[0, 0.2, 0])
```
**How it was checked** Followed the calls: `vect = (L - h) * dir`, `direction = normalize(vect) = -dir` when `L < h`; the Cone is built with `direction=self.direction` after that.
**Fix** In `Arrow3D()` compute `cone_dir = (end - height * direction - start).normalized()` and pass it to `Cone`.
**Status**: fixed (the cone direction comes from end - height * direction - start)

### Polyhedron graph has fewer (invisible) edge lines than Manim (low)
**Manim** (polyhedra.py:131-136; graph.py:1570-1581, :591-627): `get_edges` returns every cyclic pair of every face; `edges` is a dict keyed by the ordered pair, so `(u, v)` and `(v, u)` are two Lines (duplicates of the same ordered pair collapse). Tetrahedron: 8 edge mobjects (checked by listing the face pairs).
**Ours** (three_d.cpp:194-195): one line per undirected edge (6).
**Example**
```python
t = Tetrahedron()
self.play(Create(t))
```
**How it was checked** Enumerated the ordered pairs of the Tetrahedron face list by hand (8) and read our `edges.insert` / reverse test (6). Strokes are invisible; only family counts (sub-alpha of Create / Write / lag ratios) and indices into `graph` change.
**Fix** Keep a set of ordered pairs only (drop the reverse test).
**Status**: fixed (one line per ordered pair: 8 for a Tetrahedron)

### Cube faces use miter joins; Manim builds them with joint_type=BEVEL (low)
**Manim** (:580-584; camera.py:46-49, :855): `Square(..., joint_type=BEVEL)` and the Cairo camera maps it to `LineJoin.BEVEL`.
**Ours** (three_d.cpp:73; renderer.cpp:340): no `joint_type` in the engine, always miter.
**Example**
```python
cube = Cube(stroke_width=4, stroke_color=WHITE)
```
**How it was checked** Both sides read; no difference at the default stroke width 0.
**Fix** Add a `joint_type` field on `VMobject` (read it in renderer.cpp:340) and set BEVEL on the Cube faces (also fixes `joint_type=` on any mobject).
**Status**: fixed (Cube faces have joint_type BEVEL; the renderer reads joint_type)

### Polyhedron has no update_faces updater (low)
**Manim** (polyhedra.py:129, :148-160): the faces are rebuilt from the vertex centres at every frame (`faces.match_points`).
**Ours** (three_d.cpp:184-218): static faces.
**Example**
```python
o = Octahedron()
self.add(o)
self.play(o.graph[0].animate.shift(UP))
```
**How it was checked** Source read; not reachable today because `o.graph[0]` is kept as Python (see the finding above), so impact stays low until that is resolved.
**Fix** Rebuild the face points from the vertex children in `evaluate` (or an updater) for `Polyhedron` family types.
**Status**: fixed (a Polyhedron updater rebuilds the face points from the vertex centres; evaluate steps frame by frame for these types)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Taken over from the first reader and re-read where it mattered: ThreeDVMobject (shade_in_3d); Surface grid, resolution forms, corner order, checkerboard index rule, fill/stroke handed to the faces, handle pull; Sphere, Dot3D defaults (apart from the style kwargs above); Cube geometry (face order, flip, shift, z_to_vector incl. the x-axis special case, fill 0.75, stroke 0); Prism; Cone (theta, u range, resolution 32, VectorizedPoints order, unshaded base, `_rotate_to_direction` incl. x == 0); Cylinder (bases, rotation); Line3D (resolution, height, direction, midpoint shift, colour only when given); Arrow3D for lengths above the tip height; Torus; Polyhedron faces / vertices / edge style and z_index; coordinates and face lists of Tetrahedron, Octahedron, Icosahedron, Dodecahedron; `set_fill_by_value` maths; three_d_utils (corner indices, normals, UP fallbacks). Importer treatment of `.faces`-free polyhedra, `colors=` aside, and edge-config of `Graph` layouts given as a dict (not scaled, `graph.py:453`).

## Not compared
- ConvexHull3D against Manim's QuickHull (`utils/qhull.py`): the diagonal along which a coplanar side is split and the vertex order.
- Whether `point_from_proportion(0.5)` of a mapped face equals Manim's length-based `get_midpoint` (used by `set_fill_by_value`).
- Numerical edge of `np.arange` pivots in `set_fill_by_value`, and its Manim error cases.
- Degenerate inputs (zero-length Line3D, Cone height 0 with floats, negative radii): only read.
- Animations on 3D mobjects, the ThreeDCamera pipeline (projection, depth sort, shading), ThreeDAxes / plot_surface.
- The importer's handling of several statements on one line separated by `;` (kept as Python) is general and was not audited here.
