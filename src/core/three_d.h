#pragma once
// Manim's three-dimensional mobjects (manim.mobject.three_d): surfaces made of shaded faces, solids, polyhedra, ThreeDAxes.
// In an ordinary Scene they are drawn flat, as Manim does; a ThreeDScene (Camera3D) projects, sorts and shades them.
#include <functional>
#include <string>
#include <vector>

#include "geometry.h"
#include "mobject.h"

namespace mc {

struct SurfaceConfig {
    std::vector<double> u_range, v_range;       // empty: the default of the class (Surface: 0 to 1)
    int u_resolution = -1, v_resolution = -1;   // < 0: the default of the class (Surface: 32)
    Color fill_color = parse_color("BLUE_D");
    double fill_opacity = 1;
    std::vector<Color> checkerboard_colors{parse_color("BLUE_D"), parse_color("BLUE_E")};  // empty: checkerboard_colors=False
    Color stroke_color = parse_color("LIGHT_GREY");
    double stroke_width = 0.5, stroke_opacity = 1;
    bool should_make_jagged = false;            // make_jagged() after the function: straight edges
};
// One face per cell of the (u, v) grid, mapped by func(u, v).
MobPtr Surface(const std::function<Vec3(double, double)>& func, const SurfaceConfig& c = {});
MobPtr ThreeDVMobject();

// The configs of the solids only use the style fields (and the resolution where Manim takes one).
MobPtr Sphere(const Vec3& center = ORIGIN, double radius = 1, SurfaceConfig c = {});       // resolution < 0: (24, 12)
// style: the keyword arguments Manim hands on to Sphere / Surface (fill_opacity, stroke_width, checkerboard_colors...)
MobPtr Dot3D(const Vec3& point = ORIGIN, double radius = 0.08, const Color& color = Color{1, 1, 1, 1}, int u_res = 8, int v_res = 8,
             const SurfaceConfig* style = nullptr);
MobPtr Cube(double side_length = 2, double fill_opacity = 0.75, const Color& fill_color = parse_color("BLUE"), double stroke_width = 0);
MobPtr Prism(const Vec3& dimensions = Vec3(3, 2, 1), double fill_opacity = 0.75, const Color& fill_color = parse_color("BLUE"),
             double stroke_width = 0);
MobPtr Cone(double base_radius = 1, double height = 1, const Vec3& direction = OUT, bool show_base = false,
            std::vector<double> v_range = {0, TAU}, double u_min = 0, SurfaceConfig c = {});
MobPtr Cylinder(double radius = 1, double height = 2, const Vec3& direction = OUT, std::vector<double> v_range = {0, TAU},
                bool show_ends = true, SurfaceConfig c = {});                                // resolution < 0: (24, 24)
// style: the keyword arguments of the Cylinder (Line3D) and of the Cylinder and the Cone (Arrow3D)
MobPtr Line3D(const Vec3& start = LEFT, const Vec3& end = RIGHT, double thickness = 0.02, const Color* color = nullptr,
              int resolution = 24, const SurfaceConfig* style = nullptr, int u_resolution = 2);
MobPtr Arrow3D(const Vec3& start = LEFT, const Vec3& end = RIGHT, double thickness = 0.02, double height = 0.3,
               double base_radius = 0.08, const Color& color = Color{1, 1, 1, 1}, int resolution = 24, const SurfaceConfig* style = nullptr, int u_resolution = 2);
// Cone.set_direction / Cylinder.set_direction: undoes the stored rotation (attrs cur_theta / cur_phi) and applies the new one
void set_direction(VMobject& solid, const Vec3& direction);
MobPtr Torus(double major_radius = 3, double minor_radius = 1, SurfaceConfig c = {});       // resolution < 0: (24, 24)

// Faces (half transparent polygons) plus a Graph of Dot3D vertices with invisible edges.
// faces_config / graph_config: functions that style the faces, the vertex dots (radius: vertex_config radius) and the edge lines.
struct PolyhedronStyle {
    std::function<void(VMobject&)> faces, vertices, edges;
    double vertex_radius = -1;
    bool flat_vertices = false;  // graph_config vertex_type Dot (Polyhedron's default is Dot3D)
};
// Submobjects: [faces (a VGroup of polygons), graph (vertices, then edges)]; attrs is_polyhedron.
MobPtr Polyhedron(const std::vector<Vec3>& vertex_coords, const std::vector<std::vector<int>>& faces_list, const PolyhedronStyle* style = nullptr);
MobPtr Tetrahedron(double edge_length = 1, const PolyhedronStyle* style = nullptr);
MobPtr Octahedron(double edge_length = 1, const PolyhedronStyle* style = nullptr);
MobPtr Icosahedron(double edge_length = 1, const PolyhedronStyle* style = nullptr);
MobPtr Dodecahedron(double edge_length = 1, const PolyhedronStyle* style = nullptr);
// The convex hull of the points as a Polyhedron with triangular faces.
MobPtr ConvexHull3D(const std::vector<Vec3>& points, double tolerance = 1e-5, const PolyhedronStyle* style = nullptr);

MobPtr ThreeDAxes(std::vector<double> x_range = {-6, 6, 1}, std::vector<double> y_range = {-5, 5, 1},
                  std::vector<double> z_range = {-4, 4, 1}, double x_length = 10.5, double y_length = 10.5, double z_length = 6.5,
                  bool tips = true, int num_axis_pieces = 20);
// ThreeDAxes(axis_config=..., z_axis_config=..., z_normal=DOWN, light_source=9 * DOWN + 7 * LEFT + 10 * OUT): the three axes from their options
MobPtr ThreeDAxes(const NumberLineOptions& x, const NumberLineOptions& y, const NumberLineOptions& z, int num_axis_pieces = 20,
                  const Vec3& z_normal = DOWN, const Vec3& light_source = Vec3{-7, -9, 10});

}  // namespace mc
