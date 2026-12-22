# color-constants: utils/color/core.py, manim_colors.py, constants.py, X11/XKCD/SVGNAMES/DVIPSNAMES/BS381/AS2700

The colour core, the 89 base colours, `constants.py` and the six palette modules were compared with src/core/color.cpp, src/core/math.h, src/core/expr.cpp and the importer in src/model/python_import.cpp. The first reader listed 8 differences. 8 are confirmed (2 high, 3 medium, 3 low), 0 uncertain, 0 refuted. Impact corrections: finding 1 and 2 stay high; the 3-digit-vs-4-digit hex and unknown-name items stay low. No extra differences were added. The importer was run read-only on a test script (temporary files in the scratchpad audit/color-constants-verify directory).

## Confirmed

### Lowercase colour strings (color="red", set_color("blue")) are not read by the importer (high)
**Manim** (utils/color/core.py:178-188, 425-454): any string without a hex prefix goes to `_internal_from_string`, which looks up `name.upper()` in `_all_color_dict`.
**Ours** (src/model/python_import.cpp:493-501 `color_value`): compares `name == s` against the upper-case table, no case folding. `lookup_named_color` in src/core/color.cpp:118 does upper-case, but the importer never calls it.
**Example**
```python
a = Square(color="red"); self.add(a)
self.play(a.animate.set_color("blue"))
```
**How it was checked**: ran `manimcpp import`: `a` has `"color": null`, and the play step prints `kept as Python ... (cannot read "blue" for color)`; `info` then shows the play step as a duration-0 `code` step.
**Fix**: in `color_value`, for `Value::Str` fall back to `lookup_named_color` (upper-casing); keep the Ident path as is.

**Status**: fixed (strings are looked up as name.upper(); "0x" prefix accepted)

### Colour expressions other than a name, '#hex' or interpolate_color/color_gradient()[k] are not evaluated (high)
**Manim** (core.py:163-224 constructor accepts int, hex, 3/4-tuples; 605-745 `invert/interpolate/darker/lighter/contrasting`; 795-903 `from_*`; 1225-1481 `rgb_to_color`, `invert_color`, `average_color`, ...): all give a ManimColor usable as a colour.
**Ours** (python_import.cpp:699-737 `color_expression`; line 497 returns "" for `ManimColor.`): only the forms named above are read; nothing in src/core/expr.cpp handles colours.
**Example**
```python
sq.set_fill(BLUE_E.darker(0.3), opacity=1)
self.play(sq.animate.set_color(ManimColor("#336699")))
Square(color=(1.0, 0, 0)); Square(color=0xFF8800); Square(color=average_color(RED, BLUE))
```
**How it was checked**: import of `Square(color=BLUE_E.darker(0.3))` leaves `color: null`; `a.animate.set_fill(BLUE_E.darker(0.3), 0.5)` prints `kept as Python ... (cannot read BLUE_E.darker(0.3) for color)`. The remaining forms follow from the same code path (`color_value` only matches names/hex).
**Fix**: extend `color_expression` into a small recursive colour evaluator: `X.darker(k)`, `.lighter(k)` (Manim: interpolate to black / white by `blend`, default 0.2), `.interpolate(other, a)`, `.invert()`, `ManimColor(str|int|tuple)`, `ManimColor.from_rgb/from_hex`, `rgb_to_color`, `average_color`, tuple/int literals; return a Color rather than a hex string to avoid 8-bit rounding.

**Status**: fixed (`.darker()`, `.lighter()`, `.interpolate()`, `.invert()`, `.contrasting()`, ManimColor(str / int / tuple), ManimColor.from_rgb / from_rgba / from_hex, rgb_to_color, average_color, invert_color, tuples, 0xRRGGBB, and variables holding them; colours are folded to #RRGGBB, alpha is not carried)

### Namespaced palettes XKCD, X11, SVGNAMES, DVIPSNAMES, BS381, AS2700 are missing (medium)
**Manim** (utils/color/*.py, about 2140 colours; exported by utils/color/__init__.py): `color=XKCD.AQUA`, `X11.ALICEBLUE`, ... and `from manim.utils.color.XKCD import AVOCADO`.
**Ours**: src/core/color.cpp `table()` holds only the 89 manim_colors.py names; no grep hit for XKCD/X11/SVGNAMES/DVIPS anywhere in src.
**Example**
```python
Square(color=XKCD.AQUA); self.play(c.animate.set_color(X11.ALICEBLUE))
```
**How it was checked**: grep over src (0 hits); import of `Square(color=XKCD.AQUA)` gives `color: null`.
**Fix**: generate the tables (hex values from the six modules) into src/core/color.cpp as namespaced entries (`XKCD.AQUA`), resolve `NS.NAME` in `color_value`; names also bare after `from ... import`.

**Status**: fixed (`src/core/color_palettes.cpp`, 2138 colours generated from Manim's utils/color modules; `XKCD.AQUA`, `from manim.utils.color.XKCD import AVOCADO`, `import *` and module aliases)

### DEFAULT_* constants unknown to the importer (medium)
**Manim** (constants.py:161-185): DEFAULT_DOT_RADIUS 0.08, DEFAULT_SMALL_DOT_RADIUS 0.04, DEFAULT_DASH_LENGTH 0.05, DEFAULT_ARROW_TIP_LENGTH 0.35, DEFAULT_MOBJECT_TO_EDGE_BUFFER 0.5, DEFAULT_MOBJECT_TO_MOBJECT_BUFFER 0.25, DEFAULT_WAIT_TIME 1.0, DEFAULT_POINTWISE_FUNCTION_RUN_TIME 3.0, SCALE_FACTOR_PER_FONT_POINT 1/960, DEFAULT_POINT_DENSITY_*, START_X/Y.
**Ours** (python_import.cpp:462-465): `nums` has PI, TAU, DEGREES, four BUFFs, DEFAULT_STROKE_WIDTH, DEFAULT_FONT_SIZE only; others become `Value::Ident`.
**Example**
```python
a = Dot(radius=DEFAULT_DOT_RADIUS * 3)
self.wait(DEFAULT_WAIT_TIME)
```
**How it was checked**: import prints `kept as Python: self.wait(DEFAULT_WAIT_TIME)`; the Dot radius parameter goes to extra kwargs (not set).
**Fix**: add the missing names to the `nums` map in `Expr::named` (and DEFAULT_MOBJECT_TO_EDGE_BUFFER etc. with Manim's values above).

**Status**: fixed (DEFAULT_* constants added to the importer)

### Lambda evaluator lacks buffer / DEFAULT_* constants and axis vectors (medium)
**Manim** (constants.py:143-145, 161-185): names are in the script namespace.
**Ours** (src/core/expr.cpp:312-317): `nums`/`vecs` lack SMALL_BUFF.., DEFAULT_*, X_AXIS/Y_AXIS/Z_AXIS; falls to `fail("unknown name ...")`.
**Example**
```python
ParametricFunction(lambda t: np.array([t, np.sin(t), 0]) + SMALL_BUFF * UP, t_range=[0, 3])
```
**How it was checked**: read both sources (the lookup falls straight to `fail`; no other lookup in between).
**Fix**: add the constants to the two maps in expr.cpp (X_AXIS=RIGHT, Y_AXIS=UP, Z_AXIS=OUT).

**Status**: fixed (buffers, DEFAULT_* and X_AXIS / Y_AXIS / Z_AXIS added to the Lambda evaluator)

### cap_style / joint_type ignored (medium)
**Manim** (constants.py:278-349; camera/camera.py:44-57, 855-856): `ctx.set_line_join/cap` from the mobject's `joint_type` / `cap_style` (ROUND, BEVEL, SQUARE differ visibly). AUTO maps to MITER / BUTT, which is what we draw.
**Ours** (src/core/renderer.cpp:340-341): fixed MITER / BUTT; the string appears nowhere else in src (grep: only renderer.cpp mentions the words, in a comment).
**Example**
```python
Line(LEFT, RIGHT, stroke_width=30, cap_style=CapStyleType.ROUND)
Polygon(UP, DOWN, RIGHT, stroke_width=20, joint_type=LineJointType.ROUND)
```
**How it was checked**: grep of src for `cap_style|joint_type|set_cap_style` (1 file, the comment); read camera.py maps.
**Fix**: add `cap_style` and `joint_type` fields to VMobject (copied by copy/become/interpolate like Manim, where they are plain attributes), parameters in registry.cpp, `set_cap_style` / `set_joint_type` methods, and use them in the renderer per submobject; plus the constant enum names in the importer.

**Status**: fixed (VMobject `cap_style` / `joint_type` fields drawn by the renderer, the keywords and `set_cap_style`; checked with Line(cap_style=ROUND) and Polygon(joint_type=ROUND))

### Unknown colour names silently white; 4-digit '#RGBA' and '0x' hex not parsed like Manim (low)
**Manim** (core.py:105, 292-334, 450-454): `re_hex` accepts `#` or `0x` prefix and 3-8 digits; 3 and 4 digit forms are doubled; 6 or 8 digits read; otherwise ValueError; an unknown name raises ValueError.
**Ours** (src/core/color.cpp:125-135, 144-150): only the 3-digit form is doubled (a 4-digit string is read as two bytes), no `0x` prefix, unknown names give white.
**Example**
```python
Square(fill_color="#F00A", fill_opacity=1)   # Manim: (255,0,0, alpha 0xAA); ours F0,0A,FF,FF
```
**How it was checked**: read both; the shorthand branch `h.size() == 3` is the only one that doubles. The importer test showed `#F00A` is passed through unchanged (`color_value` returns `s`).
**Fix**: in `Color::from_hex` double 3 and 4 digit strings and strip `0x`; have `parse_color` warn on unknown names.

**Status**: fixed (4 digit and `0x` hex as before; `parse_color` raises "Invalid color" for an unknown name, shown as an evaluation warning, as Manim raises ValueError)

### to_hex rounds, Manim truncates; interpolated colours folded to 8 bits (low)
**Manim** (core.py:546-568): `int(value * 255)` truncates; interpolate keeps floats.
**Ours** (src/core/color.cpp:137-142 uses `lround`; python_import.cpp:724, 735 fold into `#RRGGBB` with alpha 1).
**Example**
```python
Dot(color=interpolate_color(RED, BLUE, 0.5))
```
**How it was checked**: read both sides; effect at most 1/255 per channel in the picture, and a printed hex differs by one step when the channel value is not an integer.
**Fix**: truncate in `Color::to_hex` (needed for `Text`/`str(color)` output matching), and keep floats from the importer (see the colour evaluator above).

**Status**: fixed (`Color::to_hex` truncates like `int(value * 255)`; `to_hex_nearest` is used where the importer folds a computed colour into `#RRGGBB` and for the colour picker; floats are still folded to 8 bits by the importer)

## Uncertain
None.

## Refuted
None.

## Compared and equal
- All 89 colour values and names in manim_colors.py (incl. PURE_*, GRAY/GREY aliases, LOGO_*, DARKER_*, LIGHTER_*) against color.cpp `table()`.
- `color_gradient` (core.py:1384-1422) against graphing.cpp; `interpolate_color` and `color_gradient(...)[k]` folding in the importer.
- 3-digit and 6/8-digit `#` hex parsing, 8-digit alpha.
- Direction constants, X_AXIS/Y_AXIS/Z_AXIS and PI/TAU/DEGREES, the four BUFFs, DEFAULT_STROKE_WIDTH and DEFAULT_FONT_SIZE in the importer.
- AUTO cap/join mapping (BUTT / MITER) equals what the renderer draws.

## Not compared
- Hex values of the six namespaced palettes (not implemented).
- HSV/HSL/RGBA numerics and ManimColor operator arithmetic, random_color / RandomColorGenerator.
- `get_shaded_rgb` against the 3D renderer; QUALITIES / quality constants, RESAMPLING_ALGORITHMS.
- Font weight constants other than BOLD, LIGHT, THIN, HEAVY, SEMIBOLD; colours inside Tex/Code/SVG parsers; the editor's colour picker.
