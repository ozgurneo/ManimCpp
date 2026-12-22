# tex-code: mobject/text/tex_mobject.py, code_mobject.py, typst_mobject.py, utils/tex.py, tex_templates.py, tex_file_writing.py

The second reader re-opened Manim 0.22.1's tex_mobject.py / typst_mobject.py / tex_file_writing.py and our src/core/tex.cpp, src/model/registry.cpp and src/model/python_import.cpp for each of the 14 differences listed by the first reader, and reproduced our side with `manimcpp import` / `frame` / `info` / `python` (scripts and pictures in the audit temp folder `tex-code-verify/`). Result: 14 confirmed, 0 uncertain, 0 refuted. Impact was corrected for two items (Typst stroke refresh and `tex.font_size` stay medium / low-medium, see below). No new difference was added. The two Typst items were not rendered (no typst package); they rest on source reading on both sides.

## Confirmed

### set_color_by_tex matches by substring on top-level parts; Manim matches exactly, also isolated substrings (high)
**Manim** tex_mobject.py:549-555: loops over `matched_strings_and_ids` (every tex string and every isolated / colour-map substring) and colours `id_to_vgroup_dict[id]` only when `tex_str == tex`. Same loop in `get_part_by_tex` (543-547) and `set_color_by_tex_to_color_map` (585-592).
**Ours** registry.cpp:2546-2549: `part->tex_string.find(tex) != npos` over `t.submobjects` only, so the whole part is coloured when it merely contains the text; the glyph-group ids found in tex.cpp:197-254 (`matched`) are thrown away after `build`, so an isolated substring cannot be addressed.
**Example**
```python
b = MathTex("x^2 + y^2 = z^2"); b.set_color_by_tex("x", YELLOW)   # Manim: stays white; ours: all yellow
c = MathTex("x^2 + y^2 = z^2", substrings_to_isolate=["x"]); c.set_color_by_tex("x", YELLOW)  # Manim: only x
```
**How it was checked** Read both; rendered c.png: the whole formula is yellow.
**Fix** In tex.cpp `build`, keep the `matched` list (string -> list of glyph pointers, or a `MathTexPart`-like node per match) on the result (e.g. `VMobject::tex_matches`), and make `set_color_by_tex` compare `==` against it. Part strings must be exact (note BulletedList parts end in `\\`).
**Status**: fixed (tex_matches keeps the glyphs of every string and isolated substring; exact comparison; also set_opacity_by_tex and set_color_by_tex_to_color_map)

### color= overrides tex_to_color_map and colours Title underline and BulletedList dots (high)
**Manim** tex_mobject.py:306-330, 213-224: `color` is the colour of glyphs LaTeX left black (SingleStringMathTex.init_colors); `set_color_by_tex_to_color_map` runs afterwards and wins. Title's underline (755-761, `Line()`) and BulletedList's dots (695-698) are created after the constructor, so they stay white.
**Ours** registry.cpp:228-229 `apply_common` calls `m.set_color(color)` on the whole family after the builder (registry.cpp:417-420; only Code/SVGMobject/... are in `no_color`), after tex.cpp:249-252 applied the map.
**Example**
```python
a = MathTex("x^2 + y^2", "=", "z^2", color=RED, tex_to_color_map={"=": BLUE})   # '=' must be blue
e = Title("Hello", color=GREEN)            # underline white
f = BulletedList("one", "two", color=GREEN)   # dots white
```
**How it was checked** Rendered c.png: formula all red, underline green, dots green.
**Fix** Pass `color` into `MathTex/Tex/Title/BulletedList` builders (recolour only black glyphs in `build`, before the map) and add the four names to `no_color` in registry.cpp:~416; for Title/BulletedList add the underline / dots after colouring. Same idea for Typst (below).
**Status**: fixed (color is passed into MathTex/Tex/Title/BulletedList and only recolours black glyphs; MathTex, Tex, Title and BulletedList no longer get set_color on the family; Typst not changed)

### tex_template is ignored; TexTemplate objects are Python-code steps (high)
**Manim** tex_mobject.py:76-85, 287; utils/tex.py TexTemplate; tex_templates.py library; tex_file_writing.py:118-166: the template's documentclass, preamble, compiler and output format are used.
**Ours** tex.cpp:64-77 `tex_source` has a fixed preamble and `latex` + dvi; no `tex_template` parameter (registry.cpp:808-813), the kwarg lands in extra_kwargs. Importer: `kept as Python: tpl = TexTemplate(); ... (TexTemplate is not a Manim mobject class)`.
**Example**
```python
tpl = TexTemplate(); tpl.add_to_preamble(r"\usepackage{mathrsfs}")
a = MathTex(r"\mathscr{L}", tex_template=tpl)
b = Tex("你好", tex_template=TexTemplateLibrary.ctex)
```
**How it was checked** Importer run (b.py): TexTemplate line kept as Python; reading registry/tex.cpp for the rest. Not rendered with a template (not possible).
**Fix** Model a template as a project-level value (preamble, documentclass, compiler, output format; plus the TexTemplateLibrary / TexFontTemplates presets), add a `tex_template` parameter to MathTex/Tex/Title/BulletedList and pass it into `tex_source` and the compile cache key; importer: recognise `TexTemplate()` + `add_to_preamble/add_to_document` and `config.tex_template`.
**Status**: fixed (TexTemplate struct, tex_template parameter on MathTex/Tex/Title/BulletedList, importer reads TexTemplate variables and config.tex_template, library ctex/simple/default/threeb1b; TexFontTemplates and .pdf output not supported)

### height=, width=, should_center=, organize_left_to_right= of MathTex/Tex/BulletedList/Title are ignored (medium)
**Manim** tex_mobject.py:57-107 (height replaces the font_size scaling; should_center; organize_left_to_right sorts by x), svg_mobject.py move_into_position (height then width).
**Ours** registry.cpp:808-856 has none of them (they go to extra_kwargs, no warning); tex.cpp:253 always scales by font_size/960.
**Example**
```python
c = MathTex("x", height=2)
d = BulletedList("Item 1", "Item 2", height=2, width=2)
```
**How it was checked** Rendered c.png: `MathTex("x", height=2)` is an ordinary small x.
**Fix** Add the parameters to `tex_params` (and BulletedList/Title); in `build`: if height set, scale to that height instead of font_size; width after; skip the centring when should_center false; sort submobjects by centre x when organize_left_to_right.
**Status**: fixed (TexLayout: height / width / should_center / organize_left_to_right on MathTex, Tex, Title, BulletedList; height replaces the font_size scale, width after it, should_center=False keeps the SVG position)

### Code attributes (code_lines, line_numbers, background) and title.underline are not resolved as parts (medium)
**Manim** code_mobject.py:251, 292, 325/339; tex_mobject.py:762.
**Ours** registry.cpp:1825-1837 `object_part` handles only x_axis/y_axis/z_axis/target/display_frame, `else return nullptr`. The submobjects exist (tex.cpp:696-765) but are unnamed.
**Example**
```python
a = Code(code_string="x = 1\ny = 2\nprint(x)", language="python")
self.play(FadeOut(a.line_numbers))
self.play(Indicate(a.code_lines[2]))
```
**How it was checked** d.py / b.py: `info` warns "FadeOut targets a Python-only or missing object"; `a.code_lines[2]` is "kept as Python ... cannot read a.code_lines[2] for mobject".
**Fix** In `object_part` map `background` -> submobject 0, `line_numbers` -> 1 (only if present; the order is [background, line_numbers, code_lines] but line_numbers may be absent), `code_lines` -> the last one, `underline` -> last submobject of a Title with include_underline; let the importer's reference reader accept `.code_lines[i]` after the member.
**Status**: fixed (the parts are flagged in attrs; object_part and the importer resolve code_lines, line_numbers, background and Title.underline)

### get_part_by_tex, set_opacity_by_tex, set_color_by_tex_to_color_map, fade_all_but, index_of_part, sort_alphabetically are not native (medium)
**Manim** tex_mobject.py:543-547, 557-604, 701-719.
**Ours** only `set_color_by_tex` exists (registry.cpp:2546). Importer: "kept as Python: g.set_opacity_by_tex(...)", "e.set_color_by_tex_to_color_map(...)", "d.fade_all_but(1)".
**Example**
```python
g = MathTex("a", "b", "c"); g.set_opacity_by_tex("b", 0.2)
blist.fade_all_but(1)
```
**How it was checked** Importer output (a.py, b.py); grep of registry.cpp.
**Fix** Implement them as `Mth(...)` entries once the match list from finding 1 is kept; `get_part_by_tex` also as an object_part member form (`m.get_part_by_tex("=")`) for FadeOut etc.; `fade_all_but` is `set_fill(opacity)` on the other submobjects.
**Status**: fixed except index_of_part (get_part_by_tex as an object part, fade_all_but, sort_alphabetically are native; index_of_part takes a mobject and returns a number, which the importer's value expressions cannot express, so it stays Python code)

### tex.font_size = n does not resize the mobject (medium)
**Manim** tex_mobject.py:112-127 (and Typst 407-417): the setter scales by `font_val / font_size`.
**Ours** registry.cpp:2358-2373 `set`: only width/height act; the rest is stored as `attrs["@name"]`. Importer prints "set has no parameter 'font_size'".
**Example**
```python
e = MathTex("a", "+", "b")
e.font_size = 144
```
**How it was checked** Importer note; rendered c.png: `a + b` stays at 48.
**Fix** In `set`, for `font_size` on MathTex/Tex/SingleStringMathTex/Typst (also Text, whose setter differs) scale about the centre by `new / current`, where current = height / initial_height * 960 (store the initial height or the current font size in `attrs`).
**Status**: fixed (MathTex, Tex, Title, BulletedList, Typst, MathTypst and Text: `set(font_size=...)` scales by new / current; the initial height is kept in attrs)

### Typst: stroke widths are not refreshed when the mobject is scaled later (low-medium; was medium)
**Manim** typst_mobject.py:419-465: `Typst.scale` calls `_refresh_svg_stroke_widths` after every scale.
**Ours** tex.cpp:1036-1042 computes the stroke width once in the constructor; no hook in `VMobject::scale` (grep of mobject.cpp / project.cpp finds nothing for Typst).
**Example**
```python
eq = MathTypst("a / b").scale(3)
```
**How it was checked** Read both sides only (typst package missing, not rendered). Impact lowered: it only changes line weight of fraction bars/underlines.
**Fix** Store `{source_stroke_width, reference_size}` on each tracked submobject and re-run the formula from tex.cpp:1038-1041 in a scale hook for `type_name` Typst/MathTypst.
**Status**: fixed (typst_source_stroke_width / typst_reference_size on the parts; VMobject::scale calls typst_refresh_strokes for Typst and MathTypst)

### Typst(color=...) recolours explicitly coloured parts (medium)
**Manim** typst_mobject.py:744-760: only black submobjects take `color`.
**Ours** tex.cpp:1030-1032 does black -> white; registry.cpp:229 `apply_common` then `set_color(color)` on the whole family (Typst is not in `no_color`).
**Example**
```python
t = Typst(r"#text(fill: red)[Hot] and cold", color=YELLOW)   # Hot stays red
```
**How it was checked** Read both sides only (not rendered).
**Fix** Same as the MathTex colour item: pass `color` into `Typst()` and recolour only black parts; add Typst/MathTypst to `no_color`.
**Status**: fixed (color goes into Typst() and recolours only black parts; Typst and MathTypst are in no_color)

### Importer merges Python-code lines across object definitions (medium)
**Manim** executes in script order.
**Ours** python_import.cpp:1077-1080 appends to the previous Code step even when objects were defined in between (they become `defines` of the next step), so the export uses names before definition.
**Example**
```python
d = BulletedList("a", "b"); self.add(d)   # (two lines in the real script)
d.fade_all_but(1)
e = MathTex("a", "+", "b")
e.set_color_by_tex_to_color_map({"a": RED})
```
**How it was checked** `manimcpp python b.json` printed `e.set_color_by_tex_to_color_map(...)` before `e = MathTex(...)`; a later `m = MathTex(...)` was even emitted before the first kept lines.
**Fix** Only append to the previous Code step when `pending_defines_` is empty and no object was created since that step; otherwise start a new Code step.
**Status**: fixed (kept lines are only appended to the previous Code step when no object was defined since)

### Tex(..., tex_environment=None) is typeset in center (low)
**Manim** tex_mobject.py:631-643 + tex_file_writing.py:100-103: environment None means no `\begin/\end`.
**Ours** registry.cpp:822 `p.s("tex_environment", "center")`: null parameter = default; BulletedList works only because it passes `""`.
**Example**
```python
g = Tex(r"left\\a longer line", tex_environment=None)
```
**How it was checked** Rendered c.png: centred line by line.
**Fix** Treat an explicit empty string / "None" as no environment in the importer and `to_python` (emit `tex_environment=None`), keeping a missing value as the default.
**Status**: fixed (the importer stores tex_environment=None as an empty string, which tex_source treats as no environment)

### MathTex / Tex with non-string arguments are kept as Python (low)
**Manim** tex_mobject.py:335-340: `str(string)`.
**Ours** `MathTex(1, "+", 2)` -> "kept as Python ... (cannot read 1)"; later statements using it become Python too.
**Example** `h = MathTex(1, "+", 2)`
**How it was checked** Importer run (b.py).
**Fix** In the importer's `StringList` reader accept numbers and convert with Python `str()` rules.
**Status**: fixed (numbers are converted with str() rules: 1 -> "1", 2.5 -> "2.5")

### Unbalanced \left / \right is not turned into \big (low)
**Manim** tex_mobject.py:167-174 (count of `\left`/`\right` followed by a delimiter char; unequal -> both replaced by `\big`); 178-185 unmatched `\begin{array}` -> empty string; filler `{\quad}` cases at 138-165 (relevant for SingleStringMathTex).
**Ours** tex.cpp:170-179 only strips, empty -> `\quad`, stray braces.
**Example** `m = MathTex(r"\left( x")`
**How it was checked** `info d.json`: "LaTeX: Extra }, or forgotten \right." and no object.
**Fix** Port the `_modify_special_strings` steps (filler, `\substack`, leading `\\`, left/right count, array) into `modified_expression`; apply the filler cases to SingleStringMathTex.
**Status**: fixed (modified_expression ports _modify_special_strings: filler, \substack, empty, leading \\, \left/\right count -> \big, stray array; applied to the joined string, as our parts are not typeset one by one)

### substrings_to_isolate given as a string is dropped (low)
**Manim** tex_mobject.py:289-291 `list("xy") == ["x","y"]`.
**Ours** registry.cpp:810 is a StringList; the importer keeps a string in extra_kwargs.
**Example** `eq = MathTex("x + y = z", substrings_to_isolate="x")`
**How it was checked** Importer / reading (d.py built, but nothing isolated).
**Fix** Importer: split a string literal into characters for this parameter.
**Status**: fixed (the importer splits the string into characters)

### Code: paragraph_config keys other than font/font_size/line_spacing are ignored; index_labels unknown (low)
**Manim** code_mobject.py:164-169, 218-255; utils/debug.py index_labels.
**Ours** registry.cpp:1026-1031; no index_labels.
**Example** `Code(code_string="x = 1", language="python", paragraph_config={"weight": BOLD})`
**How it was checked** Read both sides; the first reader rendered it (weight ignored); not re-rendered.
**Fix** Forward weight/slant/disable_ligatures/t2c to the Text builder used for the code lines; add `index_labels` as a native helper returning a VGroup of Integers.
**Status**: fixed (weight and slant are forwarded to the code lines and line numbers; index_labels(mobject, label_height, background_stroke_width) is a native object; disable_ligatures / t2c in paragraph_config are not used, the dots are removed from the lines anyway)

## Uncertain
None.

## Refuted
None.

## Compared and equal
Re-checked by the second reader: MathTex constructor order (join, super().__init__, tex_string, `set_color_by_tex_to_color_map` afterwards); `font_size` scale 1/960 about the centre; init_colors black -> mobject colour; Title underline construction and width; BulletedList construction (`\\`, dots, arrange). From the first reader and not re-examined: default TexTemplate body and environment wrapping; latex/dvisvgm command lines; `_split_double_braces`; unique-delimiter joining and first/longest match; `_remove_stray_braces`; one part per string; Tex defaults; Code: expandtabs, token colours, line numbers, backgrounds, default configs, submobject order; Typst template text, 10pt, `$ ... $`, label regex, height vs font_size, should_center, initial stroke-width formula.

## Not compared
Pixel comparison with real Manim (not installed). Typst/MathTypst rendering (no typst package). `Typst.select`, baseline tracking, font_paths. utils/tex_templates.py content (unreachable while tex_template is ignored). svg.cpp parsing of dvisvgm/Typst SVG, Pango layout behind Code, the built-in highlighter vs Pygments, custom Pygments styles, `guess_lexer_for_filename` vs our extension table, error-message texts, TransformMatchingTex/Write on tex, DecimalNumber/Variable/Matrix/Table/BraceLabel, the `Missing { inserted` error for isolating inside a superscript.
