#pragma once
// Native C++ versions of Manim's geometry, text and coordinate-system mobjects.
// Defaults match Manim Community Edition.
#include <functional>
#include <string>
#include <vector>

#include "mobject.h"

namespace mc {

// Manim palette shortcuts
Color C(const std::string& name_or_hex);

MobPtr Arc(double radius = 1.0, double start_angle = 0, double angle = TAU / 4, int num_components = 9,
           const Vec3& arc_center = ORIGIN);
MobPtr Circle(double radius = 1.0, int num_components = 9);
MobPtr Dot(const Vec3& point = ORIGIN, double radius = 0.08, int num_components = 9);
MobPtr Ellipse(double width = 2, double height = 1, int num_components = 9);
MobPtr Annulus(double inner_radius = 1, double outer_radius = 2);
MobPtr Sector(double radius = 1, double start_angle = 0, double angle = TAU / 4);
MobPtr Polygon(const std::vector<Vec3>& vertices);
MobPtr RegularPolygon(int n = 6, double radius = 1, double start_angle = -1e9);
MobPtr Triangle(double radius = 1, double start_angle = -1e9);
MobPtr Square(double side_length = 2.0, double grid_xstep = 0, double grid_ystep = 0);
MobPtr Rectangle(double width = 4.0, double height = 2.0, double grid_xstep = 0, double grid_ystep = 0);  // a step of 0: no grid lines
MobPtr RoundedRectangle(double width = 4.0, double height = 2.0, double corner_radius = 0.5);
// corner_radius as a number ({r}, false) or as a list ({..}, true), and Rectangle's grid steps (0: none)
MobPtr RoundedRectangle(double width, double height, const std::vector<double>& corner_radius, bool radius_is_list, double grid_xstep = 0, double grid_ystep = 0);
// inner_radius < 0 and not `inner_radius_given`: computed from the density. start_angle -1e9: None (0 for even n, TAU / 4 for odd n)
MobPtr Star(int n = 5, double outer_radius = 1, double inner_radius = -1, double density = 2,
            double start_angle = TAU / 4, bool inner_radius_given = false);
MobPtr Line(const Vec3& start = LEFT, const Vec3& end = RIGHT, double buff = 0, double path_arc = 0);
MobPtr DashedLine(const Vec3& start = LEFT, const Vec3& end = RIGHT, double dash_length = 0.05,
                  double dashed_ratio = 0.5, double buff = 0, double path_arc = 0);
// Line.set_points_by_ends: new points between start and end (path_arc != 0: an arc), shortened by buff; remembers start / end in
// the attrs ln_s* / ln_e*. A Line also keeps ln_buff / ln_arc (Line.buff / Line.path_arc).
void line_set_points_by_ends(VMobject& m, const Vec3& start, const Vec3& end, double buff = 0, double path_arc = 0);
// Arc.get_arc_center: the intersection of the normals at the first two anchors (false: parallel, Manim uses ORIGIN)
bool arc_center_of(const VMobject& arc, Vec3& center);
// Mobject.get_boundary_point: the anchor of the family farthest in the direction (Line(mobject, mobject) ends there).
Vec3 boundary_point(const VMobject& m, const Vec3& direction);
// Mobject.put_start_and_end_on (an Arrow scales through arrow_scale). The ends are the tip points of arrows.
void put_start_and_end_on(VMobject& m, const Vec3& start, const Vec3& end);
// Polygram.round_corners(radius, evenly_distribute_anchors, components_per_rounded_corner)
void round_corners(VMobject& m, const std::vector<double>& radius, bool radius_is_list, bool evenly_distribute_anchors = false, int components = 2);
// TipableVMobject (arc.py). A tip is a submobject; attrs on the shaft: tip_length, and for an Arrow: arrow, max_tip_ratio,
// max_stroke_ratio, initial_stroke_width. tip_style is applied to a new tip after its colour is set.
using TipStyle = std::function<void(VMobject&)>;
MobPtr unpositioned_tip(const VMobject& m, const std::string& shape = "", double length = -1, double width = -1,
                        const TipStyle& style = nullptr);
void add_tip(VMobject& m, MobPtr positioned_or_not_tip, bool at_start = false);
void add_tip(VMobject& m, const std::string& shape = "", double length = -1, double width = -1, bool at_start = false,
             const TipStyle& style = nullptr);
// Arrow.scale(factor, scale_tips): the tips keep their size, the stroke width is limited by the length again.
void arrow_scale(VMobject& m, double factor, const Vec3* about_point = nullptr, const Vec3& about_edge = ORIGIN,
                 bool scale_tips = false);
MobPtr ArrowTip(const Vec3& tip_point, const Vec3& direction, double length = 0.35, double width = 0.35);
MobPtr Arrow(const Vec3& start = LEFT, const Vec3& end = RIGHT, double buff = 0.25, double stroke_width = 6,
             double max_tip_length_to_length_ratio = 0.25, double max_stroke_width_to_length_ratio = 5,
             double tip_length = 0.35, bool double_ended = false, const std::string& tip_shape = "",
             const std::string& tip_shape_start = "", double path_arc = 0, const std::function<void(VMobject&)>& tip_style = nullptr);
// A tip class by name ("ArrowTriangleTip", "ArrowCircleFilledTip", "ArrowSquareTip", "StealthTip"...), unpositioned
// like Manim builds it: points[0] is the tip, point_from_proportion(0.5) the base. length / width < 0: Manim's default.
MobPtr ArrowTipShape(const std::string& shape, double length = -1, double width = -1, double start_angle = PI);
bool is_arrow_tip(const VMobject& m);
// self.tip (at_start: self.start_tip) of a line or arc: the tip add_tip put there last; null without one.
MobPtr current_tip(const VMobject& m, bool at_start);
MobPtr Vector(const Vec3& direction = RIGHT, double buff = 0);
MobPtr DoubleArrow(const Vec3& start = LEFT, const Vec3& end = RIGHT, double buff = 0.25);
// Not centred (Axes places it); Manim's own NumberLine is centred on the middle of its range.
MobPtr NumberLine(double x_min = -7, double x_max = 7, double x_step = 1, double length = -1,
                  bool include_tip = false, bool include_ticks = true, double stroke_width = 2.0,
                  double unit_size = 1.0, const std::vector<double>& numbers_with_elongated_ticks = {},
                  bool exclude_origin_tick = false);
// Manim's NumberLine.__init__ with its keyword arguments: centred on the middle of the range, ticks, tip (added before the
// ticks), rotation about the centre, then the numbers. Submobjects: [tip], [ticks], [numbers]; attrs "ticks" / "numbers" /
// "tip" hold the index of each part.
// What else a DecimalNumber of a line is made with: label_constructor and the rarer keys of decimal_number_config
struct NumberStyle {
    int mob_class = 0;  // label_constructor / mob_class: 0 MathTex, 1 Tex, 2 Text
    bool background_rectangle = false, has_fill_color = false, has_stroke_color = false;
    double digit_buff = 0.001, unit_buff = 0, fill_opacity = 1, stroke_width = 0, stroke_opacity = 1;
    Color fill_color{1, 1, 1, 1}, stroke_color{1, 1, 1, 1};
};
struct NumberLineOptions {
    double x_min = -7, x_max = 7, x_step = 1;
    double length = -1, unit_size = 1;  // length <= 0: None
    bool include_ticks = true, include_tip = false, include_numbers = false, exclude_origin_tick = false;
    double tick_size = 0.1, longer_tick_multiple = 2, stroke_width = 2.0;
    double stroke_opacity = 1;  // of the line itself: ticks, tip and numbers are made without it
    bool has_fill_color = false;  // fill_color= / fill_opacity= of the line, which its ticks and its tip follow
    Color fill_color{1, 1, 1, 1};
    double fill_opacity = 0;
    std::vector<double> numbers_with_elongated_ticks;
    double rotation = 0, tip_width = 0.35, tip_height = 0.35;
    std::string tip_shape;
    Color color{1, 1, 1, 1};
    // numbers
    double font_size = 36, line_to_number_buff = 0.25;
    Vec3 label_direction = DOWN;
    std::vector<double> numbers_to_exclude, numbers_to_include;
    bool has_numbers_to_include = false;
    int num_decimal_places = -1;  // -1: from the step
    // the other keys of decimal_number_config: what every number of the line is made with
    bool number_include_sign = false, number_group_with_commas = true, number_show_ellipsis = false, has_number_color = false;
    std::string number_unit;
    Color number_color{1, 1, 1, 1};
    NumberStyle number_style;
    // scaling=: LinearBase(scale_factor) (scale_base 0) or LogBase(base, custom_labels) (scale.py). The x_range stays the
    // positions on the line; the values (ticks, numbers, n2p) are scaling.function of them.
    double scale_base = 0, scale_factor = 1;
    bool scale_custom_labels = false;
};
MobPtr NumberLine(const NumberLineOptions& o);
// NumberLine._decimal_places_from_step for a step that is not a whole number: the decimals of Python's str(step)
// (0.25 -> 2, PI / 2 -> 16, 2.5e-05 -> 5: what follows the point of "2.5e-05"); 0 for a whole number
int decimal_places_from_step(double step);
// scale.py: LinearBase.function(v) = scale_factor * v; LogBase.function(v) = base ** v (scale_base > 0), inverse_function(v) =
// v / scale_factor or log(v) / log(base) (which raises for v <= 0, like Manim).
bool number_line_add_custom_labels(VMobject& line, int unit_decimal_places = 0);
double scale_function(double base, double factor, double u);
double scale_inverse(double base, double factor, double v);
double axis_function(const VMobject& axis, double u);  // the scaling of a NumberLine (from its attrs)
double axis_inverse(const VMobject& axis, double v);
// NumberLine.add_ticks(): a new group of ticks from the options (number_line_options(line) when the line was built earlier).
void number_line_add_ticks(VMobject& line, const NumberLineOptions& o);
void number_line_match_fill(VMobject& line);  // the ticks and the tip take the fill the line has now
MobPtr number_line_tick(const VMobject& line, double x, double size);  // NumberLine.get_tick(x, size)
// NumberLine.add_numbers(x_values, excluding, font_size): x_values nullptr means every tick, excluding nullptr the line's
// numbers_to_exclude. Adds the group to the line (a second call makes a second group, like Manim) and returns it.
MobPtr number_line_add_numbers(VMobject& line, const std::vector<double>* x_values = nullptr, const std::vector<double>* excluding = nullptr,
                               double font_size = -1, int num_decimal_places = -1, const std::string& unit = "", const Vec3* direction = nullptr,
                               double buff = -1,  // direction / buff: those of get_number_mobject (null / negative: the line's)
                               const std::function<void(NumberLineOptions&)>& more = nullptr);  // the other keywords, merged over the line's
// The options a number line was built with are stored in its attrs ("nl_*"); this reads them back.
NumberLineOptions number_line_options(const VMobject& line);
MobPtr UnitInterval(double unit_size = 10);
MobPtr UnitInterval(const NumberLineOptions& o);
MobPtr Axes(std::vector<double> x_range = {-7, 7, 1}, std::vector<double> y_range = {-4, 4, 1},
            double x_length = 12, double y_length = 6, bool tips = true, int tips_y = -1);
// Axes.__init__: the axes are number lines made from the two option sets (the y axis carries rotation 90 degrees).
MobPtr Axes(const NumberLineOptions& x, const NumberLineOptions& y);
MobPtr NumberPlane(std::vector<double> x_range = {-7.111111111111111, 7.111111111111111, 1},
                   std::vector<double> y_range = {-4, 4, 1}, double x_length = -1, double y_length = -1);
// NumberPlane.__init__: axes from the option sets (x_length / y_length of the options; <= 0 means unit size 1), background
// lines in `background` style, every faded_line_ratio-th line unfaded (the others take the faded style).
struct PlaneLineStyle {
    Color color; double width = 2, opacity = 1;
    // set_style(**style) changes the given keys only (faded_line_style={"stroke_color": GREEN} keeps the width 4 of Line), and
    // takes the fill and sheen keys and a colour list too
    bool has_color = true, has_width = true, has_opacity = true, has_sheen_direction = false;
    std::vector<Color> colors, fill_colors;  // stroke_color with more than one colour (a gradient); fill_color
    double fill_opacity = -1, sheen_factor = 0;  // -1 / 0: not given
    Vec3 sheen_direction;
    void apply(VMobject& lines) const;  // lines.set_style(**style)
    PlaneLineStyle halved() const;      // the default faded_line_style: every number of the style times 0.5
};
struct NumberPlaneOptions {
    NumberLineOptions x, y;
    PlaneLineStyle background, faded;  // BLUE_D, width 2 / the same with width 1 and opacity 0.5
    int faded_line_ratio = 1;
    NumberPlaneOptions();
};
MobPtr NumberPlane(const NumberPlaneOptions& o);
// Text's per-range styling (Manim's t2c / t2f / t2g / t2s / t2w / gradient, disable_ligatures, tab_width). A key is a word (every
// occurrence is styled) or a "[start:end]" slice of characters.
struct TextOptions {
    Color color{1, 1, 1, 1};  // the colour of the characters no setting covers
    bool disable_ligatures = false;
    int tab_width = 4;
    double height = -1, width = -1;  // Text(height=, width=): sizes the text instead of the 0.05 scale; <= 0 means None
    bool should_center = true;
    int pixel_width = 1920;  // config.pixel_width: Pango wraps a piece of text that is wider than this many points
    std::vector<std::pair<std::string, Color>> t2c;
    std::vector<std::pair<std::string, std::string>> t2f, t2s, t2w;
    std::vector<std::pair<std::string, std::vector<Color>>> t2g;
    std::vector<Color> gradient;
    bool is_default() const {
        return color.r == 1 && color.g == 1 && color.b == 1 && color.a == 1 && !disable_ligatures && tab_width == 4 && height <= 0 && width <= 0 && should_center && t2c.empty() &&
               t2f.empty() && t2s.empty() && t2w.empty() && t2g.empty() && gradient.empty() && pixel_width == 1920;
    }
    std::string key() const {
        std::string k = color.to_hex() + (disable_ligatures ? "L" : "-") + std::to_string(tab_width) + "|" + std::to_string(height) + "|" + std::to_string(width) + (should_center ? "C" : "-") + std::to_string(pixel_width);
        for (auto& e : t2c) k += "\1c" + e.first + "\2" + e.second.to_hex();
        for (auto& e : t2f) k += "\1f" + e.first + "\2" + e.second;
        for (auto& e : t2s) k += "\1s" + e.first + "\2" + e.second;
        for (auto& e : t2w) k += "\1w" + e.first + "\2" + e.second;
        for (auto& e : t2g) { k += "\1g" + e.first; for (auto& c : e.second) k += "\2" + c.to_hex(); }
        for (auto& c : gradient) k += "\1G" + c.to_hex();
        return k;
    }
};
// line_spacing == -1 is Manim's default; the unit of the other values is the font size (lines 1 + line_spacing apart).
MobPtr Text(const std::string& text, double font_size = 48, const std::string& font = "",
            const std::string& weight = "NORMAL", const std::string& slant = "NORMAL", double line_spacing = -1,
            const TextOptions& opts = TextOptions());
// Pango markup (<b>, <i>, <span foreground="...">, <sub>...) plus Manim's <gradient from="..." to="..."> tag.
// line_spacing < 0: Manim's default. Throws std::runtime_error when the markup is not valid.
MobPtr MarkupText(const std::string& text, double font_size = 48, const std::string& font = "", const std::string& weight = "NORMAL",
                  const std::string& slant = "NORMAL", const Color& color = Color{1, 1, 1, 1}, bool justify = false,
                  double line_spacing = -1, const std::vector<Color>& gradient = {},
                  double height = -1, double width = -1, bool should_center = true, bool disable_ligatures = false);
// A PNG, JPEG, GIF or BMP file as a mobject (Manim's ImageMobject). Throws when the file cannot be read.
MobPtr ImageMobject(const std::string& file_name, double scale_to_resolution = 1080, bool invert = false, const std::string& image_mode = "RGBA");
// An ImageMobject from premultiplied BGRA pixels (ImageMobject(np.uint8([[...]])))
MobPtr ImageMobjectFromData(std::shared_ptr<const ImageData> data, double scale_to_resolution = 1080);
MobPtr SurroundingRectangle(const VMobject& m, double buff = 0.1, double corner_radius = 0);
// What SurroundingRectangle / BackgroundRectangle hand on to RoundedRectangle: a list of corner radii, Rectangle's grid steps
struct RectangleExtras { std::vector<double> corner_radius; bool radius_is_list = false; double grid_xstep = 0, grid_ystep = 0; };
MobPtr SurroundingRectangle(const VMobject& m, double buff_x, double buff_y, double corner_radius, const RectangleExtras* extras = nullptr);  // buff=(x, y)
MobPtr BackgroundRectangle(const VMobject& m, double buff = 0, double fill_opacity = 0.75);
MobPtr BackgroundRectangle(const VMobject& m, double buff_x, double buff_y, double fill_opacity, double corner_radius, const RectangleExtras* extras = nullptr);
MobPtr Underline(const VMobject& m, double buff = 0.1);
MobPtr ArcBetweenPoints(const Vec3& start, const Vec3& end, double angle = TAU / 4, int num_components = 9);
MobPtr CurvedArrow(const Vec3& start, const Vec3& end, double angle = TAU / 4, bool double_ended = false, double tip_length = 0.35,
                   const std::string& tip_shape = "", const std::string& tip_shape_start = "",
                   const std::function<void(VMobject&)>& tip_style = nullptr, int num_components = 9);
MobPtr Cross(const VMobject* m, double stroke_width = 6, double scale_factor = 1);

// The angle of the arc with this radius through both points (Manim's ArcBetweenPoints(radius=...)).
double arc_angle_for_radius(const Vec3& start, const Vec3& end, double radius, double fallback_angle);
MobPtr AnnularSector(double inner_radius = 1, double outer_radius = 2, double angle = TAU / 4, double start_angle = 0);
MobPtr AnnotationDot(const Vec3& point = ORIGIN, double radius = 0.08 * 1.3, double stroke_width = 5, int num_components = 9);
MobPtr CubicBezier(const Vec3& start_anchor, const Vec3& start_handle, const Vec3& end_handle, const Vec3& end_anchor);
// radius != 0 overrides the angle
// arc_config: (angle, radius) of each arc (radius 0 = none), what ArcBetweenPoints gets from the dicts of arc_config
MobPtr ArcPolygon(const std::vector<Vec3>& vertices, double angle = PI / 4, double radius = 0,
                  const std::vector<std::pair<double, double>>* arc_config = nullptr, const std::vector<int>* num_components = nullptr);
MobPtr Polygram(const std::vector<std::vector<Vec3>>& vertex_groups);
// Centre, radius, start angle and (signed) angle of a mobject whose points lie on a circle (Arc, ArcBetweenPoints).
bool arc_parameters(const VMobject& arc, Vec3& center, double& radius, double& start_angle, double& angle);
MobPtr ArcPolygonFromArcs(const std::vector<MobPtr>& arcs);
MobPtr TangentialArc(const VMobject& line1, const VMobject& line2, double radius, double corner1 = 1, double corner2 = 1,
                      int num_components = 9);
MobPtr ArcBrace(const VMobject& arc, const Vec3& direction = RIGHT, double buff = 0.2, double sharpness = 2);
MobPtr CurvesAsSubmobjects(const VMobject& vmobject);
// function: a Python lambda (see expr.h). t_range: [min, max] or [min, max, step] (step 0.01 by default).
MobPtr ParametricFunction(const std::string& function, const std::vector<double>& t_range = {0, 1}, bool use_smoothing = true,
                          const std::vector<double>& discontinuities = {}, double dt = 1e-8, double scale_base = 0, double scale_factor = 1);
// The same from a C++ function (Axes.plot); the result keeps it in `curve`.
MobPtr ParametricCurve(const std::function<Vec3(double)>& function, const std::vector<double>& t_range = {0, 1}, bool use_smoothing = true,
                       const std::vector<double>& discontinuities = {}, double dt = 1e-8, double scale_base = 0, double scale_factor = 1);
MobPtr FunctionGraph(const std::string& function, const std::vector<double>& x_range = {}, bool use_smoothing = true,
                     const std::vector<double>& discontinuities = {}, double dt = 1e-8);
MobPtr VectorizedPoint(const Vec3& location = ORIGIN, double artificial_width = 0.01, double artificial_height = 0.01);
MobPtr RegularPolygram(int num_vertices, int density = 2, double radius = 1, double start_angle = -1e9);
// tolerance: QuickHull's; a point nearer to the hull than this is not a vertex of it.
MobPtr ConvexHull(const std::vector<Vec3>& points, double tolerance = 1e-5);
MobPtr Cutout(const VMobject& main_shape, const std::vector<MobPtr>& holes);
MobPtr ScreenRectangle(double aspect_ratio = 16.0 / 9.0, double height = 4);
MobPtr FullScreenRectangle(double aspect_ratio = 16.0 / 9.0, double height = 4);
MobPtr TangentLine(const VMobject& vmob, double alpha, double length = 1, double d_alpha = 1e-6, double buff = 0, double path_arc = 0);
MobPtr Elbow(double width = 0.2, double angle = 0);
// Start and end of a line-like mobject; an arrow ends at the point of its tip, like Manim's get_start / get_end.
void line_ends(const VMobject& line, Vec3& start, Vec3& end);
// radius < 0: Manim's automatic radius. dot_radius < 0: radius / 10.
// radius / dot_radius / length NaN: Manim's None (its default rule)
MobPtr Angle(const VMobject& line1, const VMobject& line2, double radius = std::nan(""), double quadrant1 = 1, double quadrant2 = 1,
             bool other_angle = false, bool dot = false, double dot_radius = std::nan(""), double dot_distance = 0.55,
             const Color& dot_color = Color{1, 1, 1, 1}, bool elbow = false);
MobPtr RightAngle(const VMobject& line1, const VMobject& line2, double length = std::nan(""), double quadrant1 = 1, double quadrant2 = 1);
// tip_index receives the index of the point at the tip (Manim's Brace.get_tip is that point).
MobPtr Brace(const VMobject& mobject, const Vec3& direction = DOWN, double buff = 0.2, double sharpness = 2,
             size_t* tip_index = nullptr);
MobPtr BraceBetweenPoints(const Vec3& point_1, const Vec3& point_2, const Vec3& direction = ORIGIN, double buff = 0.2,
                          double sharpness = 2);
MobPtr DashedVMobject(const VMobject& vmobject, int num_dashes = 15, double dashed_ratio = 0.5, double dash_offset = 0,
                      bool equal_lengths = true);
// Points (4 per cubic curve) of an SVG path string with the commands M L H V C Z in either case.
std::vector<Vec3> svg_path_points(const std::string& d, const double* matrix = nullptr);  // matrix: a b c d e f of the transform

}  // namespace mc
