#pragma once
// VMobject: a vectorised mobject made of cubic Bezier curves, mirroring Manim CE.
// Points are stored like Manim: every 4 points (anchor, handle, handle, anchor)
// form one cubic curve; a new subpath starts whenever a curve's first point is
// not equal to the previous curve's last point.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "math.h"

namespace mc {

class VMobject;
// Typst._refresh_svg_stroke_widths (tex.cpp): the weight of the lines Typst drew follows the size of the mobject after every scale.
void typst_refresh_strokes(VMobject& m);
using MobPtr = std::shared_ptr<VMobject>;
struct GraphInfo;  // graphing.h: what a Graph / DiGraph needs to find its vertices and edges again

// Pixels of an ImageMobject: premultiplied BGRA rows (Cairo's ARGB32).
struct ImageData {
    int width = 0, height = 0;
    std::vector<unsigned char> pixels;
};

class VMobject : public std::enable_shared_from_this<VMobject> {
public:
    std::string type_name = "VMobject";
    std::map<std::string, double> attrs;  // per-class values that methods need later (DecimalNumber: number, places...)
    std::string attr_text;                // (DecimalNumber: its unit)
    std::shared_ptr<VMobject> saved_state;  // save_state() / restore()
    std::shared_ptr<VMobject> target;       // generate_target() / MoveToTarget
    // Stroke colour by position (Manim's color_using_background_image, used by StreamLines): replaces stroke_color.
    std::shared_ptr<const std::function<Color(const Vec3&)>> color_field;
    // ImageMobject: the picture drawn into the parallelogram points[0] (upper left), points[1] (upper right),
    // points[2] (lower left). fill_opacity is its opacity; no path is drawn.
    std::shared_ptr<const ImageData> image;
    // ZoomedScene's display (ImageMobjectFromCamera): the renderer fills `image` with what is inside this frame mobject
    std::shared_ptr<VMobject> view_of;
    std::shared_ptr<const GraphInfo> graph_info;  // Graph / DiGraph: vertex names and edge pairs (submobjects: vertices, then edges)
    // Attributes that hold mobjects outside the family (Variable.tracker): copied with the mobject, never drawn or measured
    std::map<std::string, std::shared_ptr<VMobject>> hidden_parts;
    std::vector<std::string> dict_keys;        // VDict: the key of every submobject (parallel to submobjects; "" for none)
    std::vector<std::string> updater_sources;  // the text of each updater, for remove_updater
    // add_updater: called for every frame of a play / wait while the mobject is in the scene (dt: seconds since the last frame)
    std::vector<std::shared_ptr<const std::function<void(VMobject& self, double dt)>>> updaters;
    bool updating_suspended = false;
    std::vector<std::pair<std::string, std::vector<int>>> tex_matches;  // MathTex / Tex: each string and isolated substring with its glyphs (attrs "tex_glyph")
    std::string tex_string;  // MathTex / Tex and their parts: the LaTeX source (TransformMatchingTex matches on it)
    std::vector<Vec3> points;
    std::vector<MobPtr> submobjects;

    Color fill_color{1, 1, 1, 1};
    Color stroke_color{1, 1, 1, 1};
    double fill_opacity = 0.0;
    double stroke_opacity = 1.0;
    double stroke_width = 4.0;
    Color background_stroke_color{0, 0, 0, 1};
    double background_stroke_width = 0.0;
    double background_stroke_opacity = 1.0;
    double z_index = 0;
    // Text glyphs and other filled outlines with holes use the even-odd rule.
    bool even_odd_fill = false;
    // 3D scenes (ThreeDCamera): shaded by the light source and sorted by depth; drawn unprojected (fixed_in_frame) or
    // only moved to its projected centre (fixed_orientation). The fixed flags are set on the mobject that was passed to
    // add_fixed_..._mobjects and hold for its family.
    bool shade_in_3d = false, fixed_in_frame = false, fixed_orientation = false;
    // add_fixed_orientation_mobjects(use_static_center_func=True / center_func=...): the centre it stays at (else get_center() live)
    bool has_fixed_center = false;
    Vec3 fixed_center{0, 0, 0};
    // PMobject (PointCloudDot): every point is drawn as a square of stroke_width pixels in the stroke colour.
    bool point_cloud = false;
    std::vector<Color> point_colors;  // PMobject.rgbas: one colour (with alpha) per point; empty = stroke_color for every point
    // Mobjects that change with time (AnimatedBoundary): called by evaluate() with the time the mobject has been
    // in the scene. Must only depend on that time and on the mobjects it captured.
    std::shared_ptr<const std::function<void(VMobject& self, double time)>> time_updater;
    // A colour list (Manim's set_color([BLUE, GREEN])): fill and stroke are a linear gradient from the lower right to
    // the upper left of the mobject (sheen_direction UL), in place of fill_color / stroke_color.
    std::vector<Color> fill_gradient;
    std::vector<double> stroke_opacities;  // stroke_opacity=[0, 1]: one opacity per colour row (generate_rgbas_array); with 2+ entries the stroke is a gradient
    std::vector<Color> stroke_gradient;  // the same for the stroke (Manim keeps fill_rgbas and stroke_rgbas apart)
    // LineJointType / CapStyleType of Manim (constants.py): 0 AUTO, then ROUND 1, BEVEL 2, MITER 3 / ROUND 1, BUTT 2, SQUARE 3
    int joint_type = 0, cap_style = 0;
    // A graph made by a coordinate system (Axes.plot): t -> point (attrs t_min, t_max) and x -> y.
    std::shared_ptr<const std::function<Vec3(double)>> curve;
    std::shared_ptr<const std::function<double(double)>> underlying_function;
    double sheen_factor = 0;            // Manim's set_sheen: a second colour, brighter by this much
    Vec3 sheen_direction = {-1, 1, 0};  // set_sheen_direction (UL): where the second colour is
    std::vector<Vec3> gradient_points;  // ThreeDAxes: start and end of the gradient (the corners of the axis)
    std::vector<Color> background_stroke_gradient;  // set_background_stroke(color=[RED, BLUE]): the rows of background_stroke_rgbas
    std::vector<double> fill_opacities;  // set_fill(opacity=[0.2, 1]): one opacity per colour row, as stroke_opacities
    // Manim's fill_rgbas / stroke_rgbas / background_stroke_rgbas: one row per colour, the alpha is the opacity of the row
    // (generate_rgbas_array: one colour and a sheen factor are two rows). set_*: the rows back into the fields above.
    std::vector<Color> fill_rgbas() const;
    std::vector<Color> stroke_rgbas(bool background = false) const;
    void set_fill_rgbas(const std::vector<Color>& rows, bool keep_equal_rows = false);
    void set_stroke_rgbas(const std::vector<Color>& rows, bool background = false, bool keep_equal_rows = false);
    // update_rgbas_array, as set_fill / set_stroke / set_background_stroke call it on one mobject (an empty list: None)
    void update_fill_rgbas(const std::vector<Color>& colors, const std::vector<double>& opacities);
    void update_stroke_rgbas(const std::vector<Color>& colors, const std::vector<double>& opacities, bool background = false);
    VMobject& set_sheen(double factor, const Vec3* direction = nullptr, bool family = true);

    VMobject() = default;
    virtual ~VMobject() = default;
    static MobPtr make(const std::string& type = "VMobject");

    MobPtr copy() const;  // deep copy of the whole family
    void become(const VMobject& other);  // the whole state of a copy of `other` (the engine's own resets)
    void become_aligned(VMobject& other);  // Manim's Mobject.become: aligned structure, then points and colours member by member

    // ---- family ----
    void add(const MobPtr& m) { submobjects.push_back(m); }
    std::vector<VMobject*> family();
    std::vector<const VMobject*> family() const;
    std::vector<VMobject*> family_with_points();
    std::vector<const VMobject*> family_with_points() const;

    // ---- points ----
    bool has_points() const { return !points.empty(); }
    size_t num_curves() const { return points.size() / 4; }
    void clear_points() { points.clear(); }
    void start_new_path(const Vec3& p);
    void add_line_to(const Vec3& p);
    void add_cubic(const Vec3& a, const Vec3& h1, const Vec3& h2, const Vec3& b);
    void set_points_as_corners(const std::vector<Vec3>& corners);
    void close_path();
    // Manim's path-building methods (vectorized_mobject.py:796-1112); they throw like Manim when there is nothing to continue
    bool has_new_path_started() const { return points.size() % 4 == 1; }
    bool is_closed() const;
    void add_cubic_bezier_curve_to(const Vec3& h1, const Vec3& h2, const Vec3& anchor);
    void add_quadratic_bezier_curve_to(const Vec3& handle, const Vec3& anchor);
    void add_smooth_curve_to(const std::vector<Vec3>& pts);  // 1 point (anchor) or 2 (handle, anchor)
    void add_points_as_corners(const std::vector<Vec3>& corners);
    void add_line_to_checked(const Vec3& p);                 // add_line_to that throws without points
    // camera = true: the split uses the 2D relative tolerance of Camera.set_cairo_context_path (consider_points_equals_2d)
    std::vector<std::vector<Vec3>> subpaths(bool camera = false) const;
    static bool subpath_closed(const std::vector<Vec3>& sp, bool camera = false);
    Vec3 point_from_proportion(double alpha) const;
    Vec3 start_point() const;
    Vec3 end_point() const;
    double arc_length() const;
    double nth_curve_length(size_t n) const;           // get_nth_curve_length (9 chords)
    double proportion_from_point(const Vec3& p) const;  // throws when the point is not on the curve
    void reverse_points();                      // VMobject.reverse_direction
    Vec3 center_of_mass() const;                // mean of all points of the family

    // ---- geometry (whole family) ----
    void apply_points(const std::function<Vec3(const Vec3&)>& f);
    // anchors_only: Manim's get_points_defining_boundary, used for centres, edges and corners.
    // Widths and heights are measured over every point, handles included.
    bool bounding_box(Vec3& lo, Vec3& hi, bool anchors_only = false) const;
    // False for what is a plain Mobject in Manim (Group, Mobject, images, point clouds): its box counts every point, handles
    // included (Mobject.get_points_defining_boundary), and its apply_function maps every point directly.
    bool is_vmobject() const { return !(point_cloud || image || type_name == "Group" || type_name == "Mobject" || type_name == "PGroup"); }
    Vec3 get_center() const;
    Vec3 get_critical_point(const Vec3& direction) const;
    double width() const;
    double height() const;
    VMobject& shift(const Vec3& v);
    VMobject& move_to(const Vec3& p);
    VMobject& scale(double factor);
    VMobject& scale(double factor, const Vec3& about);
    VMobject& stretch(double factor, int dim);
    VMobject& stretch_to_fit(double size, int dim);
    VMobject& rotate(double angle, const Vec3& axis = OUT);
    VMobject& rotate(double angle, const Vec3& axis, const Vec3& about);
    VMobject& next_to(const VMobject& other, const Vec3& dir, double buff = 0.25);
    VMobject& to_edge(const Vec3& dir, double buff = 0.5);
    VMobject& flip(const Vec3& axis = UP);

    // ---- style (whole family) ----
    void tint_image(const Color& c, double alpha = -1);  // ImageMobject.set_color: the pixels take this colour (the alpha stays)
    VMobject& set_color(const Color& c);
    VMobject& set_fill(const Color& c, double opacity = -1);
    VMobject& set_fill_opacity(double o);
    VMobject& set_stroke(const Color& c, double width = -1, double opacity = -1);
    VMobject& set_stroke_width(double w);
    VMobject& set_opacity(double o);
    VMobject& fade(double darkness);
    void match_style(const VMobject& other);  // this node only
    void copy_style(const VMobject& other);   // the style as it is, as a copy has it (match_style goes through set_style)
    void match_style_family(const VMobject& other);  // VMobject.match_style(family=True): recursive, submobject lists paired
    Color get_color() const;

    // ---- animation support (Manim algorithms) ----
    // exact: Manim's own result (no padding with degenerate curves up to the source's curve count; the engine's animations pad)
    void pointwise_become_partial(const VMobject& src, double a, double b, bool exact = true);  // exact: only the needed curves, like Manim (no padding)
    void insert_n_curves(int n);
    // Manim's VMobject.apply_function: maps every point; handles are pulled to 1% of their distance first.
    void apply_function(const std::function<Vec3(const Vec3&)>& f, double handle_factor = 0.01);
    void make_jagged();                       // change_anchor_mode("jagged"): handles at 1/3 and 2/3 between the anchors
    void change_anchor_mode(bool smooth);
    void make_smooth();  // Manim's change_anchor_mode("smooth"): a spline through the anchors of every subpath, family-wide
    static std::vector<Vec3> insert_n_curves_to_point_list(int n, const std::vector<Vec3>& pts);
    void align_points(VMobject& other);
    void align_data(VMobject& other);           // submobject counts + points, recursive
    // Mobject.become's align_data(mobject, skip_point_alignment=True): the flag is not handed down, so only the two top
    // objects keep their points; their parts get as many parts and curves as for a Transform, in both objects
    void align_submobjects(VMobject& other);    // top-level submobject counts only
    void interpolate(const VMobject& a, const VMobject& b, double t,
                     const std::function<Vec3(const Vec3&, const Vec3&, double)>& path = nullptr);
    void interpolate_style(const VMobject& a, const VMobject& b, double t);

    // Mobject.align_data exactly (become() uses it; registered as the methods of the same names)
    void align_data_for_become(VMobject& other, bool skip_point_alignment);
    void push_self_into_submobjects();
    void add_n_more_submobjects(int n);
private:
    void null_point_align(VMobject& other);
    MobPtr get_point_mobject() const;
};

// Creates a group (no points of its own).
MobPtr VGroup(const std::vector<MobPtr>& mobs = {});

// Interpolation along a circular arc, like manim.utils.paths.path_along_arc.
std::function<Vec3(const Vec3&, const Vec3&, double)> path_along_arc(double arc_angle, const Vec3& axis = OUT);
// manim.utils.paths.spiral_path
std::function<Vec3(const Vec3&, const Vec3&, double)> spiral_path(double angle, const Vec3& axis = OUT);
// manim.utils.paths.path_along_circles with one centre for every point
std::function<Vec3(const Vec3&, const Vec3&, double)> path_along_circles(double arc_angle, const Vec3& center, const Vec3& axis = OUT);
size_t path_point_index();  // which point of the member VMobject::interpolate has the path function move (path_arc_centers with one centre per point)

}  // namespace mc
