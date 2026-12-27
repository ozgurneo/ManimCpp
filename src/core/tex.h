#pragma once
#include <functional>
#include <optional>
// LaTeX mobjects, built like Manim does: latex -> dvi -> dvisvgm -> SVG outlines.
// Needs `latex` and `dvisvgm` on PATH. Compiled formulas are kept as SVG files in tex_directory()
// and as outlines in memory, so a formula is compiled once.
#include <string>
#include <utility>
#include <vector>

#include "geometry.h"
#include "mobject.h"

namespace mc {

// Where the .tex and .svg files go ("media/Tex" by default, like Manim).
std::string& tex_directory();

// While one of these lives, a formula that is not compiled yet is written down instead of compiled on this thread, and an
// empty one stands for it: what is built then is only good for finding out which formulas a scene needs. compile_all() makes
// them, several at a time (LaTeX and dvisvgm take about a second for each). `digits`: a number was asked for and its value
// changes later, so all ten digits are wanted.
struct TexRequest { std::string source, what, compiler, format; };
class TexRecorder {
public:
    explicit TexRecorder(bool digits);
    ~TexRecorder();
    TexRecorder(const TexRecorder&) = delete;
    TexRecorder& operator=(const TexRecorder&) = delete;
    static TexRecorder* current();  // of this thread, or null
    std::vector<TexRequest> wanted;
    bool digits;
private:
    TexRecorder* before_;
};
void compile_all(const std::vector<TexRequest>& formulas);

using TexColorMap = std::vector<std::pair<std::string, Color>>;

// Manim's TexTemplate (utils/tex.py): the document the formula is put into, and the compiler.
struct TexTemplate {
    std::string documentclass = "\\documentclass[preview]{standalone}";
    std::string preamble = "\\usepackage[english]{babel}\n\\usepackage{amsmath}\n\\usepackage{amssymb}";
    std::string placeholder_text = "YourTextHere", post_doc_commands;
    std::string tex_compiler = "latex", output_format = ".dvi";
    std::string body() const;  // documentclass, preamble, \begin{document}, post_doc_commands, placeholder, \end{document}
};
// The text of a Python string literal ("..", '..', r"..", triple quotes). False when `text` is something else.
bool python_string_literal(const std::string& text, std::string& out);
// Reads the Python expression of a template: TexTemplate(documentclass=..., preamble=..., tex_compiler=..., output_format=...,
// post_doc_commands=..., placeholder_text=...) or TexTemplateLibrary.default / threeb1b / ctex / simple. Throws std::runtime_error.
TexTemplate parse_tex_template(const std::string& expression);
// The canonical TexTemplate(...) text of a template (what the importer stores; valid Manim code).
std::string tex_template_expression(const TexTemplate& t);

// SingleStringMathTex(height=, should_center=, organize_left_to_right=) and the SVGMobject width: height <= 0 / width <= 0 mean None
// (the font_size scale is used when there is no height).
struct TexLayout {
    double height = -1, width = -1;
    bool should_center = true, organize_left_to_right = false;
};
// One submobject per string (a "MathTexPart" holding its glyphs). An empty environment means none.
// Throws std::runtime_error when LaTeX is missing or reports an error.
MobPtr MathTex(const std::vector<std::string>& tex_strings, double font_size = 48, const std::string& tex_environment = "align*",
               const std::string& arg_separator = " ", const TexColorMap& tex_to_color_map = {},
               const std::vector<std::string>& substrings_to_isolate = {}, const Color& color = Color{1, 1, 1, 1},
               const TexTemplate* tex_template = nullptr, const TexLayout* layout = nullptr);
MobPtr Tex(const std::vector<std::string>& tex_strings, double font_size = 48, const std::string& tex_environment = "center",
           const std::string& arg_separator = "", const TexColorMap& tex_to_color_map = {},
           const std::vector<std::string>& substrings_to_isolate = {}, const Color& color = Color{1, 1, 1, 1},
           const TexTemplate* tex_template = nullptr, const TexLayout* layout = nullptr);
// MathTex.set_color_by_tex / get_part_by_tex: the glyphs of the strings (and isolated substrings) that are exactly `tex`.
std::vector<VMobject*> tex_parts_by_tex(VMobject& m, const std::string& tex);
// MathTex.get_part_by_tex: the part (a submobject of `m`) or a group of the glyphs of the first string / isolated substring that is
// exactly `tex`; nullptr when there is none.
MobPtr tex_part_by_tex(VMobject& m, const std::string& tex);
// Manim's Typst / MathTypst: Typst markup compiled to SVG. The compiler is the `typst` Python package, run through `python`
// (MANIMCPP_PYTHON overrides), or the `typst` program when that fails. `math`: the text is one formula ("$ ... $"; the
// {{ part : label }} groups are typeset as their contents). height <= 0: the size comes from font_size. Throws on an error.
MobPtr Typst(const std::string& typst_code, double font_size = 48, const std::string& typst_preamble = "", bool math = false,
             double height = -1, bool should_center = true, const Color& color = Color{1, 1, 1, 1});
MobPtr Title(const std::vector<std::string>& text_parts, bool include_underline = true, bool match_underline_width_to_text = false,
             double underline_buff = 0.25, double font_size = 48, const Color& color = Color{1, 1, 1, 1},
             const TexTemplate* tex_template = nullptr, const TexLayout* layout = nullptr, const std::string& tex_environment = "center",
             const std::string& arg_separator = "", const TexColorMap& tex_to_color_map = {},
             const std::vector<std::string>& substrings_to_isolate = {});  // (the keywords Title hands on to Tex)
MobPtr BulletedList(const std::vector<std::string>& items, double buff = 0.5, double dot_scale_factor = 2, double dot_buff = 0.1,
                    double font_size = 48, const Color& color = Color{1, 1, 1, 1}, const TexTemplate* tex_template = nullptr,
                    const TexLayout* layout = nullptr, const std::string& tex_environment = "", const std::string& arg_separator = "",
                    const TexColorMap& tex_to_color_map = {}, const std::vector<std::string>& substrings_to_isolate = {});

// ---- numbers and labels (all built from MathTex)
struct DecimalConfig {
    int num_decimal_places = 2;
    bool include_sign = false, group_with_commas = true, show_ellipsis = false;
    int mob_class = 0;  // what makes a digit: 0 MathTex, 1 Tex, 2 Text, 3 SingleStringMathTex
    double digit_buff_per_font_unit = 0.001, unit_buff_per_font_unit = 0, font_size = 48;
    std::string unit;  // TeX, e.g. "^\\circ"
    bool is_complex = false;  // the number is `number` + `imag` i: "{real}{imag:+}i"
    double imag = 0;
    bool include_background_rectangle = false;
    Vec3 edge_to_fix = LEFT;  // the edge of the number that stays where it is when set_value changes the digits
};
// The text Manim shows for a number: "{:,.2f}" and friends.
std::string decimal_string(double number, const DecimalConfig& c);  // c.is_complex: number is the real part, c.imag the imaginary one
MobPtr DecimalNumber(double number = 0, const DecimalConfig& c = {});
MobPtr Integer(double number = 0, DecimalConfig c = {});
// DecimalNumber.set_value / get_value on a mobject built by DecimalNumber or Integer (false / 0 for anything else).
bool set_decimal_value(VMobject& decimal, double number);
bool set_decimal_value(VMobject& decimal, double number, double imag, bool is_complex);  // a complex number: "1.00+2.00i"
double decimal_value(const VMobject& decimal);
// Variable(var, label): label = value. `label_mobject` (a copy is used) replaces the MathTex of `label`. The ValueTracker of
// Manim's `Variable.tracker` is a hidden part ("tracker"); an updater of the Variable makes the value follow it.
MobPtr Variable(double var, const std::string& label, bool integer = false, int num_decimal_places = 2, MobPtr label_mobject = nullptr);
// label_constructor: "MathTex", "Tex" or "Text"
MobPtr BraceLabel(const VMobject& obj, const std::string& text, const Vec3& brace_direction = DOWN,
                  const std::string& label_constructor = "MathTex", double font_size = 48, double buff = 0.2);
// text: one string or the list of strings of label_constructor(*text); sharpness / brace_style: Manim's brace_config.
MobPtr BraceLabel(const VMobject& obj, const std::vector<std::string>& text, const Vec3& brace_direction, const std::string& label_constructor,
                  double font_size, double buff, double sharpness = 2, const std::function<void(VMobject&)>& brace_style = nullptr);
MobPtr LabeledDot(const std::string& label, double radius = -1, double buff = 0.1, const Vec3& point = ORIGIN,
                  MobPtr rendered = nullptr, int num_components = 9);  // rendered: a mobject label (Tex, Text...) instead of the MathTex of `label`
MobPtr Label(const std::string& label, double font_size = 48);
// Manim's label_config / box_config / frame_config (labeled.py): what is not set keeps the default of Label.
struct RectStyle {
    std::optional<Color> color, fill_color, stroke_color;  // fill_color / stroke_color: instead of `color` for that part
    std::optional<double> buff, buff_y, fill_opacity, stroke_width, stroke_opacity, corner_radius;  // buff_y: buff=(x, y)
};
struct LabelConfig {
    MobPtr rendered;                  // a mobject given as the label (copied); otherwise `text` is typeset with MathTex
    std::string text = "x";
    double font_size = 48;
    std::optional<Color> color;       // label_config color (WHITE)
    std::optional<Color> fill_color, stroke_color;                     // the other keys of label_config that MathTex takes
    std::optional<double> fill_opacity, stroke_width, stroke_opacity;
    RectStyle box, frame;
};
MobPtr Label(const LabelConfig& c);
MobPtr LabeledLine(const std::string& label, double label_position, const Vec3& start, const Vec3& end, bool arrow = false);
// LabeledLine / LabeledArrow around a line that was built with Line / Arrow's own parameters.
MobPtr LabeledLine(MobPtr line, const LabelConfig& c, double label_position, bool arrow);

// NumberLine.add_numbers: the numbers of an axis from `start` (x_min) to `end` (x_max), as a VGroup of DecimalNumbers.
// include: the values to show; empty = every tick (Manim's get_tick_range).
struct AxisNumbers {
    double x_min = -1, x_max = 1, step = 1;
    bool include_tip = false, exclude_origin_tick = false;
    std::vector<double> include, exclude;
    bool has_include = false;  // numbers_to_include was given (an empty list shows no numbers)
    bool include_sign = false;
    std::string unit;          // TeX unit of every number (ComplexPlane: "i")
    double font_size = 36, line_to_number_buff = 0.25;
    Vec3 label_direction = DOWN;
    // get_number_mobject(x, direction=...): the number is put in `label_direction`, but the half minus sign is taken off
    // according to the direction of the line itself
    bool has_line_direction = false;
    Vec3 line_direction = DOWN;
    int num_decimal_places = -1;  // -1: from the step, like Manim
    double scale_base = 0, scale_factor = 1;  // the axis' scaling (LogBase / LinearBase): the shown values are function(position)
    bool group_with_commas = true, show_ellipsis = false, has_color = false;  // decimal_number_config
    Color color{1, 1, 1, 1};
    NumberStyle style;
};
std::vector<double> tick_range(const AxisNumbers& a);
MobPtr axis_numbers(const Vec3& start, const Vec3& end, const AxisNumbers& a);

// ---- paragraphs, matrices, tables
// alignment: "", "left", "center" or "right". One submobject per line.
MobPtr Paragraph(const std::vector<std::string>& lines, const std::string& alignment = "", double font_size = 48,
                 const std::string& font = "", const std::string& weight = "NORMAL", const std::string& slant = "NORMAL",
                 double line_spacing = -1, bool disable_ligatures = false);
// Paragraph(*text, **kwargs): the keywords of Text (t2c, gradient, tab_width, width, height, color ...)
MobPtr Paragraph(const std::vector<std::string>& lines, const std::string& alignment, double font_size, const std::string& font,
                 const std::string& weight, const std::string& slant, double line_spacing, const TextOptions& text_options);

// Manim's Code: highlighted source text with line numbers on a background. The colours come from Pygments, run through
// Python (`python` on PATH, or the program named by the environment variable MANIMCPP_PYTHON) and cached in media/Code;
// without it a small built-in highlighter is used and `approximate` is set.
struct CodeConfig {
    std::string code, language, formatter_style = "vim";
    int tab_width = 4;
    bool add_line_numbers = true;
    int line_numbers_from = 1;
    std::string background = "rectangle";  // or "window"
    double buff = 0.3, corner_radius = 0.2, stroke_width = 1, fill_opacity = 1;
    bool has_fill_color = false;
    Color fill_color{0, 0, 0, 1}, stroke_color{1, 1, 1, 1};
    std::string font = "Monospace", weight = "NORMAL", slant = "NORMAL";  // paragraph_config
    double font_size = 24, line_spacing = 0.5;
    double stroke_opacity = 1;  // background_config
    // paragraph_config goes whole to Paragraph: Text's other keywords (disable_ligatures is True by default, the colour is
    // the style's), the alignment, and the style keywords (fill_opacity, stroke_width ...) as a function over each Paragraph
    TextOptions text = [] { TextOptions o; o.disable_ligatures = true; return o; }();
    std::string alignment;
    std::function<void(VMobject&)> paragraph_style;
};
MobPtr Code(const CodeConfig& config, bool* approximate = nullptr);
// One cell from its text. element: "MathTex", "Tex", "Text", "Paragraph", "Integer" or "DecimalNumber".
// `config` is Manim's element_to_mobject_config: num_decimal_places, font_size, unit, color, include_sign, ...
struct EntryConfig {
    int num_decimal_places = 1;
    double font_size = -1;  // <0: the class's default
    std::string unit;
    bool has_color = false;
    Color color{1, 1, 1, 1};
    bool include_sign = false, group_with_commas = true, show_ellipsis = false;
    std::string variable, expression;  // lambda s: Text(s, font="Arial"), when it says more than this: s, and the call
    std::string font, weight = "NORMAL", slant = "NORMAL";  // Text / Paragraph entries
};
MobPtr make_entry(const std::string& element, const std::string& item, const EntryConfig& config);
MobPtr make_entry(const std::string& element, const std::string& item, int num_decimal_places = 1);
struct MatrixConfig {
    double v_buff = 0.8, h_buff = 1.3, bracket_h_buff = 0.25, bracket_v_buff = 0.25;
    std::string left_bracket = "[", right_bracket = "]";
    std::function<MobPtr(const std::string&)> make_bracket;  // MathTex(tex, **bracket_config)
    bool stretch_brackets = true;
    Vec3 element_alignment_corner = DR;
    bool add_background_rectangles_to_entries = false, include_background_rectangle = false;
    bool has_bracket_color = false;  // bracket_config={"color": ...}
    Color bracket_color{1, 1, 1, 1};
};
using MobGrid = std::vector<std::vector<MobPtr>>;
MobPtr Matrix(const MobGrid& entries, const MatrixConfig& c = {});
// The Table options past the lines: line_config, arrange_in_grid_config (cell_alignment, row_alignments, col_alignments) and the
// background rectangles.
struct TableOptions {
    std::function<void(VMobject&)> line_style;  // line_config, applied to every Line
    Vec3 cell_alignment = ORIGIN;               // arrange_in_grid_config
    std::string row_alignments, col_alignments; // "ucd" / "lcr", one letter per row / column; empty: cell_alignment
    bool add_background_rectangles_to_entries = false, include_background_rectangle = false;
    Color entries_background_color{0, 0, 0, 1}, background_rectangle_color{0, 0, 0, 1};
};
MobPtr Table(MobGrid table, const std::vector<MobPtr>& row_labels = {}, const std::vector<MobPtr>& col_labels = {},
             MobPtr top_left_entry = nullptr, double v_buff = 0.8, double h_buff = 1.3, bool include_outer_lines = false,
             bool include_inner_lines = true, const TableOptions& options = {});
// The parts of a Matrix or Table that Manim's accessors return: "get_rows", "get_columns", "get_entries" (pos = (row, column),
// 1-based, optional), "get_brackets", "get_horizontal_lines", "get_vertical_lines", "get_row_labels", "get_col_labels",
// "get_labels", "get_entries_without_labels". nullptr when the object has no such accessor. Throws for a position outside.
MobPtr matrix_table_part(const MobPtr& m, const std::string& method, const std::vector<int>& pos = {});
bool is_matrix_or_table(const VMobject& m);
// Table.get_cell(pos): a Polygon around the cell; Table.get_highlighted_cell(pos, color): a BackgroundRectangle of it.
MobPtr table_cell(const MobPtr& table, const std::vector<int>& pos);

}  // namespace mc
