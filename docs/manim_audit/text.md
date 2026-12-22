# text: mobject/text/text_mobject.py (Text, Paragraph, MarkupText, register_font)

Compared `Text`, `Paragraph` and `MarkupText` of Manim 0.22.1 with `src/core/geometry.cpp`, `src/core/tex.cpp` (Paragraph) and the registrations in `src/model/registry.cpp`. The second reader re-read the Manim parameters and our registry, and ran `manimcpp import` and `info` on a script that used the arguments in question. Of the 14 findings, 11 are confirmed, 2 are uncertain and 1 (register_font, the export order part) is partly unverified and listed as uncertain. Nothing was refuted outright; two claims were narrowed (see below). Pixel comparison against Manim was not possible (Manim is not installed).

## Confirmed

### Text: t2c / t2f / t2g / t2s / t2w and gradient are silently ignored (high)
**Manim** text_mobject.py:459-464, 499-524, 730-833: per-range colour, font, slant, weight and gradients.
**Ours** registry.cpp:487-492 registers only text, font_size, font, weight, slant; the builder calls `Text(...)` with those; the rest lands in `extra_kwargs` (python_import.cpp:896-905) with no warning.
**Example**
```python
a = Text("Hello world", t2c={"world": RED})
b = Text("Hello world", gradient=(BLUE, GREEN))
```
**How it was checked** `manimcpp import` gave `"extra_kwargs": "t2c={\"world\": RED}, ..."` and no note; the registry has no such parameter; Manim source read.
**Fix** Register `t2c/t2f/t2g/t2s/t2w/gradient` (PK::Python), split the layout into settings in `build_text` (geometry.cpp) as `_text2settings` does, colour glyph ranges by index.
**Status**: fixed (t2c/t2f/t2g/t2s/t2w/gradient registered on Text, per-character colours and Pango attributes in build_text; text2color etc. long names renamed by the importer)

### Text(disable_ligatures=True) ignored: whitespace is not a submobject (high)
**Manim** 553-556, 642-670 `_gen_chars` (a zero-radius Dot for each whitespace character); Paragraph 161, 198-216.
**Ours** no parameter (registry.cpp:487-492); geometry.cpp adds only glyphs with outlines; Paragraph counts non-space characters only (tex.cpp:468-478).
**Example**
```python
c = Text("Hello world", disable_ligatures=True)
c[6:].set_color(YELLOW)
```
**How it was checked** Importer output shows the argument in `extra_kwargs`; code read on both sides.
**Fix** Add the `disable_ligatures` bool; when set, insert invisible Dots at whitespace and set Pango attribute `allow_breaks`/font feature `liga=0,clig=0`; make Paragraph count spaces and the newline.
**Status**: fixed (ligatures off, one submobject per character with invisible Dots for whitespace, like _gen_chars; Paragraph(disable_ligatures=True) counts the spaces and the newline)

### Text / Paragraph line_spacing is ignored (high)
**Manim** 455, 532-537, 835-840; Paragraph 155, 165. Spacing is `font_size * (1 + line_spacing)`, `-1` means 0.3.
**Ours** Text and Paragraph registrations omit `line_spacing`, although `Text(...)` (geometry.cpp:453, 507) and `Paragraph(...)` (tex.cpp:459) accept it. geometry.cpp:507 also treats every negative value as default, Manim only -1.
**Example**
```python
e = Text("line one\nline two", line_spacing=2)
p = Paragraph("first", "second", line_spacing=1.5)
```
**How it was checked** Registry read (no `line_spacing` entry for Text or Paragraph); the importer sends it to `extra_kwargs`.
**Fix** Register `Pf("line_spacing", -1.0, -1, 3)` on both and pass it; change `line_spacing < 0` to `line_spacing == -1`.
**Status**: fixed (registered on Text and Paragraph, only -1 means the default)

### Text(height=, width=, should_center=) ignored (medium)
**Manim** 468-470, 542-552, 616-617: sizes the SVG to height/width and skips the 0.05 scaling.
**Ours** not registered (registry.cpp:487-505), goes to `extra_kwargs`.
**Example** `f = Text("Wide", width=6)`
**How it was checked** Registry and importer read; first reader rendered it.
**Fix** Register `height`, `width`, `should_center` for Text and MarkupText; in `build_text` scale to it instead of 0.05.
**Status**: fixed (height / width / should_center registered on Text and MarkupText; place_text in geometry.cpp does SVGMobject.move_into_position: centre or keep the SVG position, then height, then width; without them the 0.05 scale stays)

### text.font_size = x does not scale the text (medium)
**Manim** 623-640, 1346-1363.
**Ours** the importer turns the assignment into `t.set(font_size=96)` and prints "set has no parameter 'font_size'" (reproduced in this audit); the registry `set` keeps it as an attribute.
**Example**
```python
t = Text("Hello")
t.font_size = 96
```
**Fix** Handle `font_size` in the native `set` method for Text / MarkupText / Paragraph: scale about the centre by `new / current` where current = height / initial_height / 0.05 * 2.4 * font_size / 48 (store `initial_height` in `attrs`).
**Status**: fixed for Text and MarkupText (`set(font_size=...)` scales by new / current, current = height / initial_height * font_size, initial_height kept in attrs; `.font_size` can be read back). Paragraph is a VGroup in Manim and has no font_size setter, so nothing to do there

### Tabs: Pango tab stops instead of tab_width spaces (medium)
**Manim** 465, 528-531: `text.replace("\t", " " * tab_width)`.
**Ours** geometry.cpp:494-499 passes the tab to Pango; `tab_width` not registered.
**Example** `d = Text("a\tb|a    b")`
**How it was checked** Code read on both sides; first reader compared the picture.
**Fix** Register `tab_width` (default 4) and replace tabs before `pango_layout_set_text`, in Text (and, as Manim does for `Text` only, not in MarkupText... Manim's MarkupText does the same at 1231; apply to both).
**Status**: fixed (tab_width registered on Text, tabs replaced by spaces; MarkupText not changed)

### .chars of Text / Paragraph / MarkupText, lines_text, remove_invisible_chars not understood (medium)
**Manim** 90-111, 165-167, 556, 1265.
**Ours** nothing in src/ handles `chars`; reproduced: `kept as Python: p.chars[1].set_color(RED)`.
**Example**
```python
p = Paragraph("this is a", "paragraph")
p.chars[1].set_color(RED)
```
**Fix** In `object_part` (registry.cpp) treat `.chars` as the object itself (`x.chars[i]` == `x[i]`); add `remove_invisible_chars` as identity for objects without placeholder dots (and a filter once disable_ligatures exists).
**Status**: fixed for `.chars` (object_part and the importer treat `x.chars[i]` as `x[i]`, for Text, MarkupText and Paragraph). `remove_invisible_chars(x)` is a module function, not a method, and is still kept as Python

### Weights ULTRALIGHT, SEMILIGHT, BOOK, MEDIUM, ULTRABOLD, ULTRAHEAVY drawn as NORMAL (low)
**Manim** constants.py:98-109. **Ours** geometry.cpp:433-439 and the enum at registry.cpp:489 list only six names.
**Example** `Text("Medium", weight=MEDIUM, font="Segoe UI")`
**Fix** Add the six cases (`PANGO_WEIGHT_ULTRALIGHT`, `SEMILIGHT`, `BOOK`, `MEDIUM`, `ULTRABOLD`, `ULTRAHEAVY`) and extend the enums (Text, MarkupText, Paragraph).
**Status**: fixed (six weights added for Text, MarkupText and Paragraph)

### MarkupText <gradient offset="a,b"> ignored (low)
**Manim** 1441-1473, 1332-1339. **Ours** `GradientTag` has no offsets (geometry.cpp:615, 624-643, 770-774).
**Example** `MarkupText('<gradient from="RED" to="YELLOW" offset="3">defeated</gradient>')`
**Fix** Parse `offset="s[,e]"` in `extract_gradients`, use `[start - s, end - s - e)` when colouring.
**Status**: fixed (offset="a,b" on <gradient> and <color>, applied as Manim's slice start - a : end - a - b)

### Paragraph loses a trailing empty line (low)
**Manim** 164-167 uses `split("\n")`, which keeps the last empty piece. **Ours** tex.cpp:466-468 uses `std::getline`.
**Example** `p = Paragraph("ab", "", "cd", ""); p[-2].set_color(RED)`
**Fix** Split manually on `'\n'` so a trailing empty line yields an empty VGroup.
**Status**: fixed (lines are split on every "\n"; Paragraph also takes disable_ligatures and then counts spaces and the newline like _gen_chars)

### text2color / text2font / ... long names reported as unknown parameters (low)
**Manim** 509-514. **Ours** reproduced: `line 7: Text has no parameter 'text2color'.`
**Fix** Accept the long names as aliases of `t2c/t2f/t2g/t2s/t2w` in the importer, once those exist.
**Status**: fixed for Text (importer renames the long names)

### MarkupText: deprecated <color col=...> raises; disable_ligatures ignored (low)
**Manim** 1233-1237, 1326-1331, 1482-1517. **Ours** reproduced: warning `MarkupText: Unknown tag 'color' on line 1 char 57`, nothing drawn (geometry.cpp:651-661 extracts only `<gradient>`).
**Fix** Handle `<color col= offset=>` like the gradient with one colour in `extract_gradients`; add `disable_ligatures`.
**Status**: fixed (<color col= offset=> handled before the gradients; disable_ligatures registered on MarkupText)

## Uncertain

### MarkupText: double / error underline, overline, underline_color, background (low)
The code (geometry.cpp:728-737, 750-761) does read only foreground, underline != NONE and strikethrough, so the unsupported attributes are plainly not drawn. Not reproduced pixel-wise and the exact Pango drawing order (extra paths and their count) lives in manimpango, which was not available. Settle by rendering with Manim's UnderlineExample.
**Status**: not fixed - needs manimpango's exact drawing of these attributes (not available here and Manim cannot be run); only single underline and strikethrough are drawn

### Text glyph outlines lack Manim's extra closing curve per contour (low)
Manim's loop at 558-614 appends `add_line_to(curve_start)` unconditionally at the end of each glyph part, and ours (geometry.cpp:556-560) only closes open contours. Whether the SVG import (svg_mobject.py Close handling) has already produced a closing curve that makes the result identical was not traced end to end; settle by comparing `len(points)` of `Text("l")` in Manim 0.22.1 with ours.
**Status**: fixed (not settled by rendering, but the source is clear: svg_mobject adds no line for an already closed contour, then the Text loop adds add_line_to(curve_start) at every contour end, so Manim has a zero-length curve per contour; manim_close_glyph in geometry.cpp does the same for Text and MarkupText)

### `with register_font(...)` block kept as Python (low)
Not implemented (confirmed by grep: no `register_font` in src/). The claim about the export writing the kept `self.add(...)` before later definitions was not reproduced here. Settle by running `manimcpp import` and `python` on the example.
**Status**: not fixed - Manim temporarily adds a font file to Pango's search path; the native engine has no per-scene font registry, so the block stays Python code

## Refuted
None.

## Compared and equal
Text layout size font_size / 4.8 and scale 0.05; default 1.3 line distance; empty lines; default fill and stroke; `color=`; one submobject per glyph cluster; centring; slants; the six handled weights; font names; slicing by rendered glyphs. Paragraph: line joining, per-line groups, alignment, move_to(ORIGIN), `par[i][a:b]`. MarkupText: foreground span, size, wrap width, justify, global gradient, `<gradient>` indices, `<sub>/<sup>`, single underline and strikethrough, error reporting.

## Not compared
Pixel comparison with Manim; glyph positions and kerning; manimpango internals; RTL and mixed-direction text; fallback fonts with other heights; `Text("")` and whitespace-only text; the private Paragraph alignment setters; stroke colour of t2c text; rare span attributes (fgalpha...); SVG cache and hashing; classes built on Text (Code, Table, BraceLabel).
