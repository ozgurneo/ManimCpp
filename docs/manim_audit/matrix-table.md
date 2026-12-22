# matrix-table: mobject/matrix.py, mobject/table.py

The second reader tried to refute the 11 differences the first reader listed for Manim 0.22.1 `matrix.py` and `table.py`. The reference was the Manim source. Our side was `src/model/registry.cpp` (rows_of, the Matrix/Table builders) and `src/core/tex.cpp` (make_entry, Matrix, Table). It was also checked by running `manimcpp import` and `manimcpp info` on test scripts. The scripts are in `scratchpad/audit/matrix-table-verify/`. Result: 11 confirmed, 0 uncertain, 0 refuted. The first reader's bracket, line-position and label-insertion comparisons were not re-derived, and the first reader found them equal. No difference was added.

## Confirmed

### Accessor and colouring methods are missing: get_rows / get_columns / get_entries / get_brackets / set_column_colors / set_row_colors / get_horizontal_lines / get_vertical_lines / get_labels / add_background_to_entries ... (high)
**Manim**: matrix.py:284-464 and table.py:423-786. Each returns a VGroup of parts, or colours or backs them.
**Ours**: nothing in src/ has these names. `registry.cpp:1062-1106` keeps no mob_matrix and no line groups.
**Example**
```python
m4 = Matrix([[2, 1], [-1, 3]]).set_column_colors(RED, GREEN)
t = Table([["a", "b"], ["c", "d"]])
t.get_horizontal_lines().set_color(RED)
self.add(Group(m4, m1, t).arrange())
```
**How it was checked**: Run through `manimcpp import`. Output: "kept as Python: m4 = Matrix(...).set_column_colors(...) (.set_column_colors() is not available)", then `get_horizontal_lines` kept as Python, then "self.add(Group(m4, m1, t)...) (objects the editor does not know)". Only 2 objects were created and the step is a code step of duration 0. A chained call on a constructor drops the object, so the Group layout is lost too.
**Fix**: Matrix and Table keep a fixed child layout (Matrix: elements, left, right; Table: elements then lines). Register these as `mobject_method` entries that build parts (`get_columns`, `get_rows`, `get_entries`, `get_brackets`, `get_horizontal_lines`...) and as methods for the colouring and background ones. The importer must not drop an object when a constructor is chained with a method that exists natively.

**Status**: fixed (get_rows/get_columns/get_entries/get_brackets/get_horizontal_lines/get_vertical_lines/get_labels/get_row_labels/get_col_labels/get_entries_without_labels work as parts in the importer and object_part; set_column_colors/set_row_colors/add_background_to_entries are methods; get_mob_matrix and get_det_text are not ported)

### Table.get_cell / get_highlighted_cell / add_highlighted_cell and the scale override are missing (high)
**Manim**: table.py:788-922 and 998-1006. `scale` multiplies h_buff and v_buff by the factor.
**Ours**: not implemented. `tex.cpp` Table does not keep h_buff or v_buff on the object.
**Example**
```python
table.add_highlighted_cell((2,2), color=GREEN)
table.add(table.get_cell((1,2), color=RED))
```
**How it was checked**: Read both sides. The import behaviour is the same mechanism as the previous finding (kept as Python).
**Fix**: Store h_buff and v_buff in `attrs` and scale them in `scale`. Add `get_cell` as a Polygon from row and column boxes padded by half a buff. Add `add_highlighted_cell` as add_to_back of a BackgroundRectangle.

**Status**: fixed (get_cell / get_highlighted_cell are mobject-made-by-method entries, add_highlighted_cell a method; VMobject::scale scales h_buff and v_buff of a Table)

### Table.create() is missing (high)
**Manim**: table.py:924-996. Returns an AnimationGroup of Create(lines), Create(elements, z_index 2), Write(labels), and FadeIn of the entry background rectangles, with lag_ratio=1.
**Ours**: no AnimationDef with `mobject_method` "create".
**Example**
```python
self.play(table.create())
```
**How it was checked**: Reproduced in c.py: "kept as Python: self.play(t.create()) (t.create is not a Manim animation class)". The play takes no time.
**Fix**: Add a `mobject_method` animation `create` on Table that builds the AnimationGroup from the Table's children (lines are the children after the elements). Remember the `set_z_index(2)` side effect.

**Status**: fixed (create on a Table returns the AnimationGroup of Create(lines), Create(entries, z_index 2), Write(labels), FadeIn(entry backgrounds), lag_ratio 1)

### element_to_mobject_config is ignored (high)
**Manim**: matrix.py:209-218 and 486-510, table.py:271-296. `element_to_mobject(item, **config)` is used for every entry. The DecimalMatrix, DecimalTable and IntegerTable examples all use it.
**Ours**: not in the schema (`registry.cpp:1066-1070`, `1088-1092`). `make_entry` has only (element, item, places) and no unit, font_size or colour.
**Example**
```python
DecimalMatrix([[3.456, 2.122], [33.2244, 12.33]], element_to_mobject_config={"num_decimal_places": 2})
Table([["a", "b"], ["c", "d"]], element_to_mobject_config={"font_size": 24})
```
**How it was checked**: b.py imports without a warning. The code path keeps the argument in extra_kwargs and never reads it.
**Fix**: Add a dict parameter and pass num_decimal_places, font_size, unit and color to `make_entry` through a config struct. Warn about config keys that are not used.

**Status**: fixed (element_to_mobject_config on Matrix, DecimalMatrix, IntegerMatrix, Table and its subclasses: num_decimal_places, font_size, unit, color, include_sign, group_with_commas, show_ellipsis; other keys warn)

### Escape sequences in entry strings are not decoded (high)
**Manim**: the Python string `"Table in \n Manim."` holds a real newline and Paragraph makes two lines (table.py docstring, line 141).
**Ours**: `rows_of` (`registry.cpp:297-303`) decodes only `\\` and the escaped quote. `\n` stays as backslash plus n, and `make_entry` calls `Paragraph({item})` with it.
**Example**
```python
Table([["This", "is a"], ["simple", "Table in \n Manim."]])
```
**How it was checked**: Read both sides; the first reader's rendered frame showed the literal `\n`. Our `rows_of` code has no `\n` case.
**Fix**: For non-raw strings decode `\n`, `\t`, `\r`, `\0`, `\xNN`, `\uNNNN`. For Paragraph, split the decoded text into lines.

**Status**: fixed (rows_of decodes \n \t \r \0 \xNN \uNNNN in non-raw strings; Paragraph entries split on newlines)

### np.array(...) and NumPy variables as matrix / table are parsed wrongly (high)
**Manim**: a 2D array or any iterable of iterables works (matrix.py:167, table.py docstrings).
**Ours**: `rows_of` counts the `(` of `np.array(` as a nesting level, so `Matrix(np.array([[1,2],[3,4]]))` becomes a 1x2 matrix of `12` and `34`. `array_value` from expr.h is not used for these parameters.
**Example**
```python
Matrix(np.array([[1, 2], [3, 4]]))
DecimalTable([x_vals, np.exp(x_vals)])
```
**How it was checked**: c.py shows the same behaviour as the first reader reported for DecimalNumber with expressions (warning "`PI` is not a number"). The parenthesis counting in `rows_of` is read directly (`registry.cpp:309-312`).
**Fix**: Strip a leading `np.array(` / `numpy.array(` before `rows_of`, and evaluate array variables and `np.*` calls with `array_value` to a literal list in the registry builder or the importer.

**Status**: fixed (np.array literals are unwrapped; NumPy variables, np.exp(x_vals), M * 2, np.sqrt(M) are evaluated to literal lists by numpy_literal_rows in registry.cpp, 2D expressions row by row)

### Entries that are expressions are not evaluated (medium)
**Manim**: `Matrix([[np.sqrt(2), 1/3]])` receives the values 1.414.. and 0.333...
**Ours**: `make_entry` gets the source text, so Matrix typesets `np.sqrt2` and `1/3`. DecimalMatrix / IntegerMatrix / DecimalTable / IntegerTable throw because `std::stod("PI")` fails (the object is lost and drops out of its group).
**Example**
```python
DecimalMatrix([[3, 1.5], [PI, -0.04]])
```
**How it was checked**: Reproduced: c.py gives "warning: m2: DecimalNumber: `PI` is not a number".
**Fix**: In `make_entry`, for number kinds, evaluate the text with `Expr` (constants and np/math functions) before `std::stod`. For MathTex, evaluate the item when it is a number expression and format it as Python repr.

**Status**: fixed (number kinds evaluate PI, np.sqrt(2), 1/3; unquoted expression entries of MathTex/Tex/Text matrices become str(value), e.g. 1.4142135623730951)

### MobjectMatrix / MobjectTable entries must be bare object names (high)
**Manim**: matrix.py:550-575 and table.py:1057-1106. Entries can be `a.copy()`, `Circle().scale(0.3)`, `MathTex(...).scale(2)`.
**Ours**: `grid` calls `ctx.lookup(item)` on the item text (`registry.cpp:1053-1054`). The importer does not hoist constructors inside these parameters.
**Example**
```python
t = MobjectTable([[a.copy(), a.copy()], [a.copy(), a.copy()]])
mm = MobjectMatrix([[Circle().scale(0.3), Square().scale(0.3)], ...])
```
**How it was checked**: Reproduced in c.py: "t: no object named a.copy" and "mm: no object named Circle.scale0.3". Both objects fail.
**Fix**: In the importer, hoist constructors and `.copy()` calls found in the matrix and table parameters (the existing `hoist` and `objects_from_python` do this for VGroup), pass the names, and make `grid` copy a named object that is used twice.

**Status**: fixed (entries that are expressions, a.copy() or Circle().scale(0.3), are built; an object used twice is copied the second time)

### A callable element_to_mobject is replaced by MathTex without a warning (medium)
**Manim**: any callable is allowed (matrix.py:174,214; table.py:206-218,292). The default for Table is Paragraph.
**Ours**: `make_entry` falls through to `MathTex({item})` for any unknown name (`tex.cpp:768-780`). The parameter exists only on Matrix and Table.
**Example**
```python
Table([["a", "b"], ["c", "d"]], element_to_mobject=lambda s: Text(s, font_size=24))
```
**How it was checked**: Read `make_entry`; the lambda text matches none of the names. Behaviour is the same as the previous finding's mechanism.
**Fix**: Parse `lambda x: Ctor(x, kwargs)` and call the constructor with the entry. At the very least warn when the element is not one of the known names.

**Status**: fixed (`lambda s: Text(s, font_size=24, color=RED)` is read as constructor plus font_size / color / num_decimal_places; a name that is not Text, Paragraph, Tex, MathTex, Integer or DecimalNumber, or a lambda that does anything else, warns and uses MathTex)

### Table options line_config, arrange_in_grid_config and background rectangles are ignored (medium)
**Manim**: table.py:202-205, 220-221, 266-269, 316-321, 362-417.
**Ours**: not in the schema (`registry.cpp:1088-1091`). `tex.cpp` always centres cells (line 841) and always builds default `Line`s.
**Example**
```python
Table(..., line_config={"stroke_width": 1, "color": YELLOW}, arrange_in_grid_config={"cell_alignment": RIGHT}, include_background_rectangle=True)
```
**How it was checked**: Read both sides. The six parameters are accepted without a warning and kept in extra_kwargs.
**Fix**: Add the parameters. Pass line_config to every Line, support cell_alignment, row_alignments and col_alignments in the grid code, and add BackgroundRectangle calls as in the Manim constructor order.

**Status**: fixed (Table: line_config color / stroke_color / stroke_width / stroke_opacity, arrange_in_grid_config cell_alignment / row_alignments / col_alignments, add_background_rectangles_to_entries, entries_background_color, include_background_rectangle, background_rectangle_color; flow_order and other keys warn)

### Matrix options element_alignment_corner, add_background_rectangles_to_entries, include_background_rectangle, bracket_config are ignored (medium)
**Manim**: matrix.py:172-173,176,180,200,203-207,220-228.
**Ours**: alignment is hard-wired to DR (`tex.cpp:789`), the brackets use no config (797-798), and `MatrixConfig` has none of these fields.
**Example**
```python
Matrix([[2, 1], [-1, 3]], element_alignment_corner=UL, bracket_config={"color": RED})
```
**How it was checked**: Read both sides.
**Fix**: Add fields to `MatrixConfig` and the schema. Use `get_critical_point(corner)` instead of DR. Pass bracket config (colour and so on) to both MathTex calls. Apply the background rectangle calls after the brackets and the center.

**Status**: fixed (element_alignment_corner, add_background_rectangles_to_entries, include_background_rectangle, bracket_config color for Matrix; the Table counterparts are in the previous item)

### get_det_text is missing (low)
**Manim**: matrix.py:578-645.
**Ours**: not implemented.
**Example**
```python
det = get_det_text(matrix, determinant=3, initial_scale_factor=1)
```
**How it was checked**: grep in src/ finds no occurrence. The importer keeps the call as Python, same as for the first finding.
**Fix**: Add a `mobject_method` object that builds VGroup(Tex("det"), "(", ")" ...) next to the matrix.

**Status**: fixed (get_det_text is a registered object: matrix, determinant int or str, background_rect, initial_scale_factor)

## Uncertain
None.

## Refuted
None.

## Compared and equal
(From the first reader, not re-derived.) Matrix defaults and bracket tex. Entry placement and alignment at DR. Bracket stretch and `next_to`. Submobject structure. DecimalMatrix and IntegerMatrix rounding. Table defaults, label insertion, grid arrangement with the default config, line positions and order, the "Not all rows" error, structure. MathTable / IntegerTable / DecimalTable with literal numbers. Plain list and number variables.

## Not compared
Pixel comparison with real Manim (not installed). Paragraph versus manimpango metrics inside cells. MathTex handling of float repr. Row labels with more labels than rows (Manim raises, ours clamps). ImageMobject entries. The Python export round trip of extra_kwargs. GUI editing of Matrix and Table. `matrix_to_tex_string` and `matrix_to_mobject`.
