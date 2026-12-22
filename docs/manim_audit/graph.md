# graph: manim/mobject/graph.py

Compared `GenericGraph`, `Graph`, `DiGraph` and the layout helpers of Manim 0.22.1 with `Graph()` in src/core/graphing.cpp:699-800 and the `Graph` / `DiGraph` registry entry (src/model/registry.cpp:1408-1436), and re-ran the importer / `frame` / `info` on small scripts. Of the 8 findings of the first reader, 7 are confirmed and 1 is uncertain (spring details, from memory of networkx); none was refuted. One extra difference was added (duplicate vertex names). Net effect: a Graph is only usable natively as a static picture with default styling and one of four layouts; every Manim example that addresses vertices or edges is kept as Python code.

## Confirmed

### Native graph ignores vertex_config, edge_config, tip_config, labels dict, layout_config, partitions, root_vertex, vertex_type, edge_type, vertex_mobjects (high)
**Manim** graph.py:567-663: `vertex_config` (global or per vertex), `edge_config` (global, per edge, `tip_config`), `labels` as dict, `label_fill_color`, `layout_config`, `partitions`, `root_vertex`, `vertex_type`, `edge_type`, `vertex_mobjects` all change the result; DiGraph tips use `edge.add_tip(**tip_config)` (1778-1792).
**Ours** registry.cpp:1409-1436 only reads vertices, edges, labels (Bool), layout, layout_scale; graphing.cpp always builds `Dot()` / `LabeledDot(name)`, `Line`, 0.35 triangle tip. Everything else lands in `extra_kwargs` with no warning.
**Example**
```python
g = Graph([1, 2, 3], [(1, 2), (2, 3)], layout="circular", vertex_config={2: {"fill_color": RED}}, edge_config={(1, 2): {"stroke_color": RED}})
```
**How it was checked** importer on `vertex_config=..., labels={1: Text("a")}`: JSON has `"labels": false` and `extra_kwargs` holding the rest; builder source read, no use of extra_kwargs.
**Fix** add parameters `vertex_config`, `edge_config`, `labels` (Python dict), `label_fill_color`, `layout_config`, `partitions`, `root_vertex` to the registry entry, extend `GraphConfig`, and apply the per-vertex / per-edge kwargs (reuse the constructors' parameter readers); warn when an unsupported key (`vertex_type`, `edge_type`, `vertex_mobjects`) is dropped.

**Status**: fixed (vertex_config, edge_config with tip_config, labels as a dict of MathTex/Tex/Text, label_fill_color, layout_config, partitions, root_vertex are read; vertex_type / edge_type / vertex_mobjects are reported as ignored)

### Edges do not follow their vertices: update_edges updater not ported (high)
**Manim** graph.py:663 `self.add_updater(self.update_edges)`; Graph.update_edges 1583-1592 (`set_points_by_ends` between centres), DiGraph.update_edges 1794-1811 (pop tip, boundary-to-boundary, re-add tip). Runs every frame the graph is in the scene.
**Ours** graphing.cpp:775-798 builds edges once; `grep update_edges src/` has no hit.
**Example**
```python
g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (1, 3), (1, 4)], layout="circular")
self.add(g)
g[1].move_to([3, 2, 0])
self.wait()
```
**How it was checked** `frame` at t=0.5 of the script: the dot is at the new place (the red dot top right), the edges still end at the old circle position (a.png in the scratch folder).
**Fix** give the graph an updater (`VMobject::updaters` mechanism or a dedicated hook called by `evaluate` per frame) that rebuilds each edge from the current vertex centres (Graph) or boundary points plus tip (DiGraph); this needs name -> vertex / edge mapping kept on the graph (see next two items). Note Manim reads `buff` / `path_arc` from the whole `_edge_config` dict (so they are always 0 / straight on the first frame): keep that quirk.

**Status**: fixed (Graph / DiGraph carry an update_edges updater; a project with a Graph is evaluated frame by frame; the tip of a DiGraph edge is put back)

### g[k] is read as submobject index, not as the vertex named k (high)
**Manim** graph.py:676-699 `__getitem__`: vertex name or edge tuple; `g[0]` for vertices [1..4] raises ValueError.
**Ours** graphing.cpp:767-774: vertices are plain submobjects in order, no name map; generic `object_part` indexing resolves `g[1]` as submobject 1 = vertex 2 (and `g[n]` is the first edge).
**Example**
```python
g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (1, 3), (1, 4)], layout="circular")
g[1].set_color(RED)
```
**How it was checked** `frame` image of the script in a.py: with `g[1].set_color(RED); g[1].move_to([3,2,0])` the vertex that moved is the one at the top (vertex 2), `g[1]` at the right stays white. `object_part` (registry.cpp:1793) has no Graph case.
**Fix** store the vertex names (and edge pairs) on the graph (`attrs` or a side vector) and make `object_part` map a non-integer / name key, or an int key that is a vertex name, to the right submobject; tuple key to the edge. Raise for an unknown key.

**Status**: fixed (Graph.graph_info keeps the names; g[1], g["a"], g[(1, 2)], g.vertices[k], g.edges[(u, v)] go through object_part)

### g[v].animate, g[(u, v)], g.vertices[v], g.edges[(u, v)] and loops over them stay Python code (high)
**Manim** graph.py:620-621, 1573-1581, 676-699 (and the class docstring example `g[1].animate.move_to(...)`, `Wiggle(g[(1, 2)])`).
**Ours** importer refuses `part.animate` for any indexed object, tuple / string keys and the `.vertices` / `.edges` attributes.
**Example**
```python
self.play(g[1].animate.move_to([1, 1, 0]), g[2].animate.move_to([-1, 1, 0]))
self.play(Wiggle(g[(1, 2)]))
```
**How it was checked** importer on c.py: `kept as Python: ... (cannot read g[1].animate.move_to([1, 1, 0]))` and `(cannot read g[(1, 2)] for mobject)`; the play steps take 0 s natively.
**Fix** in python_import.cpp accept `X[key].animate...` (the same as a named object), tuple and string keys in `object_part`, and `g.vertices` / `g.edges` as parts (the parts a `for` unrolls over). Depends on the name map above.

**Status**: fixed (the importer reads g[1].animate..., tuple and string keys, g.vertices / g.edges; a `for` over g.vertices / g.edges / .keys() / .values() / .items() is unrolled with the names, the (u, v) pairs and the mobjects, nested targets such as `for (u, v), e in g.edges.items()` included)

### Seven of ten layouts missing: tree, partite, kamada_kawai, planar, random, spectral, spiral (and layout functions) (high)
**Manim** graph.py:284-480 (`_layouts`, `_determine_graph_layout`), `change_layout` 1260-1264.
**Ours** graphing.cpp:726-765 has circular, shell (single shell), spring, dict; everything else throws.
**Example**
```python
g = Graph([1, 2, 3, 4, 5, 6, 7], [(1, 2), (1, 3), (2, 4), (2, 5), (3, 6), (3, 7)], layout="tree", root_vertex=1)
```
**How it was checked** d.py: `warning: g: Graph: the layout 'tree' is not available in the C++ engine`; nothing is drawn. `shell` with `layout_config={"nlist": ...}` is imported with the nlist in `extra_kwargs` and drawn as one shell.
**Fix** port `_tree_layout` / `_partite_layout` / `_random_layout` (Manim's own code) first, then spiral / spectral / kamada_kawai / planar from networkx; read `nlist` for shell; support tuple `layout_scale`.

**Status**: fixed for tree, partite, random, spiral, spectral, kamada_kawai, planar (and nlist / rotate for shell, seed for spring and random). planar is a line-by-line port of networkx' check_planarity (left-right test) and combinatorial_embedding_to_pos, checked against networkx 3.7 positions for 13 graphs (disconnected, isolated vertices, 2 and 3 vertices, stacked triangulation); a graph that is not planar raises like networkx. spectral and kamada_kawai agree with networkx up to the sign / the optimiser tolerance

### add_vertices, add_edges, remove_*, change_layout (and .animate forms), Graph.from_networkx not available (medium)
**Manim** graph.py:875-1275 (and 1196-1230 for `from_networkx`).
**Ours** none; the statements are kept as Python code (importer output `kept as Python: g.add_edges((1,2))`), so later timing and the picture are lost. `from_networkx` objects do not exist natively.
**Example**
```python
self.play(g.animate.change_layout("circular"))
g.add_edges((5, 1))
```
**How it was checked** importer on c.py (add_edges kept as Python); registry has no such methods.
**Fix** add as methods in `native_methods()` operating on the stored name map; `change_layout` is a move of every vertex to the new layout (needs the layout code above).

**Status**: fixed (add_vertices, add_edges, remove_vertices, remove_edges, change_layout as methods with Manim's arguments, in place; `.animate.change_layout` interpolates, `.animate.add_*` / `remove_*` create / uncreate the parts like Manim's override_animate; Graph.from_networkx is not available: it needs a networkx graph object, which the importer cannot build without running Python)

### Layout dict with non-numeric positions (LEFT, UP + RIGHT) fails (medium)
**Manim** graph.py:453-454: dict is used as is; `move_to(point)`.
**Ours** registry.cpp:1425-1430 `numbers_in(val)` throws for constants.
**Example**
```python
g = Graph([1, 2, 3], [(1, 2), (2, 3)], layout={1: LEFT, 2: ORIGIN, 3: RIGHT})
```
**How it was checked** `info` on b.json: `warning: g: Graph: the position of 1 must be [x, y, z] in plain numbers`.
**Fix** evaluate each value through the expression evaluator (`array_value` / `Lambda`) instead of `numbers_in`.

**Status**: fixed (positions are evaluated as expressions: LEFT, UP + RIGHT)

### DiGraph tips get z_index -1; in Manim only the line has it (low)
**Manim** graph.py:1782-1792: `edge_type(..., z_index=-1)` sets the attribute on the line only; `add_tip` (arc.py:149-176) builds the tip without z_index (0). The camera sorts the family by z_index (camera.py:474, utils/family.py:41), so tips are drawn after the vertices (z 0, earlier in family order ... all z 0 members keep family order: lines are first in the family of the edge, tips later).
**Ours** graphing.cpp:796 `for (auto* m : edge->family()) m->z_index = -1;`.
**Example**
```python
g = DiGraph([1, 2], [(1, 2)], layout={1: [-1, 0, 0], 2: [1, 0, 0]}, labels=True)
```
(visible where a tip overlaps a coloured vertex or a z_index 0 mobject added earlier)
**How it was checked** read both sources; not rendered.
**Fix** set `z_index = -1` on `edge` only, not on the tip child.

**Status**: fixed (only the line has z_index -1)

### Duplicate vertex names are an error (low, added by the second reader)
**Manim** graph.py:582-584 `nx_graph.add_nodes_from(vertices)` deduplicates; `self.vertices` dict also keeps one entry per name (`{v: ... for v in vertices}`), so `Graph([1, 1, 2], ...)` is a graph of two vertices.
**Ours** graphing.cpp:704-706 throws "the vertex 1 is given twice".
**Example**
```python
g = Graph([1, 1, 2], [(1, 2)], layout="circular")
```
**How it was checked** e.py: `warning: g: Graph: the vertex 1 is given twice`.
**Fix** skip repeated names when filling `index`.

**Status**: fixed (a repeated name is the same vertex)

## Uncertain

### Spring layout details differ from networkx (low)
**Manim** uses `nx.spring_layout` (random start unless `layout_config={"seed": n}`, which uses numpy's legacy RandomState; the adjacency of a DiGraph is not symmetric; the stop test is a Frobenius norm / n).
**Ours** graphing.cpp:735-764: fixed `Pcg64(0)`, symmetric attraction for DiGraph, step-length sum as stop test, `max(len, 0.01)` clamp.
What would settle it: networkx's `_fruchterman_reingold` source (not in the unpacked tree). The random start makes an exact match impossible without a seed anyway; with `layout_config` dropped (see the first confirmed item) a seed cannot be passed. Left as low impact.

**Status**: not fixed - networkx's `_fruchterman_reingold` source is not available here and the random start cannot match numpy's anyway.

## Refuted
None.

## Compared and equal
- circular layout (angles, rescale_layout, n = 1 at origin, numeric layout_scale); shell with one shell (first angle pi, scale = radius)
- dict layout of number lists (missing vertex error, extra keys ignored, layout_scale ignored)
- empty graph; edge naming an unknown vertex is an error on both sides
- submobject order (vertices, then edges); line z_index -1
- labels=True: LabeledDot with black MathTex of the name
- Graph edges between centres; DiGraph edges between boundary points, 0.35 filled triangle tip, stroke width 0
- whole-graph animation (shift, scale, Create, Indicate(g[i]) by index)

## Not compared
- networkx source (spring, circular, shell, rescale_layout compared from memory)
- bodies of the missing layouts (nothing on our side)
- DiGraph in 3D (position_tip second rotation), self loops, duplicate edges, Create drawing order of the tip
- `three_d.cpp:204` Graph for polyhedra (3D unit)
- `to_python` export of Graph beyond `extra_kwargs` being written back
- no rendering against real Manim (not installed)
