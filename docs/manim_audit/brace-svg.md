# brace-svg: mobject/svg/brace.py, mobject/svg/svg_mobject.py

The second reader went through the 11 differences the first reader listed against Manim 0.22.1 (brace.py, svg_mobject.py, and svgelements 1.9.6 for what SVGMobject inherits) and against our code (src/core/svg.cpp, geometry.cpp, tex.cpp, registry.cpp). All 11 were confirmed; none was refuted, none left uncertain. Impact of the ArcBrace and file-lookup items stays low; the stroke-width item stays medium. Our side was reproduced with the program for the arc path, `height=None` (importer writes `"height": null`, which the builder reads as 2), and the style / colour / display cases the first reader ran. No extra differences were added.

## Confirmed

### SVG path arc command (A/a) cuts the path off at the first arc (high)
**Manim** (svg_mobject.py:540, `path_obj.approximate_arcs_with_quads()`, then handle_commands): arcs become quadratic Beziers; the whole path is drawn.
**Ours** (geometry.cpp:1199, 1209-1211, `svg_path_points`): `need = 0` for `A`, so `ok = false` and the loop breaks silently; everything after the first arc is lost. Used by svg.cpp:237 and registry.cpp (VMobjectFromSVGPath).
**Example**
```python
# a.svg: <path d="M10 50 L 40 50 A 30 30 0 0 1 70 80 L 90 80 L 90 10 Z" fill="blue"/>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Read both sides; the first reader's render showed nothing but one segment.
**Fix** Add `A`/`a` to `svg_path_points`: port svgelements' `Arc` (endpoint to centre parametrisation, then `approximate_arcs_with_quads` with its segment count) and emit each quad as a cubic like the Q branch.

**Status**: fixed (svg_path_points reads A/a: svgelements' endpoint parameterisation, approximate_arcs_with_quads with error 0.1)

### SVG `<style>` blocks (class / tag / #id selectors) are ignored (high)
**Manim** (svgelements.py:9065-9105, 9342-9358): `<style>` text is parsed; selectors `*`, tag, `#id`, `.class`, `tag.class` apply between attributes and the inline `style`.
**Ours** (svg.cpp:276-278 skips `style`; `style_of` at :203-218 never reads `class`): such shapes stay default black fill, no stroke.
**Example**
```python
# <style>.st0{fill:#FF0000;}</style><rect class="st0" width="20" height="20"/>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Source of both; first reader rendered it. svgelements 9313 / 9342 region read here.
**Fix** In `parse_svg`, collect the text of every `<style>`, parse rules into (selector, declarations), and in `style_of` apply matching rules after the attributes and before `style`.

**Status**: fixed (class, tag, #id, *, tag.class rules apply between the attributes and the inline style)

### SVG colours: only 23 names, `#rgb`, `#rrggbb`, `rgb()`; the rest, and alpha, are lost (high)
**Manim** (svgelements Color.parse, all CSS keywords, rgba, hsl, hsla, 3-8 hex digits; alpha becomes fill / stroke opacity).
**Ours** (svg.cpp:163-193 `svg_color`; opacity only from `*-opacity`): other names, `rgba(`, `hsl(` return false and the inherited colour (black) stays; the alpha of `#rrggbbaa` is dropped; `currentColor` is always black.
**Example**
```python
# <rect fill="darkorange"/> <rect fill="rgba(255,0,255,0.5)"/>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Read svg_color and svgelements 1200-1216, 1219-1526, 1682; first reader rendered both black.
**Fix** Extend `svg_color` with the full CSS keyword table (the repo's colour code may already have one), `rgba` / `hsl` / `hsla` / 4- and 8-digit hex, and return the alpha so `apply_property` multiplies it into the fill / stroke opacity.

**Status**: fixed (all CSS names, rgba, hsl, hsla, 3/4/6/8-digit hex, alpha into the opacities, currentColor with the color property)

### Brace.get_text / get_tex / put_at_tip / get_tip / get_direction missing (high)
**Manim** (brace.py:134-202): `get_text` / `get_tex` make a Tex / MathTex and `next_to` the tip along `round(get_direction())`, buff 0.25; `get_tip` is `points[_tip_point_index]`; `get_direction` is the normalised tip minus centre.
**Ours**: no match in src/; the tip index exists only inside `BraceLabel` (tex.cpp:897-903). The importer keeps `br.get_text(...)` as Python (duration 0 for the play step, nothing shown); `get_tip()` / `get_direction()` warn at evaluation.
**Example**
```python
br = Brace(Square(), DOWN)
t = br.get_text("side")
self.play(GrowFromCenter(br), Write(t))
```
**How it was checked** Grep of src/, importer run by the first reader, brace.py read here.
**Fix** Store the tip index on the Brace VMobject (an `attrs` entry), add `get_tip` / `get_direction` to `live_value` and `get_text` / `get_tex` / `put_at_tip` as mobject-made-by-method entries (`mobject_method`) in registry.cpp.

**Status**: fixed (get_text / get_tex are mobject-made-by-method entries, put_at_tip is a method, get_tip / get_direction are live values from the brace's tip_index attribute)

### BraceLabel / BraceText: style kwargs reach brace and label (medium)
**Manim** (brace.py:240-256): `super().__init__(**kwargs)` styles only the empty BraceLabel; brace and label are built with their own defaults (kwargs reach the label only when `text` is a list).
**Ours** (registry.cpp:403-414): neither is in `containers`, so `style_family` is true and `apply_common` colours the whole family.
**Example**
```python
sq = Square()
self.add(sq, BraceLabel(sq, "w", UP, color=RED))
```
**How it was checked** Read both; `containers` set lacks the two names.
**Fix** Add `"BraceLabel"` and `"BraceText"` to the `containers` set.

**Status**: fixed (BraceLabel and BraceText are containers)

### BraceLabel ignores brace_config and a list `text` (medium)
**Manim** (brace.py:244-253): `Brace(obj, direction, buff, **brace_config)`; `text` list / tuple goes to `label_constructor(*text, ...)`.
**Ours** (tex.cpp:895-899 fixed sharpness 2, one string; registry.cpp:888-902 has no `brace_config`).
**Example**
```python
self.add(sq, BraceLabel(sq, "w", UP, brace_config={"sharpness": 0.5}))
```
**How it was checked** Read both.
**Fix** Add a `brace_config` Python parameter, read `sharpness` (and style keys) from it, and let `text` be a string list.

**Status**: fixed (brace_config sharpness / color / stroke_width / fill_opacity ...; text may be a list of strings for MathTex and Tex)

### BraceLabel attributes and methods missing (medium)
**Manim** (brace.py:246-282): `.brace`, `.label`, `creation_anim`, `shift_brace`, `change_label`, `change_brace_label`.
**Ours**: `object_part` (registry.cpp:1825-1837) knows only the axes, `target`, `display_frame`; the others are kept as Python or warn "targets a Python-only or missing object". `bl[0]` / `bl[1]` work.
**Example**
```python
bl = BraceLabel(Square(), "w", UP)
self.play(FadeIn(bl.brace), Write(bl.label))
```
**How it was checked** Read both; importer output from the first reader.
**Fix** In `object_part` map `.brace` -> `[0]` and `.label` -> `[1]` for BraceLabel / BraceText; add `creation_anim` as an `AnimationGroup(GrowFromCenter(brace), FadeIn(label))` entry.

**Status**: fixed (.brace / .label parts, creation_anim(label_anim, brace_anim), shift_brace, change_label, change_brace_label; shift_brace keeps Manim's quirk that the new brace is not added to the family)

### SVG stroke widths are not scaled by the element's transform (medium)
**Manim** (svgelements.py:3633-3651 `implicit_stroke_width`, reified on parse): stroke width times sqrt(|det(transform)|), non-scaling-stroke excepted.
**Ours** (svg.cpp:200, 299, 307): the transform moves the points only.
**Example**
```python
# <g transform="scale(10)"><path d="M1 3 L 4 3" stroke="white" stroke-width="0.3"/></g>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Read `implicit_stroke_width` here and our walker; first reader rendered a hairline.
**Fix** In `Walker::walk`, multiply `m->stroke_width` by `sqrt(abs(a*d - b*c))` of the accumulated `Affine` unless `vector-effect` is `non-scaling-stroke`.

**Status**: fixed (stroke width times sqrt(|det|) of the transform, unless vector-effect is non-scaling-stroke)

### display:none elements are drawn (medium)
**Manim** (svgelements.py:9040-9045, 9138-9143, 9313): attribute or style `display:none` drops the element and its children.
**Ours** (svg.cpp:195-201, 275-315): `display` is not read; they are drawn and enter the bounding box.
**Example**
```python
# <g style="display:none"><rect fill="yellow" .../></g><rect fill="red" .../>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Read svgelements lines above and svg.cpp.
**Fix** In `walk`, return early when the node's `display` attribute or style property is `none`.

**Status**: fixed

### SVGMobject(height=None) is scaled to 2 (medium)
**Manim** (svg_mobject.py:493-501): `None` means no scaling.
**Ours** (registry.cpp:1537-1542): `p.f("height", 2)` turns null into 2; the importer stores `"height": null`, and the Python export drops it (reproduced: s.json has `"height": null`).
**Example**
```python
s = SVGMobject("a.svg", height=None).scale(0.05)
```
**How it was checked** Importer run, registry code.
**Fix** Distinguish null from unset: make the JSON value null mean "no scaling" for `height` (or store `height: 0`) and keep it in the Python export as `height=None`.

**Status**: fixed (an explicit `height=None` is stored as 0 and exported as `height=None`; null stays Manim's default 2)

### ArcBrace uses the arc's current geometry (low)
**Manim** (brace.py:448-465): uses the constructor's `start_angle`, `angle`, `radius`, and only `get_arc_center()` from the points; `ArcBrace()` defaults to `Arc(-1, 2, 1)`.
**Ours** (geometry.cpp:1362-1387 with `arc_parameters`; registry.cpp returns nullptr with no arc).
**Example**
```python
arc = Arc(radius=2, angle=PI/2).rotate(PI/2, about_point=ORIGIN)
self.add(arc, ArcBrace(arc))
```
**How it was checked** Read both; first reader rendered it.
**Fix** Keep `start_angle` / `angle` / `radius` in `attrs` at Arc construction and read those; build the default Arc when `arc` is empty.

**Status**: fixed (Arc stores arc_start_angle / arc_angle / arc_radius in attrs, ArcBrace reads them and only takes the centre from the points; an empty `arc` builds Arc(1, -1, 2))

### SVGMobject file lookup: no `.svg` extension / assets_dir (low)
**Manim** (images.py:35-40, file_ops.py:69-83): tries name, then assets_dir/name, then with `.svg`.
**Ours** (svg.cpp:335-337): only the name as given.
**Example**
```python
self.add(SVGMobject("logo"))
```
**How it was checked** Read both.
**Fix** In `SVGMobject`, retry with `.svg` appended.

**Status**: fixed (the name with ".svg" is tried when the name does not open; assets_dir is not)

### SVG edge cases: mask / symbol / marker content, degenerate shapes (low)
**Manim** (svgelements.py:9280-9283, 7070, 6857): unknown tags do not change the context, so shapes inside `<mask>`, `<symbol>`, `<marker>` are drawn; zero width / height rects and zero-radius ellipses are dropped. (The `fill="none"` colour part of the claim was not re-verified and is not part of this verdict.)
**Ours** (svg.cpp:276-278 skips those tags; zero-size shapes are kept).
**Example**
```python
# <mask><rect width="50" height="50" fill="white"/></mask><circle .../>
self.add(SVGMobject("a.svg"))
```
**How it was checked** Read svgelements and svg.cpp; not rendered (medium confidence).
**Fix** Drop `mask`, `symbol` (unless used by `<use>`), `marker` from the skipped list and skip degenerate rect / ellipse in `shape`.

**Status**: fixed (zero width / height rects and zero-radius circles / ellipses are dropped; mask / symbol / marker are still skipped because svgelements is not in the Manim source tree and its behaviour there could not be verified, and the SVG spec does not render them directly)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Brace outline, width, tip index, rotation; BraceBetweenPoints; BraceLabel / BraceText placement; ArcBrace for an untransformed arc; SVGMobject style defaults, transforms, rect / circle / line / polygon / use conversion, centring and scaling order; VMobjectFromSVGPath for M L H V C S Q T Z.

## Not compared
Percentage and em/ex lengths, preserveAspectRatio and nested svg viewBox, `<use>` of a symbol with its own viewBox, clip paths, gradients, rx/ry clamping, exact quad count of svgelements' arc approximation, `id_to_vgroup_dict`, OpenGL-only options, Brace on 3D or empty mobjects, put_at_tip(use_next_to=False) arithmetic, relative path resolution, GUI handling.
