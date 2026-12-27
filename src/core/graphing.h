#pragma once
// Manim's graphing classes that are built from other mobjects (PolarPlane, BarChart, SampleSpace), vector fields,
// ImplicitFunction and the boolean operations.
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "geometry.h"
#include "mobject.h"
#include "tex.h"

namespace mc {

// manim.utils.color.color_gradient: n colours spread over the reference colours.
std::vector<Color> color_gradient(const std::vector<Color>& reference, size_t n);

struct PolarConfig {
    double radius_max = 4, size = -1, radius_step = 1, azimuth_step = -1;  // -1: Manim's default
    std::string azimuth_units = "PI radians";  // "PI radians", "TAU radians", "degrees", "gradians" or "" (None)
    bool azimuth_compact_fraction = true;
    double azimuth_offset = 0;
    std::string azimuth_direction = "CCW";
    double azimuth_label_buff = 0.1, azimuth_label_font_size = 24;
    int faded_line_ratio = 1;
    // radius_config (merged over Manim's defaults: width 2, no ticks, no tip, SMALL_BUFF, DL, font 24), background_line_style and
    // faded_line_style (default: the background style with its numbers halved)
    NumberLineOptions radius;
    PlaneLineStyle background, faded;
    bool has_faded = false;
    bool int_range = false;  // radius_max and radius_step are both ints in the script: the numbers have no decimal places
    std::function<void(NumberLineOptions&, int)> configure;  // x_axis_config (0) / y_axis_config (1), applied over radius_config
    PolarConfig();
};
MobPtr PolarPlane(const PolarConfig& c = PolarConfig());
// PolarPlane.get_radian_label(number, font_size)
MobPtr polar_get_radian_label(const VMobject& plane, double number, double font_size = 24);
// PolarPlane.add_coordinates(r_values, a_values): radius numbers on the x axis and the angles around the plane (null: the defaults).
// False for other mobjects.
bool polar_add_coordinates(VMobject& plane, const std::vector<double>* r_values = nullptr, const std::vector<double>* a_values = nullptr);

// y_range: empty, [min, max] or [min, max, step]. x_length / y_length <= 0: Manim's default.
MobPtr BarChart(const std::vector<double>& values, const std::vector<std::string>& bar_names = {}, std::vector<double> y_range = {},
                double x_length = -1, double y_length = -1, const std::vector<Color>& bar_colors = {}, double bar_width = 0.6,
                double bar_fill_opacity = 0.7, double bar_stroke_width = 3,
                const std::function<void(NumberLineOptions&, int)>& configure = nullptr,  // configure(options, 0 / 1): x_axis_config / y_axis_config
                const std::vector<bool>& float_values = {}, bool float_step = false);  // which values (the step of y_range) are Python floats: str(2.0) is "2.0"

// BarChart.change_bar_values / get_bar_labels (the chart keeps its values and measures in attrs)
void bar_chart_change_values(VMobject& chart, const std::vector<double>& values, bool update_colors = true, const std::vector<bool>& float_values = {});
MobPtr bar_chart_labels(const VMobject& chart, const Color* color = nullptr, double font_size = 24, double buff = 0.25, const std::string& constructor = "Tex",
                        const std::function<MobPtr(const std::string&)>& make = nullptr);  // make: label_constructor=lambda s: Text(s, ...)
MobPtr SampleSpace(double height = 3, double width = 3);
// SampleSpace.divide_horizontally (dim 1) / divide_vertically (dim 0)
void sample_space_divide(VMobject& space, std::vector<double> p_list, int dim, const std::vector<Color>& colors, const Vec3& vect);
void sample_space_add_title(VMobject& space, const std::string& title, double buff = 0.25);
MobPtr sample_space_braces_and_labels(VMobject& space, bool horizontal, const std::vector<std::string>& labels, const Vec3& direction,
                                      double buff = 0.1, double label_scale = 1);
void sample_space_add_braces_and_labels(VMobject& space);

struct FieldConfig {
    std::string func;                 // lambda pos: vector
    bool single_color = false;
    Color color;
    std::string color_scheme;         // lambda vec: number; empty = the length of the vector
    double min_color_scheme_value = 0, max_color_scheme_value = 2;
    std::vector<Color> colors;        // empty: BLUE_E, GREEN, YELLOW, RED
    std::vector<double> x_range, y_range;  // empty: the frame; [min, max] or [min, max, step]
    std::vector<double> z_range;           // empty: no third dimension (unless three_dimensions: then the y range)
    bool three_dimensions = false;
    std::string vector_config;             // ArrowVectorField(vector_config={...}): the text (part of the cache key) ...
    std::function<MobPtr(const Vec3&)> make_vector;  // ... and the Vector it makes for an output (null: Vector(output))
    std::string length_func;          // lambda norm: length; empty = 0.45 * sigmoid(norm)
    double opacity = 1;
    // StreamLines
    double noise_factor = -1, dt = 0.05, virtual_time = 3, padding = 3, stroke_width = 1;
    int n_repeats = 1, max_anchors_per_line = 100;
};
MobPtr ArrowVectorField(const FieldConfig& c);
MobPtr StreamLines(const FieldConfig& c);
MobPtr field_get_vector(const VMobject& field, const Vec3& point);  // ArrowVectorField.get_vector(point)

// func: lambda x, y: number. The curve func(x, y) = 0, found like Manim does (the isosurfaces package).
// scaling: {x base, x factor, y base, y factor} of scale_function, applied to the arguments of func (plot_implicit_curve on scaled axes)
MobPtr ImplicitFunction(const std::string& func, std::vector<double> x_range = {}, std::vector<double> y_range = {},
                        int min_depth = 5, int max_quads = 1500, bool use_smoothing = true, const std::array<double, 4>& scaling = {0, 1, 0, 1});

// manim.utils.polylabel: the point inside the polygon (rings: outline and holes) that is farthest from its edges.
Vec3 polylabel(const std::vector<std::vector<Vec3>>& rings, double precision = 0.01, double* radius = nullptr);
// A Polygram with a Label at its pole of inaccessibility.
MobPtr LabeledPolygram(const std::vector<std::vector<Vec3>>& vertex_groups, const std::string& label, double precision = 0.01);
MobPtr LabeledPolygram(const std::vector<std::vector<Vec3>>& vertex_groups, const LabelConfig& label, double precision = 0.01);  // attrs pole_x/y, radius

// Graph / DiGraph: dots joined by lines (arrows when directed).
using GraphKwargs = std::map<std::string, std::string>;  // keyword arguments of a Dot / Line, the values as Python text
struct GraphConfig {
    std::vector<std::string> vertices;
    std::vector<std::pair<std::string, std::string>> edges;
    bool labels = false, directed = false;
    // "circular", "kamada_kawai", "partite", "planar", "random", "shell", "spectral", "spiral", "spring", "tree"
    std::string layout = "spring";
    std::vector<std::pair<std::string, Vec3>> positions;  // a layout given as a dict: used instead of `layout`
    double layout_scale = 2;
    std::vector<double> layout_scale_pair;  // layout_scale=(3, 1.5): one factor per direction (nan: None); empty: the number above
    // layout_config (nlist, rotate, seed, resolution, equidistant, vertex_spacing, orientation, ...), partitions, root_vertex
    GraphKwargs layout_config;
    std::vector<std::vector<std::string>> partitions;
    std::string root_vertex;
    bool has_root_vertex = false;
    // labels={v: MathTex("a")}: the text of a label per vertex (constructor: MathTex, Tex or Text); label_fill_color of the default ones
    std::map<std::string, std::array<std::string, 3>> label_mobjects;  // vertex -> (constructor, text, colour or "")
    std::vector<std::pair<std::string, MobPtr>> label_built;  // any other label, made already: labels={v: Text("a", font="Arial").scale(2)}
    Color label_fill_color{0, 0, 0, 1};
    // vertex_config / edge_config: the keys that are not a vertex / edge apply to all (default_*), the others to one
    GraphKwargs default_vertex_config, default_edge_config, default_tip_config;
    std::map<std::string, GraphKwargs> vertex_config;
    std::map<std::pair<std::string, std::string>, GraphKwargs> edge_config, tip_config;
    // vertex_type=Square / edge_type=DashedLine (empty: Dot / Line): `make` builds vertex_type(**kwargs) or, with the two ends,
    // edge_type(start=, end=, **kwargs). vertex_mobjects={v: mobject}: used instead of vertex_type(...)
    std::string vertex_type, edge_type;
    std::function<MobPtr(const std::string& type, const GraphKwargs& kwargs, const Vec3* start, const Vec3* end)> make;
    std::vector<std::pair<std::string, MobPtr>> vertex_mobjects;
};
// Everything a built graph needs to be addressed again: its vertices are the first submobjects, then the edges.
struct GraphInfo {
    bool directed = false;
    int part = 0;  // 0: the graph; 1: the group g.vertices; 2: the group g.edges
    std::vector<std::string> vertices;
    std::vector<std::pair<std::string, std::string>> edges;
    // The submobject of every vertex / edge (g.add(...) appends, so after add_vertices the order is not vertices, then edges);
    // empty: the order a built graph has. `total`: how many submobjects the graph had when this was written (0: not recorded).
    std::vector<size_t> vertex_slot, edge_slot;
    size_t total = 0;
    std::shared_ptr<const GraphConfig> config;  // the defaults a later add_vertices / add_edges / change_layout starts from
};
MobPtr Graph(const GraphConfig& c);
// A vertex as the key Manim has for it: 1 + 1 is "2", 'a' is "a", the tuple (0,1) is "(0, 1)" (GraphConfig and GraphInfo hold these)
std::string graph_key_name(const std::string& text);
// Graph.add_vertices / add_edges / remove_vertices / remove_edges / change_layout on a built graph, in place like Manim's methods.
// For add_vertices `c` holds vertices, positions (a layout dict), labels, label_fill_color, label_mobjects, vertex_config; for add_edges
// edges, edge_config and the same options for the vertices it has to make; for change_layout the layout fields.
// Each returns what Manim returns (the new mobjects: vertices, then edges; the removed ones: edges, then the vertex).
struct GraphNewVertex { std::string name; Vec3 position; MobPtr mobject; };
std::vector<GraphNewVertex> graph_create_vertices(const VMobject& g, const GraphConfig& c);  // GenericGraph._create_vertices
MobPtr graph_attach_vertex(VMobject& g, const GraphNewVertex& v);                            // GenericGraph._add_created_vertex
std::vector<MobPtr> graph_add_vertices(VMobject& g, const GraphConfig& c);
std::vector<MobPtr> graph_add_edges(VMobject& g, const GraphConfig& c);
std::vector<MobPtr> graph_remove_vertices(VMobject& g, const std::vector<std::string>& vertices);
std::vector<MobPtr> graph_remove_edges(VMobject& g, const std::vector<std::pair<std::string, std::string>>& edges);
void graph_change_layout(VMobject& g, const GraphConfig& c);
// Graph.__getitem__ (key: a vertex name, or "(u, v)" for an edge), g.vertices / g.edges. Throws like Manim for an unknown key;
// nullptr when `g` is not a graph.
MobPtr graph_item(const VMobject& g, const std::string& key);
MobPtr graph_member(const MobPtr& g, const std::string& member);
// Graph.update_edges: the edges follow the vertices (runs as an updater of the graph at every frame).
void graph_update_edges(VMobject& g);

// Manim's logo: three shapes and the double stroke M (ManimBanner before expand()).
MobPtr ManimBanner(bool dark_theme = true);
// The letters "anim" of a banner, sized and placed next to its M as ManimBanner.expand() does (invisible).
// scale_factor receives how much the banner has been scaled since it was built.
MobPtr ManimBannerAnim(const VMobject& banner, double* scale_factor = nullptr);

// A disc of points (PMobject), drawn as pixels.
MobPtr PointCloudDot(const Vec3& center = ORIGIN, double radius = 2, double stroke_width = 2, double density = 10,
                     const Color& color = Color{1, 1, 0, 1});

// Coloured strokes that keep running around a mobject. `time_updater` draws the state after a given time.
struct BoundaryConfig {
    std::vector<Color> colors;  // empty: BLUE_D, BLUE_B, BLUE_E, GREY_BROWN
    double max_stroke_width = 3, cycle_rate = 0.5;
    bool back_and_forth = true;
    std::string draw_rate_func = "smooth", fade_rate_func = "smooth";
};
MobPtr AnimatedBoundary(const MobPtr& vmobject, const BoundaryConfig& c = {});

// The path a point has taken: one sample per frame. dissipating_time > 0 drops the oldest part.
MobPtr TracedPath(const std::vector<Vec3>& samples, double stroke_width = 2, const Color& stroke_color = Color{1, 1, 1, 1},
                  double dissipating_time = 0, double fps = 30);

// op: "Union", "Intersection" (any number of shapes), "Difference", "Exclusion" (two shapes).
MobPtr BooleanOperation(const std::string& op, const std::vector<const VMobject*>& shapes);

// ---- coordinate systems: Axes, ThreeDAxes, NumberPlane, ComplexPlane, PolarPlane, NumberLine
// The axis of dimension dim (0 x, 1 y, 2 z); a NumberLine is its own x axis. nullptr when there is none.
const VMobject* axis_of(const VMobject& cs, int dim);
Vec3 number_to_point(const VMobject& line, double x);      // NumberLine.n2p
double point_to_number(const VMobject& line, const Vec3& p);  // NumberLine.p2n
// c2p; a coordinate left out (NaN) adds nothing: c2p(a) is a point of the x axis even when the y range excludes 0.
Vec3 coords_to_point(const VMobject& cs, double x, double y = std::nan(""), double z = std::nan(""));
Vec3 point_to_coords(const VMobject& cs, const Vec3& p);                        // p2c
// The point of a graph made by axes_plot at x (Manim's input_to_graph_point / i2gp).
Vec3 input_to_graph_point(const VMobject& cs, double x, const VMobject& graph);
// Mobject.shift_onto_screen
void shift_onto_screen(VMobject& m, double buff = 0.5);

// Axes.plot and its relatives. x_range: empty, [min, max] or [min, max, step].
MobPtr axes_plot(const MobPtr& cs, const std::function<double(double)>& f, const std::vector<double>& x_range = {}, bool use_smoothing = true,
                 const std::vector<double>& discontinuities = {}, double dt = 1e-8);
MobPtr axes_plot_parametric(const MobPtr& cs, const std::string& function, const std::vector<double>& t_range = {0, 1}, bool use_smoothing = true,
                            const std::vector<double>& discontinuities = {}, double dt = 1e-8);
MobPtr axes_plot_polar(const MobPtr& cs, const std::string& r_func, const std::vector<double>& theta_range = {}, bool use_smoothing = true,
                       const std::vector<double>& discontinuities = {}, double dt = 1e-8);
MobPtr axes_plot_implicit(const VMobject& cs, const std::string& func, int min_depth = 5, int max_quads = 1500, bool use_smoothing = true);
MobPtr axes_plot_line_graph(const VMobject& cs, const std::vector<double>& x, const std::vector<double>& y, const std::vector<double>& z,
                            const Color& line_color, bool add_vertex_dots = true, double vertex_dot_radius = 0.08);
// CoordinateSystem.angle_of_tangent(x, graph, dx) (slope_of_tangent is its tangent)
double angle_of_tangent(const VMobject& graph, double x, double dx = 1e-8);
MobPtr axes_plot_derivative(const MobPtr& cs, const VMobject& graph, const std::vector<double>& x_range = {}, bool use_smoothing = true,
                            const std::vector<double>& discontinuities = {}, double dt = 1e-8);
MobPtr axes_plot_antiderivative(const MobPtr& cs, const VMobject& graph, double y_intercept = 0, int samples = 50, const std::vector<double>& x_range = {},
                                bool use_smoothing = true, const std::vector<double>& discontinuities = {}, double dt = 1e-8);
// colors: one colour, or several for a gradient. bounded: the area between two graphs.
MobPtr axes_get_area(const VMobject& cs, const VMobject& graph, const std::vector<double>& x_range, const std::vector<Color>& colors,
                     double opacity = 0.3, const VMobject* bounded = nullptr);
struct RiemannConfig {
    std::vector<double> x_range;
    double dx = 0.1;
    std::string input_sample_type = "left";
    double stroke_width = 1;
    Color stroke_color{0, 0, 0, 1};
    double fill_opacity = 1;
    std::vector<Color> colors;  // empty: BLUE, GREEN
    bool show_signed_area = true, blend = false;
    double width_scale_factor = 1.001;
};
MobPtr axes_riemann_rectangles(const VMobject& cs, const VMobject& graph, const RiemannConfig& c, const VMobject* bounded = nullptr);
// label: the mobject that is placed (MathTex(text) in Manim when a string is given). x_val: NaN = Manim's search from the right. color: nullptr = the colour of the graph.
MobPtr axes_graph_label(const VMobject& cs, const VMobject& graph, const MobPtr& label, double x_val, const Vec3& direction = RIGHT,
                        double buff = 0.25, const Color* color = nullptr, bool dot = false,
                        const std::function<MobPtr(const Vec3&)>& make_dot = nullptr);  // make_dot: Dot(point, **dot_config)
MobPtr axes_axis_label(const VMobject& cs, int dim, const MobPtr& label, const Vec3* edge = nullptr, const Vec3* direction = nullptr,
                       double buff = 0.1, const double* rotation = nullptr, const Vec3* rotation_axis = nullptr);
MobPtr axes_axis_labels(const VMobject& cs, const MobPtr& x_label, const MobPtr& y_label, const MobPtr& z_label = nullptr);
// index 0: the vertical line from the x axis, 1: the horizontal line from the y axis. dashed: DashedLine (Manim's default) or Line.
// line_config: dash_length / dashed_ratio (DashedLine), buff, path_arc
MobPtr axes_line_to_point(const VMobject& cs, int index, const Vec3& point, bool dashed = true, double dash_length = 0.05, double dashed_ratio = 0.5,
                          double buff = 0, double path_arc = 0);
// axis.get_projection(point): where the line of get_line_from_axis_to_point starts
Vec3 axes_axis_projection(const VMobject& cs, int index, const Vec3& point);
// `line`: makes the vertical line to a point (line_func / line_config of the call); without it the default one of axes_line_to_point
using AxisLineMaker = std::function<MobPtr(const Vec3&)>;
MobPtr axes_vertical_lines_to_graph(const VMobject& cs, const VMobject& graph, const std::vector<double>& x_range = {}, int num_lines = 20,
                                    const AxisLineMaker& line = nullptr);
MobPtr axes_T_label(const VMobject& cs, double x_val, const VMobject& graph, const MobPtr& label, const Color* label_color,
                    double triangle_size, const Color& triangle_color, const Color& line_color, bool dashed = false, const AxisLineMaker& line = nullptr);
struct SecantConfig {
    double dx = 0;  // 0: a tenth of the x range
    Color dx_line_color{1, 1, 0, 1}, secant_line_color = parse_color("GREEN");
    const Color* dy_line_color = nullptr;
    MobPtr dx_label, dy_label;  // null: none
    bool include_secant_line = true;
    double secant_line_length = 10;
};
MobPtr axes_secant_slope_group(const VMobject& cs, double x, const VMobject& graph, const SecantConfig& c);
// Axes / NumberPlane .add_coordinates(): numbers on both axes. False for other mobjects.
bool axes_add_coordinates(VMobject& cs);

// numpy.random.default_rng(seed): its 64-bit numbers, one after the other
std::function<uint64_t()> numpy_pcg64(uint32_t seed);
}  // namespace mc
