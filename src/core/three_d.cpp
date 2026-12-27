#include "three_d.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "geometry.h"
#include "graphing.h"

namespace mc {

MobPtr ThreeDVMobject() {
    auto m = VMobject::make("ThreeDVMobject");
    m->shade_in_3d = true;
    return m;
}

MobPtr Surface(const std::function<Vec3(double, double)>& func, const SurfaceConfig& config) {
    SurfaceConfig c = config;
    if (c.u_range.empty()) c.u_range = {0, 1};
    if (c.v_range.empty()) c.v_range = {0, 1};
    if (c.u_resolution < 0) c.u_resolution = c.v_resolution = 32;
    if (c.u_range.size() < 2 || c.v_range.size() < 2) throw std::runtime_error("Surface: u_range and v_range need two numbers");
    int nu = std::max(1, c.u_resolution), nv = std::max(1, c.v_resolution);
    auto g = VMobject::make("Surface");
    g->fill_color = c.fill_color; g->fill_opacity = c.fill_opacity;
    g->stroke_color = c.stroke_color; g->stroke_width = c.stroke_width; g->stroke_opacity = c.stroke_opacity;
    auto at = [](const std::vector<double>& r, int i, int n) { return r[0] + (r[1] - r[0]) * i / n; };
    for (int i = 0; i < nu; ++i)
        for (int j = 0; j < nv; ++j) {
            double u1 = at(c.u_range, i, nu), u2 = at(c.u_range, i + 1, nu), v1 = at(c.v_range, j, nv), v2 = at(c.v_range, j + 1, nv);
            auto face = ThreeDVMobject();
            face->set_points_as_corners({{u1, v1, 0}, {u2, v1, 0}, {u2, v2, 0}, {u1, v2, 0}, {u1, v1, 0}});
            face->fill_color = c.checkerboard_colors.empty() ? c.fill_color : c.checkerboard_colors[(size_t)(i + j) % c.checkerboard_colors.size()];
            face->attrs["u_index"] = i; face->attrs["v_index"] = j;  // for set_fill_by_checkerboard
            face->fill_opacity = c.fill_opacity;
            face->stroke_color = c.stroke_color; face->stroke_width = c.stroke_width; face->stroke_opacity = c.stroke_opacity;
            g->add(face);
        }
    g->apply_function([&](const Vec3& p) { return func(p.x, p.y); }, 1e-5);
    if (c.should_make_jagged) g->make_jagged();
    return g;
}

MobPtr Sphere(const Vec3& center, double radius, SurfaceConfig c) {
    if (c.u_resolution < 0) { c.u_resolution = 24; c.v_resolution = 12; }
    if (c.u_range.empty()) c.u_range = {0, TAU};
    if (c.v_range.empty()) c.v_range = {0, PI};
    auto m = Surface([radius](double u, double v) { return Vec3(std::cos(u) * std::sin(v), std::sin(u) * std::sin(v), -std::cos(v)) * radius; }, c);
    m->type_name = "Sphere";
    m->shift(center);
    return m;
}

MobPtr Dot3D(const Vec3& point, double radius, const Color& color, int u_res, int v_res, const SurfaceConfig* style) {
    SurfaceConfig c = style ? *style : SurfaceConfig();
    c.u_range = {0, TAU}; c.v_range = {0, PI};
    c.u_resolution = u_res; c.v_resolution = v_res;
    auto m = Sphere(point, radius, c);
    m->type_name = "Dot3D";
    m->set_color(color);
    return m;
}

// manim.utils.space_ops.z_to_vector applied to a point
static Vec3 z_to_vector(const Vec3& vect, const Vec3& p) {
    Vec3 az = vect.normalized(), ay = az.cross(RIGHT).normalized(), ax = ay.cross(az);
    if (ay.norm() == 0) { ax = UP.cross(az).normalized(); ay = -ax.cross(az); }
    return ax * p.x + ay * p.y + az * p.z;
}

MobPtr Cube(double side, double fill_opacity, const Color& fill_color, double stroke_width) {
    auto g = VMobject::make("Cube");
    for (const Vec3& vect : {IN, OUT, LEFT, RIGHT, UP, DOWN}) {
        auto face = Square(side);
        face->shade_in_3d = true;
        face->joint_type = 2;  // LineJointType.BEVEL (three_dimensions.py:583)
        face->flip();
        face->shift(OUT * (side / 2));
        face->apply_points([&](const Vec3& p) { return z_to_vector(vect, p); });
        g->add(face);
    }
    g->set_fill(fill_color, fill_opacity);
    g->set_stroke_width(stroke_width);
    return g;
}

MobPtr Prism(const Vec3& d, double fill_opacity, const Color& fill_color, double stroke_width) {
    auto g = Cube(2, fill_opacity, fill_color, stroke_width);
    g->type_name = "Prism";
    g->stretch_to_fit(d.x, 0); g->stretch_to_fit(d.y, 1); g->stretch_to_fit(d.z, 2);
    return g;
}

// Cone / Cylinder._rotate_to_direction
static void rotate_to_direction(VMobject& m, const Vec3& d) {
    double r = d.norm(), theta = r > 0 ? std::acos(d.z / r) : 0, phi;
    if (d.x == 0) phi = d.y == 0 ? 0 : (d.y < 0 ? PI / 2 + PI : PI / 2);
    else phi = std::atan(d.y / d.x);
    if (d.x < 0) phi += PI;
    double old_theta = m.attrs.count("cur_theta") ? m.attrs["cur_theta"] : 0, old_phi = m.attrs.count("cur_phi") ? m.attrs["cur_phi"] : 0;
    if (old_phi != 0) m.rotate(-old_phi, OUT, ORIGIN);  // undo the old rotation (in reverse order)
    if (old_theta != 0) m.rotate(-old_theta, UP, ORIGIN);
    m.rotate(theta, UP, ORIGIN);
    m.rotate(phi, OUT, ORIGIN);
    m.attrs["cur_theta"] = theta;  // _current_theta / _current_phi
    m.attrs["cur_phi"] = phi;
    m.attrs["dir_x"] = d.x; m.attrs["dir_y"] = d.y; m.attrs["dir_z"] = d.z;  // self.direction (get_direction)
}

void set_direction(VMobject& solid, const Vec3& direction) { rotate_to_direction(solid, direction); }

static MobPtr base_circle(double radius, const Color& color, double opacity, bool shade) {
    auto c = Circle(radius);
    c->stroke_color = c->fill_color = color;
    c->fill_opacity = opacity;
    c->stroke_width = 0;
    c->shade_in_3d = shade;
    return c;
}

MobPtr Cone(double base_radius, double height, const Vec3& direction, bool show_base, std::vector<double> v_range, double u_min,
            SurfaceConfig c) {
    if (height == 0) throw std::runtime_error("Cone: height must not be 0");
    double theta = PI - std::atan(base_radius / height);
    c.u_range = {u_min, std::sqrt(base_radius * base_radius + height * height)};
    c.v_range = v_range;
    if (c.u_resolution < 0) c.u_resolution = c.v_resolution = 32;
    auto m = Surface([theta](double u, double v) { return Vec3(u * std::sin(theta) * std::cos(v), u * std::sin(theta) * std::sin(v), u * std::cos(theta)); }, c);
    m->type_name = "Cone";
    Vec3 start = IN * height;
    m->add(VectorizedPoint(start));
    m->add(VectorizedPoint(start + direction * (direction.norm() * height)));  // as in Manim, which multiplies by the norm
    if (show_base) {  // not shaded in Manim
        auto base = base_circle(base_radius, c.fill_color, c.fill_opacity, false);
        base->shift(IN * height);
        m->add(base);
    }
    rotate_to_direction(*m, direction);
    return m;
}

MobPtr Cylinder(double radius, double height, const Vec3& direction, std::vector<double> v_range, bool show_ends, SurfaceConfig c) {
    c.u_range = {-height / 2, height / 2};
    c.v_range = v_range;
    if (c.u_resolution < 0) c.u_resolution = c.v_resolution = 24;
    auto m = Surface([radius](double u, double v) { return Vec3(radius * std::cos(v), radius * std::sin(v), u); }, c);
    m->type_name = "Cylinder";
    if (show_ends)
        for (double u : {c.u_range[1], c.u_range[0]}) {
            auto base = base_circle(radius, c.fill_color, c.fill_opacity, true);
            base->shift(IN * u);
            m->add(base);
        }
    rotate_to_direction(*m, direction);
    return m;
}

MobPtr Line3D(const Vec3& start, const Vec3& end, double thickness, const Color* color, int resolution, const SurfaceConfig* style, int u_resolution) {
    Vec3 vect = end - start;
    SurfaceConfig c = style ? *style : SurfaceConfig();
    c.u_resolution = u_resolution; c.v_resolution = resolution;
    auto m = Cylinder(thickness, vect.norm(), vect.normalized(), {0, TAU}, true, c);
    m->type_name = "Line3D";
    // Line3D.get_start / get_end return the attributes start / end, which transforms do not move
    for (auto [k, val] : std::initializer_list<std::pair<const char*, double>>{{"start_x", start.x}, {"start_y", start.y}, {"start_z", start.z},
                                                                                {"end_x", end.x}, {"end_y", end.y}, {"end_z", end.z}})
        m->attrs[k] = val;
    m->shift((start + end) * 0.5);
    if (color) m->set_color(*color);
    return m;
}

MobPtr Arrow3D(const Vec3& start, const Vec3& end, double thickness, double height, double base_radius, const Color& color, int resolution,
               const SurfaceConfig* style, int u_resolution) {
    Vec3 direction = (end - start).normalized();
    auto m = Line3D(start, end - direction * height, thickness, nullptr, resolution, style, u_resolution);
    m->type_name = "Arrow3D";
    SurfaceConfig c = style ? *style : SurfaceConfig();
    c.checkerboard_colors.clear();
    c.u_resolution = -1;
    // set_start_and_end_attrs(start, end - height * direction) recomputes self.direction from the shortened vector: the cone
    // of an arrow shorter than its tip points backwards
    Vec3 cone_dir = (end - direction * height - start).normalized();
    auto cone = Cone(base_radius, height, cone_dir, false, {0, TAU}, 0, c);
    cone->shift(end);
    m->add(VectorizedPoint(end));
    m->add(cone);
    m->set_color(color);
    return m;
}

MobPtr Torus(double R, double r, SurfaceConfig c) {
    if (c.u_resolution < 0) c.u_resolution = c.v_resolution = 24;
    if (c.u_range.empty()) c.u_range = {0, TAU};
    if (c.v_range.empty()) c.v_range = {0, TAU};
    auto m = Surface([R, r](double u, double v) { return Vec3(std::cos(u), std::sin(u), 0) * (R - r * std::cos(v)) - OUT * (r * std::sin(v)); }, c);
    m->type_name = "Torus";
    return m;
}

// ------------------------------------------------------------------ polyhedra
MobPtr Polyhedron(const std::vector<Vec3>& coords, const std::vector<std::vector<int>>& faces_list, const PolyhedronStyle* style) {
    auto g = VMobject::make("Polyhedron");
    g->attrs["is_polyhedron"] = 1;  // .faces is submobject 0, .graph submobject 1
    auto faces = VMobject::make("VGroup");
    std::set<std::pair<int, int>> edges;
    std::vector<std::pair<int, int>> edge_order;
    for (auto& f : faces_list) {
        std::vector<Vec3> pts;
        for (size_t k = 0; k < f.size(); ++k) {
            if (f[k] < 0 || (size_t)f[k] >= coords.size()) throw std::runtime_error("Polyhedron: a face names a vertex that does not exist");
            pts.push_back(coords[(size_t)f[k]]);
            std::pair<int, int> e{f[k], f[(k + 1) % f.size()]};
            if (edges.insert(e).second) edge_order.push_back(e);  // Graph.edges is keyed by the ordered pair: (u, v) and (v, u) are two lines
        }
        if (pts.size() < 3) throw std::runtime_error("Polyhedron: a face needs at least three vertices");
        auto face = Polygon(pts);
        face->fill_color = face->stroke_color;
        face->fill_opacity = 0.5;
        face->shade_in_3d = true;
        if (style && style->faces) style->faces(*face);  // faces_config
        faces->add(face);
    }
    auto graph = VMobject::make("Graph");
    for (auto& p : coords) {
        double radius = style && style->vertex_radius > 0 ? style->vertex_radius : 0.08;
        auto d = style && style->flat_vertices ? Dot(ORIGIN, radius) : Dot3D(ORIGIN, radius);
        d->move_to(p);
        if (style && style->vertices) style->vertices(*d);  // graph_config vertex_config
        graph->add(d);
    }
    for (auto& e : edge_order) {
        auto l = Line(coords[(size_t)e.first], coords[(size_t)e.second]);
        l->stroke_opacity = 0;
        l->z_index = -1;
        if (style && style->edges) style->edges(*l);  // graph_config edge_config
        graph->add(l);
    }
    g->add(faces);
    g->add(graph);
    // Graph.update_edges, the updater of the graph: every edge is the straight line between the centres of its two vertex dots
    auto edge_pairs = std::make_shared<const std::vector<std::pair<int, int>>>(edge_order);
    const size_t n_vertices = coords.size();
    graph->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([edge_pairs, n_vertices](VMobject& self, double) {
        if (self.submobjects.size() != n_vertices + edge_pairs->size()) return;
        for (size_t k = 0; k < edge_pairs->size(); ++k) {
            const auto& e = (*edge_pairs)[k];
            self.submobjects[n_vertices + k]->points =
                Line(self.submobjects[(size_t)e.first]->get_center(), self.submobjects[(size_t)e.second]->get_center())->points;
        }
    }));
    graph->updater_sources.resize(graph->updaters.size());
    // add_updater(self.update_faces): the faces are rebuilt from the centres of the vertex dots (faces.match_points(new_faces))
    auto face_lists = std::make_shared<const std::vector<std::vector<int>>>(faces_list);
    g->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([face_lists](VMobject& self, double) {
        if (self.submobjects.size() < 2) return;
        auto& fs = self.submobjects[0]->submobjects;
        auto& verts = self.submobjects[1]->submobjects;
        for (size_t i = 0; i < face_lists->size() && i < fs.size(); ++i) {
            std::vector<Vec3> pts;
            for (int k : (*face_lists)[i]) {
                if (k < 0 || (size_t)k >= verts.size()) return;
                pts.push_back(verts[(size_t)k]->get_center());
            }
            fs[i]->points = Polygon(pts)->points;
        }
    }));
    g->updater_sources.resize(g->updaters.size());
    return g;
}

static MobPtr named(MobPtr m, const char* name) { m->type_name = name; return m; }

MobPtr Tetrahedron(double e, const PolyhedronStyle* style) {
    double u = e * std::sqrt(2.0) / 4;
    return named(Polyhedron({{u, u, u}, {u, -u, -u}, {-u, u, -u}, {-u, -u, u}}, {{0, 1, 2}, {3, 0, 2}, {0, 1, 3}, {3, 1, 2}}, style), "Tetrahedron");
}

MobPtr Octahedron(double e, const PolyhedronStyle* style) {
    double u = e * std::sqrt(2.0) / 2;
    return named(Polyhedron({{u, 0, 0}, {-u, 0, 0}, {0, u, 0}, {0, -u, 0}, {0, 0, u}, {0, 0, -u}},
                            {{2, 4, 1}, {0, 4, 2}, {4, 3, 0}, {1, 3, 4}, {3, 5, 0}, {1, 5, 3}, {2, 5, 1}, {0, 5, 2}}, style), "Octahedron");
}

MobPtr Icosahedron(double e, const PolyhedronStyle* style) {
    double a = e * ((1 + std::sqrt(5.0)) / 4), b = e * 0.5;
    return named(Polyhedron({{0, b, a}, {0, -b, a}, {0, b, -a}, {0, -b, -a}, {b, a, 0}, {b, -a, 0}, {-b, a, 0}, {-b, -a, 0},
                             {a, 0, b}, {a, 0, -b}, {-a, 0, b}, {-a, 0, -b}},
                            {{1, 8, 0}, {1, 5, 7}, {8, 5, 1}, {7, 3, 5}, {5, 9, 3}, {8, 9, 5}, {3, 2, 9}, {9, 4, 2}, {8, 4, 9}, {0, 4, 8},
                             {6, 4, 0}, {6, 2, 4}, {11, 2, 6}, {3, 11, 2}, {0, 6, 10}, {10, 1, 0}, {10, 7, 1}, {11, 7, 3}, {10, 11, 7}, {10, 11, 6}}, style),
                 "Icosahedron");
}

MobPtr Dodecahedron(double e, const PolyhedronStyle* style) {
    double a = e * ((1 + std::sqrt(5.0)) / 4), b = e * ((3 + std::sqrt(5.0)) / 4), c = e * 0.5;
    return named(Polyhedron({{a, a, a}, {a, a, -a}, {a, -a, a}, {a, -a, -a}, {-a, a, a}, {-a, a, -a}, {-a, -a, a}, {-a, -a, -a},
                             {0, c, b}, {0, c, -b}, {0, -c, -b}, {0, -c, b}, {c, b, 0}, {-c, b, 0}, {c, -b, 0}, {-c, -b, 0},
                             {b, 0, c}, {-b, 0, c}, {b, 0, -c}, {-b, 0, -c}},
                            {{18, 16, 0, 12, 1}, {3, 18, 16, 2, 14}, {3, 10, 9, 1, 18}, {1, 9, 5, 13, 12}, {0, 8, 4, 13, 12}, {2, 16, 0, 8, 11},
                             {4, 17, 6, 11, 8}, {17, 19, 5, 13, 4}, {19, 7, 15, 6, 17}, {6, 15, 14, 2, 11}, {19, 5, 9, 10, 7}, {7, 10, 3, 14, 15}}, style),
                 "Dodecahedron");
}

MobPtr ConvexHull3D(const std::vector<Vec3>& pts, double tol, const PolyhedronStyle* style) {
    size_t n = pts.size();
    if (n < 4) throw std::runtime_error("ConvexHull3D needs at least four points");
    if (n > 150) throw std::runtime_error("ConvexHull3D: more than 150 points are not supported");
    Vec3 centre;
    for (auto& p : pts) centre += p / (double)n;
    // Every plane through three points that has all the others on one side is a side of the hull. The points in it are
    // put in order around it and cut into triangles, which is what Manim's QuickHull returns.
    std::vector<std::vector<int>> faces;
    std::set<std::vector<int>> seen;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            for (size_t k = j + 1; k < n; ++k) {
                Vec3 normal = (pts[j] - pts[i]).cross(pts[k] - pts[i]);
                if (normal.norm() < 1e-12) continue;
                normal = normal.normalized();
                bool pos = false, neg = false;
                std::vector<int> in_plane;
                for (size_t q = 0; q < n && !(pos && neg); ++q) {
                    double d = normal.dot(pts[q] - pts[i]);
                    if (d > tol) pos = true; else if (d < -tol) neg = true; else in_plane.push_back((int)q);
                }
                if (pos && neg) continue;
                if (!pos && !neg) throw std::runtime_error("ConvexHull3D: the points lie in one plane");
                if (!seen.insert(in_plane).second) continue;
                if (pos) normal = -normal;  // outwards
                Vec3 mid;
                for (int q : in_plane) mid += pts[(size_t)q] / (double)in_plane.size();
                Vec3 ex = (pts[(size_t)in_plane[0]] - mid).normalized(), ey = normal.cross(ex);
                std::vector<std::pair<double, int>> around;
                for (int q : in_plane) {
                    Vec3 d = pts[(size_t)q] - mid;
                    if (d.norm() > tol) around.push_back({std::atan2(d.dot(ey), d.dot(ex)), q});
                }
                std::sort(around.begin(), around.end());
                // drop the points that are inside the side or on one of its edges
                std::vector<int> ring;
                for (auto& a : around) ring.push_back(a.second);
                for (bool changed = true; changed && ring.size() > 3;) {
                    changed = false;
                    for (size_t r = 0; r < ring.size(); ++r) {
                        const Vec3 &a = pts[(size_t)ring[(r + ring.size() - 1) % ring.size()]], &b = pts[(size_t)ring[r]], &c = pts[(size_t)ring[(r + 1) % ring.size()]];
                        if ((b - a).cross(c - b).dot(normal) <= 1e-12) { ring.erase(ring.begin() + (long long)r); changed = true; break; }
                    }
                }
                for (size_t r = 1; r + 1 < ring.size(); ++r) faces.push_back({ring[0], ring[r], ring[r + 1]});
            }
    if (faces.empty()) throw std::runtime_error("ConvexHull3D: no hull found");
    // Like Manim, only the corners of the hull become vertices.
    std::map<int, int> index;
    std::vector<Vec3> vertices;
    for (auto& f : faces)
        for (int& q : f) {
            auto it = index.find(q);
            if (it == index.end()) { it = index.emplace(q, (int)vertices.size()).first; vertices.push_back(pts[(size_t)q]); }
            q = it->second;
        }
    return named(Polyhedron(vertices, faces, style), "ConvexHull3D");
}

// ------------------------------------------------------------------ ThreeDAxes
static double origin_of(double lo, double hi) { return lo > 0 ? lo : hi < 0 ? hi : 0; }

MobPtr ThreeDAxes(std::vector<double> xr, std::vector<double> yr, std::vector<double> zr, double xl, double yl, double zl, bool tips,
                  int pieces) {
    while (xr.size() < 3) xr.push_back(1);
    while (yr.size() < 3) yr.push_back(1);
    while (zr.size() < 3) zr.push_back(1);
    NumberLineOptions xo, yo, zo;
    xo.x_min = xr[0]; xo.x_max = xr[1]; xo.x_step = xr[2]; xo.length = xl; xo.include_tip = tips; xo.exclude_origin_tick = true;
    xo.numbers_to_exclude = {0};
    yo = xo;
    yo.x_min = yr[0]; yo.x_max = yr[1]; yo.x_step = yr[2]; yo.length = yl; yo.rotation = PI / 2; yo.label_direction = LEFT;
    zo = xo;
    zo.x_min = zr[0]; zo.x_max = zr[1]; zo.x_step = zr[2]; zo.length = zl;
    return ThreeDAxes(xo, yo, zo, pieces);
}

MobPtr ThreeDAxes(const NumberLineOptions& xo, const NumberLineOptions& yo, const NumberLineOptions& zo, int pieces, const Vec3& z_normal,
                  const Vec3& light_source) {
    auto g = Axes(xo, yo);
    g->type_name = "ThreeDAxes";
    // z_axis = self._create_axis(z_range, z_axis_config, z_length), then rotated about its origin value
    auto z = NumberLine(zo);
    double lo = scale_function(zo.scale_base, zo.scale_factor, zo.x_min), hi = scale_function(zo.scale_base, zo.scale_factor, zo.x_max);
    double z_value = origin_of(std::min(lo, hi), std::max(lo, hi));
    z->shift(number_to_point(*z, z_value) * -1.0);
    Vec3 z_origin = number_to_point(*z, z_value);
    z->rotate(-PI / 2, UP, z_origin);                                  // rotate_about_number(z_origin, -PI / 2, UP)
    z->rotate(std::atan2(z_normal.y, z_normal.x), OUT, number_to_point(*z, z_value));  // angle_of_vector(z_normal)
    z->shift(number_to_point(*z, z_value) * -1.0);
    double xlo = scale_function(xo.scale_base, xo.scale_factor, xo.x_min), xhi = scale_function(xo.scale_base, xo.scale_factor, xo.x_max);
    z->shift(number_to_point(*g->submobjects[0], origin_of(std::min(xlo, xhi), std::max(xlo, xhi))));
    g->add(z);
    for (auto& axis : g->submobjects) {
        if (pieces > 0 && axis->points.size() >= 4) {
            auto group = VMobject::make("VGroup");
            for (int i = 0; i < pieces; ++i) {
                auto piece = std::make_shared<VMobject>(*axis);
                piece->submobjects.clear();
                piece->pointwise_become_partial(*axis, i / (double)pieces, (i + 1) / (double)pieces);
                group->add(piece);
            }
            axis->add(group);
        }
        axis->stroke_width = 0;
        // _set_axis_shading: a sheen along the axis, between its corners towards and away from the light
        Vec3 away = axis->get_critical_point(light_source * -1.0), towards = axis->get_critical_point(light_source);
        axis->attrs["sheen_light_x"] = light_source.x;  // the renderer asks the axis for its edge centres again when it draws
        axis->attrs["sheen_light_y"] = light_source.y;
        axis->attrs["sheen_light_z"] = light_source.z;
        const Color line = axis->stroke_color, inside = axis->fill_color;
        const bool drawn = axis->has_points();
        for (auto* m : axis->family()) {
            m->shade_in_3d = true;
            // set_sheen() of the axis gives its whole family its stroke and fill colour: the numbers get the axis' colour
            if (drawn && m != axis.get()) { m->set_stroke(line); m->set_fill(inside); }
            if (!m->has_points()) continue;
            m->sheen_factor = 0.2;
            m->gradient_points = {away, towards};
            if (is_arrow_tip(*m)) m->stroke_width = 2;
        }
    }
    return g;
}

}  // namespace mc
