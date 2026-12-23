#include "geometry.h"
#include <filesystem>
#include <regex>
#include "tex.h"
#include "graphing.h"

#include "expr.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <map>
#include <set>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <sstream>

namespace mc {

Color C(const std::string& s) { return parse_color(s); }

static void style_stroke(VMobject& m, const Color& c, double width = 4.0) {
    m.stroke_color = c; m.fill_color = c; m.stroke_width = width; m.fill_opacity = 0;
}
static void style_filled(VMobject& m, const Color& c) {
    m.stroke_color = c; m.fill_color = c; m.stroke_width = 0; m.fill_opacity = 1;
}

static double attr_or(const VMobject& m, const char* key, double fallback) {
    auto it = m.attrs.find(key);
    return it == m.attrs.end() ? fallback : it->second;
}

// Mobject.put_start_and_end_on: scale about the current start, rotate about the axis normal to both vectors, shift.
// The ends are the points of the tips (get_start / get_end); an Arrow scales through Arrow.scale (the tips keep their size).
void put_start_and_end_on(VMobject& m, const Vec3& start, const Vec3& end) {
    Vec3 cs, ce;
    line_ends(m, cs, ce);
    Vec3 cv = ce - cs, tv = end - start;
    if (cv.norm() < 1e-12) { m.shift(start - cs); return; }
    Vec3 cr = cv.cross(tv);
    Vec3 axis = cr.norm() < 1e-12 ? OUT : cr.normalized();
    double factor = tv.norm() / cv.norm();
    if (m.attrs.count("arrow")) arrow_scale(m, factor, &cs); else m.scale(factor, cs);
    m.rotate(std::atan2(cr.norm(), cv.dot(tv)), axis, cs);  // angle_between_vectors
    m.shift(start - cs);
}

MobPtr Arc(double radius, double start_angle, double angle, int n, const Vec3& c) {
    auto m = VMobject::make("Arc");
    n = std::max(n, 2);
    double dt = angle / (n - 1), factor = 4.0 / 3.0 * std::tan(dt / 4);  // arc.py:396: the handle length that fits a circle
    std::vector<Vec3> anchors, tangents;
    for (int i = 0; i < n; ++i) {
        double a = start_angle + angle * i / (n - 1);
        anchors.push_back({std::cos(a) * radius, std::sin(a) * radius, 0});
        tangents.push_back({-anchors.back().y, anchors.back().x, 0});
    }
    for (int i = 0; i + 1 < n; ++i)
        m->points.insert(m->points.end(), {anchors[i] + c, anchors[i] + tangents[i] * factor + c,
                                           anchors[i + 1] - tangents[i + 1] * factor + c, anchors[i + 1] + c});
    style_stroke(*m, C("WHITE"));
    m->attrs["arc_start_angle"] = start_angle; m->attrs["arc_angle"] = angle; m->attrs["arc_radius"] = radius;  // Arc.start_angle / angle / radius
    return m;
}

MobPtr Circle(double radius) {
    auto m = Arc(radius, 0, TAU, 9);
    m->type_name = "Circle";
    style_stroke(*m, C("RED"));
    return m;
}

MobPtr Dot(const Vec3& point, double radius) {
    auto m = Circle(radius);
    m->type_name = "Dot";
    style_filled(*m, C("WHITE"));
    m->shift(point);
    return m;
}

MobPtr Ellipse(double w, double h) {
    auto m = Circle(1);
    m->type_name = "Ellipse";
    m->stretch_to_fit(w, 0);
    m->stretch_to_fit(h, 1);
    return m;
}

MobPtr Annulus(double ri, double ro) {
    auto m = VMobject::make("Annulus");
    auto outer = Arc(ro, 0, TAU, 9), inner = Arc(ri, 0, TAU, 9);
    m->points = outer->points;
    m->points.insert(m->points.end(), inner->points.rbegin(), inner->points.rend());
    style_filled(*m, C("WHITE"));
    return m;
}

MobPtr Sector(double radius, double start_angle, double angle) {
    // Sector is AnnularSector(inner_radius=0, outer_radius=radius): the degenerate inner arc, a line to the outer arc, the reversed
    // outer arc and a line back (18 curves, starting at the centre)
    auto m = AnnularSector(0, radius, angle, start_angle);
    m->type_name = "Sector";
    return m;
}

MobPtr Polygon(const std::vector<Vec3>& v) {
    auto m = VMobject::make("Polygon");
    if (v.size() >= 2) {
        auto c = v;
        c.push_back(v.front());
        m->set_points_as_corners(c);
    }
    style_stroke(*m, C("BLUE"));
    return m;
}

MobPtr RegularPolygon(int n, double radius, double start_angle) {
    n = std::max(n, 3);
    if (start_angle < -1e8) start_angle = (n % 2) * 90 * DEGREES;
    std::vector<Vec3> v;
    for (int i = 0; i < n; ++i) {
        double a = start_angle + TAU * i / n;
        v.push_back({radius * std::cos(a), radius * std::sin(a), 0});
    }
    auto m = Polygon(v);
    m->type_name = "RegularPolygon";
    return m;
}

MobPtr Triangle(double radius, double start_angle) {
    auto m = RegularPolygon(3, radius, start_angle);
    m->type_name = "Triangle";
    return m;
}

MobPtr Rectangle(double w, double h, double grid_xstep, double grid_ystep) {
    auto m = Polygon({UR, UL, DL, DR});
    m->type_name = "Rectangle";
    m->stretch_to_fit(w, 0);
    m->stretch_to_fit(h, 1);
    style_stroke(*m, C("WHITE"));
    if (grid_xstep != 0 || grid_ystep != 0) {  // grid_lines: nested VGroups of Lines, from the second vertex (UL), as in Manim
        Vec3 v1 = m->points[4];  // v[1]: the start of the second curve
        auto lines = VGroup();
        lines->attrs["is_grid_lines"] = 1;
        if (grid_xstep != 0) {
            double step = std::abs(grid_xstep);
            int count = (int)(w / step);
            auto grid = VGroup();
            for (int i = 1; i < count; ++i) grid->add(Line(v1 + RIGHT * (i * step), v1 + RIGHT * (i * step) + DOWN * h));
            lines->add(grid);
        }
        if (grid_ystep != 0) {
            double step = std::abs(grid_ystep);
            int count = (int)(h / step);
            auto grid = VGroup();
            for (int i = 1; i < count; ++i) grid->add(Line(v1 + DOWN * (i * step), v1 + DOWN * (i * step) + RIGHT * w));
            lines->add(grid);
        }
        m->add(lines);
    }
    return m;
}

MobPtr Square(double s, double grid_xstep, double grid_ystep) {
    auto m = Rectangle(s, s, grid_xstep, grid_ystep);
    m->type_name = "Square";
    return m;
}

// RoundedRectangle: Rectangle(height, width), then round_corners(corner_radius) (polygram.py:749-752). A negative radius
// is concave, 0 leaves the plain rectangle, a radius over half the shorter side is clamped by round_corners.
MobPtr RoundedRectangle(double w, double h, double r) {
    auto m = Rectangle(w, h);
    m->type_name = "RoundedRectangle";
    round_corners(*m, {r}, false);
    return m;
}

// ArcBetweenPoints(start, end, angle, num_components=...): Arc.__init__ then put_start_and_end_on
static MobPtr arc_between_points_n(const Vec3& s, const Vec3& e, double angle, int num_components) {
    auto m = Arc(1, 0, angle, num_components);
    m->type_name = "ArcBetweenPoints";
    if (angle == 0) { m->points.clear(); m->set_points_as_corners({LEFT, RIGHT}); }
    put_start_and_end_on(*m, s, e);
    return m;
}

// Polygram.round_corners (polygram.py:165-308), quirks included: the radius list is paired with the vertices starting at
// the second one (adjacent_n_tuples), and a list must be as long as the vertex group or divide it (zip strict).
void round_corners(VMobject& m, const std::vector<double>& radius, bool radius_is_list, bool evenly_distribute_anchors, int components) {
    if (!radius_is_list && !radius.empty() && radius[0] == 0) return;
    if (radius.empty()) return;
    auto close = [](const Vec3& a, const Vec3& b) {
        return std::abs(a.x - b.x) <= 1e-6 + 1e-5 * std::abs(b.x) && std::abs(a.y - b.y) <= 1e-6 + 1e-5 * std::abs(b.y) &&
               std::abs(a.z - b.z) <= 1e-6 + 1e-5 * std::abs(b.z);
    };
    std::vector<std::vector<Vec3>> groups;
    std::vector<Vec3> group;
    for (size_t i = 0; i + 3 < m.points.size(); i += 4) {
        group.push_back(m.points[i]);
        if (close(m.points[i + 3], group[0])) { groups.push_back(group); group.clear(); }
    }
    auto sgn = [](double x) { return x > 0 ? 1.0 : x < 0 ? -1.0 : 0.0; };
    std::vector<Vec3> out;
    for (auto& g : groups) {
        size_t n = g.size();
        std::vector<double> radii;
        if (!radius_is_list) radii.assign(n, radius[0]);
        else {
            size_t reps = (n + radius.size() - 1) / radius.size();
            for (size_t r = 0; r < reps; ++r) radii.insert(radii.end(), radius.begin(), radius.end());
            if (radii.size() != n) throw std::runtime_error("round_corners: zip() argument 2 is " + std::string(radii.size() > n ? "longer" : "shorter") + " than argument 1");
        }
        std::vector<MobPtr> arcs;
        for (size_t k = 0; k < n; ++k) {
            const Vec3 &v1 = g[k], &v2 = g[(k + 1) % n], &v3 = g[(k + 2) % n];
            Vec3 vect1 = v2 - v1, vect2 = v3 - v2, u1 = vect1.normalized(), u2 = vect2.normalized();
            double angle = 2 * std::atan2((u1 - u2).norm(), (u1 + u2).norm());
            angle *= sgn(radii[k]);
            double cut = radii[k] * std::tan(angle / 2);
            double max_cut = std::min(vect1.norm(), vect2.norm()) / 2;
            cut = std::clamp(cut, -max_cut, max_cut);
            double sign = sgn(vect1.cross(vect2).z);
            arcs.push_back(arc_between_points_n(v2 - u1 * cut, v2 + u2 * cut, sign * angle, components));
        }
        double average = 1.0;
        if (evenly_distribute_anchors) {
            double total = 0, curves = 0;
            for (auto& a : arcs) if (a->points.size() > 4) { total += a->arc_length(); curves += a->points.size() / 4.0; }
            if (curves > 0) average = total / curves;
        }
        std::rotate(arcs.rbegin(), arcs.rbegin() + 1, arcs.rend());  // [arcs[-1], *arcs[:-1]]
        for (size_t k = 0; k < arcs.size(); ++k) {
            auto& arc1 = arcs[k];
            auto& arc2 = arcs[(k + 1) % arcs.size()];
            out.insert(out.end(), arc1->points.begin(), arc1->points.end());
            VMobject line;
            line.set_points_as_corners({arc1->points.back(), arc2->points.front()});
            if (evenly_distribute_anchors) line.insert_n_curves((int)std::ceil((arc2->points.front() - arc1->points.back()).norm() / average));
            out.insert(out.end(), line.points.begin(), line.points.end());
        }
    }
    m.points = out;
}

MobPtr Star(int n, double R, double r, double density, double start_angle) {
    n = std::max(n, 3);
    if (r < 0 && (density <= 0 || density >= n / 2.0))
        throw std::runtime_error("Incompatible density " + std::to_string(density) + " for a star with n = " + std::to_string(n) + ": it must be above 0 and below n / 2, or give an inner_radius");
    if (r < 0) r = R * std::cos(PI * density / n) / std::cos(PI * (density - 1) / n);
    std::vector<Vec3> v;
    for (int i = 0; i < n; ++i) {
        double a = start_angle + TAU * i / n;
        v.push_back({R * std::cos(a), R * std::sin(a), 0});
        double b = a + TAU / (2 * n);
        v.push_back({r * std::cos(b), r * std::sin(b), 0});
    }
    auto m = Polygon(v);
    m->type_name = "Star";
    return m;
}

// Line.set_points_by_ends: the points between start and end (an arc for path_arc), shortened by buff on both ends
static void line_fill_points(VMobject& m, const Vec3& s0, const Vec3& e0, double buff, double path_arc) {
    if (std::abs(path_arc) > 1e-6) {
        VMobject arc;
        arc.points = Arc(1, PI / 2 - path_arc / 2, path_arc, 9)->points;  // placeholder orientation
        put_start_and_end_on(arc, s0, e0);
        m.points = arc.points;
    } else {
        m.points.clear();
        m.set_points_as_corners({s0, e0});
    }
    // Line._account_for_buff: nothing when the line is shorter than 2 * buff
    if (buff > 0) {
        double length = std::abs(path_arc) > 1e-6 ? m.arc_length() : (e0 - s0).norm();
        if (length >= 2 * buff) {
            VMobject whole;
            whole.points = m.points;
            m.pointwise_become_partial(whole, buff / length, 1 - buff / length);
        }
    }
}

void line_set_points_by_ends(VMobject& m, const Vec3& start, const Vec3& end, double buff, double path_arc) {
    line_fill_points(m, start, end, buff, path_arc);
    m.attrs["ln_sx"] = start.x; m.attrs["ln_sy"] = start.y; m.attrs["ln_sz"] = start.z;  // Line.start / Line.end
    m.attrs["ln_ex"] = end.x; m.attrs["ln_ey"] = end.y; m.attrs["ln_ez"] = end.z;
}

MobPtr Line(const Vec3& s0, const Vec3& e0, double buff, double path_arc) {
    auto m = VMobject::make("Line");
    line_set_points_by_ends(*m, s0, e0, buff, path_arc);
    m->attrs["ln_buff"] = buff;  // Line.buff / Line.path_arc, for set_path_arc and the rebuild of a zero-length line
    m->attrs["ln_arc"] = path_arc;
    style_stroke(*m, C("WHITE"));
    return m;
}

Vec3 boundary_point(const VMobject& m, const Vec3& direction) {
    // Mobject.get_boundary_point: the anchor of the family that lies farthest in the direction
    Vec3 best = m.get_center();
    double best_dot = -1e300;
    for (auto* f : m.family_with_points())
        for (size_t i = 0; i < f->points.size(); ++i)
            if ((i % 4 == 0 || i % 4 == 3) && f->points[i].dot(direction) > best_dot) { best_dot = f->points[i].dot(direction); best = f->points[i]; }
    return best;
}

MobPtr DashedLine(const Vec3& s0, const Vec3& e0, double dash_length, double ratio, double buff, double path_arc) {
    auto base = Line(s0, e0, buff, path_arc);
    Vec3 s = base->start_point(), e = base->end_point();
    double len = (e - s).norm();  // get_length: start to end of the (buffered) line
    int n = std::max(2, (int)std::ceil(len / dash_length * ratio));
    auto g = VMobject::make("DashedLine");
    if (std::abs(path_arc) > 1e-6) {  // DashedVMobject(self, num_dashes, dashed_ratio) along the arc
        auto dashes = DashedVMobject(*base, n, ratio);
        for (auto& d : dashes->submobjects) g->add(d);
        g->match_style(*base);
        return g;
    }
    // DashedVMobject: n dashes of length r/n, separated by n-1 gaps of (1-r)/(n-1)
    double part = ratio / n, full = part + (1 - ratio) / (n - 1);
    for (int i = 0; i < n; ++i) {
        auto d = VMobject::make("Dash");
        d->match_style(*base);
        double a = i * full, b = std::min(1.0, a + part);
        d->set_points_as_corners({lerp(s, e, a), lerp(s, e, b)});
        g->add(d);
    }
    g->match_style(*base);
    return g;
}

MobPtr ArrowTip(const Vec3& tip, const Vec3& dir, double length, double width) {
    Vec3 u = dir.normalized(), p{-u.y, u.x, 0};
    // position_tip turns the tip about the azimuth, then about the horizontal perpendicular: a rigid rotation, the width stays
    p = std::hypot(u.x, u.y) > 1e-12 ? p.normalized() : Vec3{0, 1, 0};
    Vec3 base = tip - u * length;
    auto m = Polygon({tip, base + p * (width / 2), base - p * (width / 2)});
    m->type_name = "ArrowTriangleFilledTip";
    style_filled(*m, C("WHITE"));
    return m;
}

bool is_arrow_tip(const VMobject& m) {
    const std::string& t = m.type_name;
    return t.size() > 3 && t.compare(t.size() - 3, 3, "Tip") == 0;
}

MobPtr ArrowTipShape(const std::string& shape, double length, double width, double start_angle) {
    bool filled = shape.find("Filled") != std::string::npos;
    MobPtr m;
    if (shape == "StealthTip") {
        if (length < 0) length = 0.35 / 2;
        m = VMobject::make(shape);
        m->set_points_as_corners({{2, 0, 0}, {-1.2, 1.6, 0}, {0, 0, 0}, {-1.2, -1.6, 0}, {2, 0, 0}});
        m->scale(length / 3.2);  // Manim's StealthTip.length is 1.6 times the tip-to-notch distance
        filled = true;
    } else {
        if (length < 0) length = 0.35;
        if (shape == "ArrowCircleTip" || shape == "ArrowCircleFilledTip") m = Circle(length / 2);
        else if (shape == "ArrowSquareTip" || shape == "ArrowSquareFilledTip") m = Square(length);
        else {
            m = RegularPolygon(3, 1, start_angle);
            m->stretch_to_fit(length, 0);
            m->stretch_to_fit(width < 0 ? 0.35 : width, 1);
        }
    }
    m->type_name = shape;
    m->fill_color = m->stroke_color = C("WHITE");
    m->fill_opacity = filled ? 1 : 0;
    m->stroke_width = shape == "StealthTip" || !filled ? 3 : 0;
    return m;
}

// TipableVMobject.position_tip: turned to point along dir, its tip at `at`. Returns the base (where the line ends).
static Vec3 place_tip(VMobject& tip, const Vec3& at, const Vec3& dir) {
    Vec3 v = tip.points[0] - tip.point_from_proportion(0.5);
    tip.rotate(std::atan2(dir.y, dir.x) - std::atan2(v.y, v.x));
    tip.shift(at - tip.points[0]);
    return tip.point_from_proportion(0.5);
}

// ---- TipableVMobject (arc.py): tips are submobjects; a tip with attrs["at_start"] is the start tip
static double arrow_length(const VMobject& m) {  // get_length: from the start to the end, tips included
    Vec3 s, e;
    line_ends(m, s, e);
    return (e - s).norm();
}
static double default_tip_length(const VMobject& m) {  // get_default_tip_length (Arrow limits it by the length)
    double tl = attr_or(m, "tip_length", 0.35);
    auto it = m.attrs.find("max_tip_ratio");
    return it == m.attrs.end() ? tl : std::min(tl, it->second * arrow_length(m));
}
static void set_stroke_from_length(VMobject& m) {  // Arrow._set_stroke_width_from_length (this node only)
    m.stroke_width = std::min(attr_or(m, "initial_stroke_width", m.stroke_width), attr_or(m, "max_stroke_ratio", 5) * arrow_length(m));
}
MobPtr unpositioned_tip(const VMobject& m, const std::string& shape, double length, double width, const TipStyle& style) {
    bool tri = shape.empty() || shape == "ArrowTriangleFilledTip";
    double tl = length < 0 ? default_tip_length(m) : length;
    MobPtr tip = tri ? ArrowTip(ORIGIN, RIGHT, tl, width < 0 ? default_tip_length(m) : width) : ArrowTipShape(shape, tl);
    bool filled = false;
    for (auto* f : m.family()) filled |= f->fill_opacity > 0;
    tip->fill_color = tip->stroke_color = filled ? m.fill_color : m.stroke_color;  // get_color()
    if (style) style(*tip);
    return tip;
}
static void position_tip(const VMobject& m, VMobject& tip, bool at_start) {
    if (m.points.size() < 4 || tip.points.empty()) return;
    Vec3 anchor = at_start ? m.points.front() : m.points.back();
    Vec3 handle = at_start ? m.points[1] : m.points[m.points.size() - 2];
    Vec3 d = anchor - handle;
    if (d.norm() < 1e-12) tip.shift(anchor - tip.points[0]);
    else place_tip(tip, anchor, d);
}
void add_tip(VMobject& m, MobPtr tip, bool at_start) {
    position_tip(m, *tip, at_start);
    if (arrow_length(m) > 0) {  // reset_endpoints_based_on_tip
        Vec3 s, e, base = tip->point_from_proportion(0.5);
        line_ends(m, s, e);
        if (at_start) put_start_and_end_on(m, base, e);
        else put_start_and_end_on(m, s, base);
    }
    tip->attrs["at_start"] = at_start ? 1 : 0;
    m.add(tip);
}
void add_tip(VMobject& m, const std::string& shape, double length, double width, bool at_start, const TipStyle& style) {
    add_tip(m, unpositioned_tip(m, shape, length, width, style), at_start);
}

// Arrow.scale: the tips are taken off, the shaft scaled, the stroke width limited by the length, the tips put back unchanged.
void arrow_scale(VMobject& m, double factor, const Vec3* about_point, const Vec3& about_edge, bool scale_tips) {
    if (arrow_length(m) == 0) return;
    auto scale_about = [&]() { m.scale(factor, about_point ? *about_point : m.get_critical_point(about_edge)); };
    if (scale_tips) { scale_about(); set_stroke_from_length(m); return; }
    Vec3 s, e;
    line_ends(m, s, e);
    MobPtr end_tip, start_tip;
    for (auto it = m.submobjects.begin(); it != m.submobjects.end();) {
        if (is_arrow_tip(**it)) {
            bool st = attr_or(**it, "at_start", 0) != 0;
            (st ? start_tip : end_tip) = *it;
            it = m.submobjects.erase(it);
        } else ++it;
    }
    if (end_tip || start_tip) put_start_and_end_on(m, s, e);  // pop_tips
    scale_about();
    set_stroke_from_length(m);
    if (end_tip) add_tip(m, end_tip, false);
    if (start_tip) add_tip(m, start_tip, true);
}

MobPtr Arrow(const Vec3& s0, const Vec3& e0, double buff, double stroke_width, double max_tip_ratio,
             double max_stroke_ratio, double tip_length, bool double_ended, const std::string& tip_shape,
             const std::string& tip_shape_start, double path_arc, const TipStyle& tip_style) {
    auto m = Line(s0, e0, buff, path_arc);
    m->type_name = double_ended ? "DoubleArrow" : "Arrow";
    m->stroke_width = stroke_width;
    m->attrs = {{"arrow", 1}, {"tip_length", tip_length}, {"max_tip_ratio", max_tip_ratio},
                {"max_stroke_ratio", max_stroke_ratio}, {"initial_stroke_width", stroke_width}};
    add_tip(*m, tip_shape, -1, -1, false, tip_style);
    set_stroke_from_length(*m);
    if (double_ended) add_tip(*m, tip_shape_start, -1, -1, true, tip_style);  // DoubleArrow: nothing resets the width afterwards
    return m;
}

MobPtr Vector(const Vec3& dir, double buff) {
    auto m = Arrow(ORIGIN, dir, buff);
    m->type_name = "Vector";
    return m;
}

MobPtr DoubleArrow(const Vec3& s, const Vec3& e, double buff) { return Arrow(s, e, buff, 6, 0.25, 5, 0.35, true); }

static bool np_isclose(double a, double b) { return std::abs(a - b) <= 1e-8 + 1e-5 * std::abs(b); }

double scale_function(double base, double factor, double u) { return base > 0 ? std::pow(base, u) : factor * u; }
double scale_inverse(double base, double factor, double v) {
    if (base <= 0) return v / factor;
    if (v <= 0) throw std::runtime_error("log(0) is undefined. Make sure the value is in the domain of the function");
    return std::log(v) / std::log(base);
}
double axis_function(const VMobject& axis, double u) { return scale_function(attr_or(axis, "nl_scale_base", 0), attr_or(axis, "nl_scale_factor", 1), u); }
double axis_inverse(const VMobject& axis, double v) { return scale_inverse(attr_or(axis, "nl_scale_base", 0), attr_or(axis, "nl_scale_factor", 1), v); }

NumberLineOptions number_line_options(const VMobject& line) {
    NumberLineOptions o;
    o.scale_base = attr_or(line, "nl_scale_base", 0); o.scale_factor = attr_or(line, "nl_scale_factor", 1);
    o.scale_custom_labels = attr_or(line, "nl_scale_custom", 0) != 0;
    o.x_min = attr_or(line, "x_min", -7); o.x_max = attr_or(line, "x_max", 7); o.x_step = attr_or(line, "x_step", 1);
    o.unit_size = attr_or(line, "nl_unit", 1);
    o.tick_size = attr_or(line, "nl_tick_size", 0.1);
    o.longer_tick_multiple = attr_or(line, "nl_longer", 2);
    o.exclude_origin_tick = attr_or(line, "nl_exclude_origin_tick", 0) != 0;
    o.font_size = attr_or(line, "nl_font_size", 36);
    o.line_to_number_buff = attr_or(line, "nl_buff", 0.25);
    o.label_direction = {attr_or(line, "nl_dir_x", 0), attr_or(line, "nl_dir_y", -1), attr_or(line, "nl_dir_z", 0)};
    o.num_decimal_places = (int)attr_or(line, "nl_ndp", -1);
    o.stroke_width = line.stroke_width;
    o.color = line.stroke_color;
    for (int i = 0, n = (int)attr_or(line, "nl_elong_n", 0); i < n; ++i) o.numbers_with_elongated_ticks.push_back(attr_or(line, ("nl_elong_" + std::to_string(i)).c_str(), 0));
    for (int i = 0, n = (int)attr_or(line, "nl_excl_n", 0); i < n; ++i) o.numbers_to_exclude.push_back(attr_or(line, ("nl_excl_" + std::to_string(i)).c_str(), 0));
    return o;
}

MobPtr number_line_add_numbers(VMobject& line, const std::vector<double>* x_values, const std::vector<double>* excluding, double font_size,
                               int num_decimal_places, const std::string& unit) {
    NumberLineOptions o = number_line_options(line);
    AxisNumbers a;
    a.x_min = o.x_min; a.x_max = o.x_max; a.step = o.x_step;
    for (auto& s : line.submobjects) a.include_tip |= is_arrow_tip(*s);
    a.exclude_origin_tick = o.exclude_origin_tick;
    if (x_values) { a.include = *x_values; a.has_include = true; }
    a.exclude = excluding ? *excluding : o.numbers_to_exclude;
    a.font_size = font_size > 0 ? font_size : o.font_size;
    a.line_to_number_buff = o.line_to_number_buff;
    a.label_direction = o.label_direction;
    a.num_decimal_places = num_decimal_places >= 0 ? num_decimal_places : o.num_decimal_places;
    a.scale_base = o.scale_base; a.scale_factor = o.scale_factor;
    a.unit = unit;
    Vec3 s, e;
    line_ends(line, s, e);
    auto g = axis_numbers(s, e, a);
    g->attrs["is_numbers"] = 1;
    line.add(g);
    return g;
}

void number_line_add_ticks(VMobject& m, const NumberLineOptions& o) {
    double span = o.x_max - o.x_min;
    auto tg = VMobject::make("VGroup");
    tg->attrs["is_ticks"] = 1;
    AxisNumbers range;
    range.x_min = o.x_min; range.x_max = o.x_max; range.step = o.x_step;
    for (auto& s : m.submobjects) range.include_tip |= is_arrow_tip(*s);
    range.exclude_origin_tick = o.exclude_origin_tick;
    Vec3 s, e;
    line_ends(m, s, e);
    double elongated = o.tick_size * o.longer_tick_multiple, angle = std::atan2(e.y - s.y, e.x - s.x);
    if (std::abs(angle) < 1e-12) angle = 0;
    // x_min of Manim is scaling.function(x_range[0]); the ticks are compared as values (scaling.function of the position)
    double value_min = scale_function(o.scale_base, o.scale_factor, o.x_min);
    for (double x : tick_range(range)) {
        double size = o.tick_size;
        double value = scale_function(o.scale_base, o.scale_factor, x);
        for (double en : o.numbers_with_elongated_ticks) if (np_isclose(value - value_min, en - value_min)) size = elongated;
        Vec3 at = lerp(s, e, span == 0 ? 0 : (x - o.x_min) / span);
        auto t = Line({0, -size, 0}, {0, size, 0});
        if (angle != 0) t->rotate(angle);  // result.rotate(self.get_angle())
        t->shift(at);
        t->stroke_color = t->fill_color = o.color;
        t->stroke_width = o.stroke_width;
        tg->add(t);
    }
    m.add(tg);
}

// scaling.custom_labels: add_labels(dict(zip(tick_range, scaling.get_custom_labels(tick_range, unit_decimal_places)))): the labels
// are Integer(base, unit="^{exponent}"), put next to the ticks. False when the line's scaling has no custom labels.
bool number_line_add_custom_labels(VMobject& line, int unit_decimal_places) {
    NumberLineOptions o = number_line_options(line);
    if (o.scale_base <= 0 || !o.scale_custom_labels) return false;
    AxisNumbers a;
    a.x_min = o.x_min; a.x_max = o.x_max; a.step = o.x_step;
    for (auto& s : line.submobjects) a.include_tip |= is_arrow_tip(*s);
    a.exclude_origin_tick = o.exclude_origin_tick;
    Vec3 s, e;
    line_ends(line, s, e);
    auto labels = VMobject::make("VGroup");
    for (double u : tick_range(a)) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", unit_decimal_places, scale_inverse(o.scale_base, o.scale_factor, scale_function(o.scale_base, o.scale_factor, u)));  // inverse_function(i) of each tick
        DecimalConfig c;
        c.font_size = o.font_size;
        c.unit = "^{" + std::string(buf) + "}";
        auto label = Integer(o.scale_base, c);
        Vec3 at = lerp(s, e, (u - o.x_min) / (o.x_max - o.x_min));
        label->shift(at - label->get_critical_point(o.label_direction * -1.0) + o.label_direction * o.line_to_number_buff);
        labels->add(label);
    }
    labels->attrs["is_labels"] = 1;
    line.add(labels);
    return true;
}

MobPtr NumberLine(const NumberLineOptions& o) {
    double span = o.x_max - o.x_min;
    double unit = o.length > 0 && span != 0 ? o.length / std::abs(span) : o.unit_size;
    double mid = (o.x_min + o.x_max) / 2;
    auto m = VMobject::make("NumberLine");
    m->attrs = {{"x_min", o.x_min}, {"x_max", o.x_max}, {"x_step", o.x_step}, {"nl_unit", unit}, {"nl_tick_size", o.tick_size},
                {"nl_longer", o.longer_tick_multiple}, {"nl_exclude_origin_tick", o.exclude_origin_tick ? 1.0 : 0.0},
                {"nl_font_size", o.font_size}, {"nl_buff", o.line_to_number_buff}, {"nl_dir_x", o.label_direction.x},
                {"nl_dir_y", o.label_direction.y}, {"nl_dir_z", o.label_direction.z}, {"nl_ndp", (double)o.num_decimal_places},
                {"nl_excl_n", (double)o.numbers_to_exclude.size()}, {"nl_elong_n", (double)o.numbers_with_elongated_ticks.size()},
                {"nl_scale_base", o.scale_base}, {"nl_scale_factor", o.scale_factor}, {"nl_scale_custom", o.scale_custom_labels ? 1.0 : 0.0}};
    for (size_t i = 0; i < o.numbers_with_elongated_ticks.size(); ++i) m->attrs["nl_elong_" + std::to_string(i)] = o.numbers_with_elongated_ticks[i];
    for (size_t i = 0; i < o.numbers_to_exclude.size(); ++i) m->attrs["nl_excl_" + std::to_string(i)] = o.numbers_to_exclude[i];
    m->set_points_as_corners({{(o.x_min - mid) * unit, 0, 0}, {(o.x_max - mid) * unit, 0, 0}});
    style_stroke(*m, o.color, o.stroke_width);
    if (o.include_tip) {  // add_tip comes before add_ticks: the tip is submobject 0
        add_tip(*m, o.tip_shape, o.tip_height, o.tip_width, false);
        auto& tip = m->submobjects.back();
        tip->stroke_color = o.color;  // self.tip.set_stroke(self.stroke_color, self.stroke_width)
        tip->stroke_width = o.stroke_width;
    }
    if (o.include_ticks) number_line_add_ticks(*m, o);
    if (o.rotation != 0) m->rotate(o.rotation);
    if ((o.include_numbers || o.has_numbers_to_include) && o.scale_base > 0 && o.scale_custom_labels) {
        int places = o.num_decimal_places;
        if (places < 0) {  // _decimal_places_from_step
            places = 0;
            double st = o.x_step;
            while (places < 8 && std::abs(st - std::nearbyint(st)) > 1e-9) { st *= 10; ++places; }
        }
        number_line_add_custom_labels(*m, places);
    } else if (o.include_numbers || o.has_numbers_to_include)
        number_line_add_numbers(*m, o.has_numbers_to_include ? &o.numbers_to_include : nullptr, &o.numbers_to_exclude, o.font_size,
                                o.num_decimal_places);
    return m;
}

// The earlier signature: not centred (x = 0 sits at the origin), no numbers.
MobPtr NumberLine(double x_min, double x_max, double step, double length, bool tip, bool ticks, double sw, double unit_size,
                  const std::vector<double>& elongated, bool exclude_origin_tick) {
    NumberLineOptions o;
    o.x_min = x_min; o.x_max = x_max; o.x_step = step; o.length = length; o.unit_size = unit_size;
    o.include_tip = tip; o.include_ticks = ticks; o.stroke_width = sw;
    o.numbers_with_elongated_ticks = elongated; o.exclude_origin_tick = exclude_origin_tick;
    auto m = NumberLine(o);
    m->shift(RIGHT * ((x_min + x_max) / 2 * m->attrs["nl_unit"]));
    return m;
}

MobPtr UnitInterval(const NumberLineOptions& o) { auto m = NumberLine(o); m->type_name = "UnitInterval"; return m; }

MobPtr UnitInterval(double unit_size) {
    NumberLineOptions o;
    o.x_min = 0; o.x_max = 1; o.x_step = 0.1; o.unit_size = unit_size; o.numbers_with_elongated_ticks = {0, 1};
    o.num_decimal_places = 1;
    return UnitInterval(o);
}

static double origin_value(double lo, double hi) { return lo > 0 ? lo : hi < 0 ? hi : 0; }

MobPtr Axes(const NumberLineOptions& xo, const NumberLineOptions& yo) {
    auto x = NumberLine(xo), y = NumberLine(yo);
    for (auto* pr : {&x, &y}) {  // _create_axis: 0 (or the nearest end of the range) is put at the origin
        const NumberLineOptions& o = pr == &x ? xo : yo;
        double lo = scale_function(o.scale_base, o.scale_factor, o.x_min), hi = scale_function(o.scale_base, o.scale_factor, o.x_max);
        (*pr)->shift(number_to_point(**pr, origin_value(std::min(lo, hi), std::max(lo, hi))) * -1.0);
    }
    auto g = VGroup({x, y});
    g->type_name = "Axes";
    // lines_center_point = [axis.scaling.function((x_range[1] + x_range[0]) / 2) for axis in axes]
    g->shift(coords_to_point(*g, scale_function(xo.scale_base, xo.scale_factor, (xo.x_min + xo.x_max) / 2),
                             scale_function(yo.scale_base, yo.scale_factor, (yo.x_min + yo.x_max) / 2)) * -1.0);
    return g;
}

MobPtr Axes(std::vector<double> xr, std::vector<double> yr, double xl, double yl, bool tips, int tips_y) {
    bool ty = tips_y < 0 ? tips : tips_y != 0;
    while (xr.size() < 3) xr.push_back(1);
    while (yr.size() < 3) yr.push_back(1);
    NumberLineOptions x, y;
    x.x_min = xr[0]; x.x_max = xr[1]; x.x_step = xr[2]; x.length = xl; x.include_tip = tips; x.exclude_origin_tick = true;
    x.numbers_to_exclude = {0};
    y = x;
    y.x_min = yr[0]; y.x_max = yr[1]; y.x_step = yr[2]; y.length = yl; y.include_tip = ty;
    y.rotation = PI / 2; y.label_direction = LEFT;
    return Axes(x, y);
}

MobPtr NumberPlane(std::vector<double> xr, std::vector<double> yr, double xl, double yl) {
    while (xr.size() < 3) xr.push_back(1);
    while (yr.size() < 3) yr.push_back(1);
    NumberPlaneOptions o;
    o.x.x_min = xr[0]; o.x.x_max = xr[1]; o.x.x_step = xr[2]; o.x.length = xl;
    o.y.x_min = yr[0]; o.y.x_max = yr[1]; o.y.x_step = yr[2]; o.y.length = yl;
    return NumberPlane(o);
}

NumberPlaneOptions::NumberPlaneOptions() {
    background = {C("BLUE_D"), 2, 1};
    faded = {C("BLUE_D"), 1, 0.5};
    for (auto* a : {&x, &y}) {  // the NumberPlane defaults of axis_config / y_axis_config
        a->stroke_width = 2; a->include_ticks = false; a->include_tip = false; a->line_to_number_buff = 0.1;
        a->label_direction = DR; a->font_size = 24; a->exclude_origin_tick = true; a->numbers_to_exclude = {0};
    }
    x.x_min = -7.111111111111111; x.x_max = 7.111111111111111;
    y.x_min = -4; y.x_max = 4;
    y.rotation = PI / 2;
}

MobPtr NumberPlane(const NumberPlaneOptions& o) {
    auto g = Axes(o.x, o.y);
    g->type_name = "NumberPlane";
    auto x_axis = g->submobjects[0], y_axis = g->submobjects[1];
    // _get_lines_parallel_to_axis
    auto lines_parallel = [&](const VMobject& parallel, const VMobject& perp, double freq, VMobject& lines1, VMobject& lines2) {
        Vec3 s, e;
        line_ends(parallel, s, e);
        int ratio = o.faded_line_ratio == 0 ? 1 : o.faded_line_ratio;
        double step = (1.0 / ratio) * freq;
        Vec3 ps, pe;
        line_ends(perp, ps, pe);
        Vec3 unit_vec = (pe - ps).normalized() * attr_or(perp, "nl_unit", 1);
        double xmin = attr_or(perp, "x_min", 0), xmax = attr_or(perp, "x_max", 0);
        auto arange = [](double start, double stop, double st) {
            std::vector<double> out;
            if (st == 0) return out;
            long n = std::max(0L, (long)std::ceil((stop - start) / st));
            for (long k = 0; k < n; ++k) out.push_back(start + k * st);
            return out;
        };
        std::vector<std::vector<double>> ranges = {{0}, arange(step, std::min(xmax - xmin, xmax), step), arange(-step, std::max(xmin - xmax, xmin), -step)};
        for (auto& inputs : ranges)
            for (size_t k = 0; k < inputs.size(); ++k) {
                auto l = Line(s, e);
                l->shift(unit_vec * inputs[k]);
                ((int)(k + 1) % ratio == 0 ? lines1 : lines2).add(l);
            }
    };
    auto bg = VGroup(), faded = VGroup();
    auto xl1 = VGroup(), xl2 = VGroup(), yl1 = VGroup(), yl2 = VGroup();
    lines_parallel(*x_axis, *y_axis, attr_or(*y_axis, "x_step", 1), *xl1, *xl2);
    lines_parallel(*y_axis, *x_axis, attr_or(*x_axis, "x_step", 1), *yl1, *yl2);
    for (auto& l : xl1->submobjects) bg->add(l);
    for (auto& l : yl1->submobjects) bg->add(l);
    for (auto& l : xl2->submobjects) faded->add(l);
    for (auto& l : yl2->submobjects) faded->add(l);
    bg->attrs["x_lines_n"] = (double)xl1->submobjects.size();
    for (auto* l : bg->family()) { l->stroke_color = o.background.color; l->stroke_width = o.background.width; l->stroke_opacity = o.background.opacity; }
    for (auto* l : faded->family()) { l->stroke_color = o.faded.color; l->stroke_width = o.faded.width; l->stroke_opacity = o.faded.opacity; }
    bg->attrs["is_background_lines"] = 1;
    faded->attrs["is_faded_lines"] = 1;
    g->submobjects.insert(g->submobjects.begin(), {faded, bg});  // add_to_back(faded_lines, background_lines)
    return g;
}

// ------------------------------------------------------------------ text via Pango
// The family to ask Pango for. A font that is not installed (a script written on a Mac says font="Menlo") would become
// Pango's default Sans, which turns monospaced text proportional: the closest installed relative is used instead.
static std::string available_family(const std::string& font) {
    static std::mutex mutex;
    static std::set<std::string> installed;
    static std::map<std::string, std::string> resolved;
    auto lower = [](std::string t) { for (auto& c : t) c = (char)tolower((unsigned char)c); return t; };
    std::lock_guard<std::mutex> lock(mutex);
    if (installed.empty()) {
        PangoFontFamily** families = nullptr;
        int n = 0;
        pango_font_map_list_families(pango_cairo_font_map_get_default(), &families, &n);
        for (int i = 0; i < n; ++i) installed.insert(lower(pango_font_family_get_name(families[i])));
        g_free(families);
        installed.insert("");
    }
    std::string key = lower(font);
    if (installed.count(key)) return font;
    auto done = resolved.find(key);
    if (done != resolved.end()) return done->second;
    static const std::vector<std::string> mono = {"DejaVu Sans Mono", "Consolas", "Cascadia Mono", "Lucida Console", "Courier New", "Monospace"};
    static const std::vector<std::string> sans = {"Helvetica", "Arial", "Segoe UI", "DejaVu Sans", "Sans"};
    static const std::vector<std::string> serif = {"Times New Roman", "Georgia", "DejaVu Serif", "Serif"};
    static const std::map<std::string, const std::vector<std::string>*> relatives = {
        {"menlo", &mono}, {"monaco", &mono}, {"sf mono", &mono}, {"andale mono", &mono}, {"courier", &mono}, {"dejavu sans mono", &mono},
        {"liberation mono", &mono}, {"ubuntu mono", &mono}, {"fira code", &mono}, {"fira mono", &mono}, {"source code pro", &mono},
        {"jetbrains mono", &mono}, {"consolas", &mono}, {"courier new", &mono}, {"roboto mono", &mono}, {"inconsolata", &mono},
        {"helvetica", &sans}, {"helvetica neue", &sans}, {"sf pro", &sans}, {"sf pro text", &sans}, {"sf pro display", &sans},
        {"avenir", &sans}, {"arial", &sans}, {"liberation sans", &sans}, {"ubuntu", &sans}, {"roboto", &sans}, {"open sans", &sans},
        {"times", &serif}, {"times new roman", &serif}, {"liberation serif", &serif}, {"palatino", &serif}, {"georgia", &serif}};
    std::string use = font;
    auto rel = relatives.find(key);
    const std::vector<std::string>* list = rel != relatives.end() ? rel->second : key.find("mono") != std::string::npos ? &mono : nullptr;
    if (list)
        for (auto& candidate : *list)
            if (installed.count(lower(candidate)) || candidate == "Monospace" || candidate == "Sans" || candidate == "Serif") { use = candidate; break; }
    resolved[key] = use;
    return use;
}

static PangoWeight weight_of(const std::string& weight) {
    std::string w = weight;
    for (auto& c : w) c = (char)toupper((unsigned char)c);
    static const std::map<std::string, PangoWeight> names = {
        {"BOLD", PANGO_WEIGHT_BOLD}, {"LIGHT", PANGO_WEIGHT_LIGHT}, {"THIN", PANGO_WEIGHT_THIN}, {"HEAVY", PANGO_WEIGHT_HEAVY},
        {"SEMIBOLD", PANGO_WEIGHT_SEMIBOLD}, {"ULTRALIGHT", PANGO_WEIGHT_ULTRALIGHT}, {"SEMILIGHT", PANGO_WEIGHT_SEMILIGHT},
        {"BOOK", PANGO_WEIGHT_BOOK}, {"MEDIUM", PANGO_WEIGHT_MEDIUM}, {"ULTRABOLD", PANGO_WEIGHT_ULTRABOLD},
        {"ULTRAHEAVY", PANGO_WEIGHT_ULTRAHEAVY}};
    auto it = names.find(w);
    return it == names.end() ? PANGO_WEIGHT_NORMAL : it->second;
}
static PangoStyle style_of(const std::string& slant) {
    std::string s = slant;
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s == "ITALIC" ? PANGO_STYLE_ITALIC : s == "OBLIQUE" ? PANGO_STYLE_OBLIQUE : PANGO_STYLE_NORMAL;
}

// Text.__init__ / MarkupText.__init__: "Some of the glyphs in this text might not be closed, so we close them": a straight line back
// to the start of the contour at every jump and at the end, which is a zero-length curve when the contour is already closed.
static void manim_close_glyph(std::vector<Vec3>& pts) {
    if (pts.empty()) return;
    std::vector<Vec3> out;
    Vec3 curve_start = pts[0];
    auto add_line_to = [&](const Vec3& end) {
        Vec3 st = out.back();
        out.insert(out.end(), {st, (st + st + end) / 3.0, (st + end + end) / 3.0, end});
    };
    for (size_t i = 0; i < pts.size(); ++i) {
        out.push_back(pts[i]);
        if (i + 1 != pts.size() && (i + 1) % 4 == 0 && (pts[i].x != pts[i + 1].x || pts[i].y != pts[i + 1].y || pts[i].z != pts[i + 1].z)) {
            add_line_to(curve_start);
            curve_start = pts[i + 1];
        }
    }
    add_line_to(curve_start);
    pts = out;
}

static PangoFontDescription* make_desc(const std::string& font, const std::string& weight, const std::string& slant,
                                       double px) {
    auto* d = pango_font_description_new();
    if (!font.empty()) pango_font_description_set_family(d, available_family(font).c_str());  // unset = Pango default, like manimpango
    pango_font_description_set_size(d, pango_units_from_double(px));  // points, like manimpango
    if (weight_of(weight) != PANGO_WEIGHT_NORMAL) pango_font_description_set_weight(d, weight_of(weight));
    if (style_of(slant) != PANGO_STYLE_NORMAL) pango_font_description_set_style(d, style_of(slant));
    return d;
}

// SVGMobject.move_into_position: centre (or keep the SVG position), then height, then width. `s` is the scale the outlines were
// laid out at (TEXT_MOB_SCALE_FACTOR); without height and width Manim scales by it about the centre, which is what the outlines already are.
static void place_text(VMobject& group, double s, double height, double width, bool should_center) {
    Vec3 c = group.get_center();
    group.move_to(should_center ? ORIGIN : Vec3{c.x / s, -c.y / s, 0});  // SVG y runs down; the flip keeps the centre
    if (height > 0 && group.height() > 1e-12) group.scale(height / group.height());
    if (width > 0 && group.width() > 1e-12) group.scale(width / group.width());
}

static MobPtr build_text(const std::string& text, double font_size, const std::string& font, const std::string& weight,
                         const std::string& slant, double line_spacing, const TextOptions& opts);

// Pango layout is by far the most expensive part of building a scene, and the scene is rebuilt
// for every frame (preview and export). Cache the outlines and hand out copies.
MobPtr Text(const std::string& text, double font_size, const std::string& font, const std::string& weight,
            const std::string& slant, double line_spacing, const TextOptions& opts) {
    static std::mutex mu;
    static std::map<std::string, MobPtr> cache;
    std::string key = text;
    key += '\0'; key += font; key += '\0'; key += weight; key += '\0'; key += slant; key += '\0';
    key += std::to_string(font_size);
    if (line_spacing != -1) { key += '\0'; key += std::to_string(line_spacing); }
    if (!opts.is_default()) key += '\0' + opts.key();
    MobPtr proto;
    {
        std::lock_guard<std::mutex> lock(mu);
        auto it = cache.find(key);
        if (it != cache.end()) proto = it->second;
    }
    if (!proto) {
        proto = build_text(text, font_size, font, weight, slant, line_spacing, opts);
        std::lock_guard<std::mutex> lock(mu);
        if (cache.size() >= 512) cache.clear();  // typing in the inspector creates many keys
        cache[key] = proto;
    }
    return proto->copy();  // the prototype is never modified, so copying needs no lock
}

static MobPtr build_text(const std::string& text_in, double font_size, const std::string& font, const std::string& weight,
                         const std::string& slant, double line_spacing, const TextOptions& opts) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    // Exactly Manim's recipe (manimpango.text2svg + Text.__init__): lay the text out at font_size / 4.8 points on a
    // vector surface with unrounded glyph positions, then scale by TEXT_MOB_SCALE_FACTOR. The layout size matters:
    // glyph advances are size specific, so laying out at another size gives slightly different widths.
    const double PX = font_size / 4.8;
    // One surface and one Pango context for every text (under the lock above): making a context is 1.2 ms, eight times the
    // rest of a short text, and a label that shows a changing number is a new text in every frame.
    static cairo_surface_t* surf = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, nullptr);
    static cairo_t* cr = cairo_create(surf);
    static PangoContext* context = pango_cairo_create_context(cr);
    auto* layout = pango_layout_new(context);
    auto* desc = make_desc(font, weight, slant, PX);
    pango_context_set_round_glyph_positions(pango_layout_get_context(layout), FALSE);
    pango_layout_set_font_description(layout, desc);

    const double s = 0.05;  // TEXT_MOB_SCALE_FACTOR

    // text.replace("\t", " " * tab_width)
    std::string text;
    for (char c : text_in) { if (c == '\t') text.append((size_t)std::max(0, opts.tab_width), ' '); else text += c; }

    // An empty line has its own height in Pango (no font was chosen for it); with a space it is as high as the others,
    // which is what manimpango's fixed line distance gives.
    std::string laid_out;
    std::vector<size_t> laid_of(text.size() + 1), orig_of_laid;  // byte offsets: text <-> laid_out
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n' && (i == 0 || text[i - 1] == '\n')) { laid_out += ' '; orig_of_laid.push_back(i); }
        laid_of[i] = laid_out.size();
        laid_out += text[i];
        orig_of_laid.push_back(i);
    }
    laid_of[text.size()] = laid_out.size();
    orig_of_laid.push_back(text.size());
    pango_layout_set_text(layout, laid_out.c_str(), -1);

    // Per-range settings (t2c, t2f, t2g, t2s, t2w, gradient), counted in characters of the text like Manim's _find_indexes
    std::vector<size_t> cp_start;
    std::vector<int> cp_of_byte(text.size() + 1);
    for (size_t i = 0; i < text.size(); ++i) {
        if (((unsigned char)text[i] & 0xC0) != 0x80) cp_start.push_back(i);
        cp_of_byte[i] = (int)cp_start.size() - 1;
    }
    const int ncp = (int)cp_start.size();
    cp_of_byte[text.size()] = ncp;
    cp_start.push_back(text.size());
    auto find_indexes = [&](const std::string& word) {
        std::vector<std::pair<int, int>> out;
        std::smatch m;
        if (std::regex_search(word, m, std::regex(R"(^\[([0-9\-]*):([0-9\-]*)\])"))) {
            try {
                int a = m[1].str().empty() ? 0 : std::stoi(m[1].str()), b = m[2].str().empty() ? ncp : std::stoi(m[2].str());
                if (a < 0) a += ncp;
                if (b < 0) b += ncp;
                out.push_back({a, b});
            } catch (std::exception&) {}
            return out;
        }
        if (word.empty()) return out;
        int wlen = 0;
        for (unsigned char c : word) if ((c & 0xC0) != 0x80) ++wlen;
        for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + word.size()))
            out.push_back({cp_of_byte[at], cp_of_byte[at] + wlen});
        return out;
    };
    PangoAttrList* attrs = pango_attr_list_new();
    auto add_attr = [&](PangoAttribute* a, int from, int to) {
        from = std::max(0, from); to = std::min(ncp, to);
        if (from >= to) { pango_attribute_destroy(a); return; }
        a->start_index = (guint)laid_of[cp_start[from]];
        a->end_index = (guint)laid_of[cp_start[to]];
        pango_attr_list_insert(attrs, a);
    };
    for (auto& kv : opts.t2f) for (auto& r : find_indexes(kv.first)) add_attr(pango_attr_family_new(available_family(kv.second).c_str()), r.first, r.second);
    for (auto& kv : opts.t2s) for (auto& r : find_indexes(kv.first)) add_attr(pango_attr_style_new(style_of(kv.second)), r.first, r.second);
    for (auto& kv : opts.t2w) for (auto& r : find_indexes(kv.first)) add_attr(pango_attr_weight_new(weight_of(kv.second)), r.first, r.second);
    if (opts.disable_ligatures) {
        auto* a = pango_attr_font_features_new("liga=0,clig=0");
        a->start_index = 0; a->end_index = G_MAXUINT;
        pango_attr_list_insert(attrs, a);
    }
    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);
    std::vector<bool> has_color((size_t)ncp, false);
    std::vector<Color> cp_color((size_t)ncp);
    auto paint = [&](int i, const Color& c) { if (i >= 0 && i < ncp) { has_color[i] = true; cp_color[i] = c; } };
    for (auto& kv : opts.t2c) for (auto& r : find_indexes(kv.first)) for (int i = r.first; i < r.second; ++i) paint(i, kv.second);
    if (!opts.gradient.empty() && ncp > 0) {
        auto cols = color_gradient(opts.gradient, (size_t)ncp);
        for (int i = 0; i < ncp; ++i) paint(i, cols[i]);
    }
    for (auto& kv : opts.t2g) {
        int wlen = 0;
        for (unsigned char c : kv.first) if ((c & 0xC0) != 0x80) ++wlen;
        if (kv.second.empty()) continue;
        auto cols = color_gradient(kv.second, (size_t)wlen);
        for (auto& r : find_indexes(kv.first)) for (int i = r.first; i < r.second; ++i) if (i - r.first < (int)cols.size()) paint(i, cols[i - r.first]);
    }
    if (pango_layout_get_line_count(layout) > 1) {
        // manimpango draws every line itself, line_spacing apart: font_size * 1.3 by default (DEFAULT_LINE_SPACING_SCALE 0.3)
        PangoLayoutIter* li = pango_layout_get_iter(layout);
        int b0 = pango_layout_iter_get_baseline(li);
        pango_layout_iter_next_line(li);
        int natural = pango_layout_iter_get_baseline(li) - b0;
        pango_layout_iter_free(li);
        pango_layout_set_spacing(layout, (int)std::lround((line_spacing == -1 ? 1.3 : 1 + line_spacing) * PX * PANGO_SCALE) - natural);
    }
    cairo_new_path(cr);
    pango_cairo_layout_path(cr, layout);
    cairo_path_t* path = cairo_copy_path(cr);

    // Character clusters, to split the outline into one submobject per glyph.
    struct Cluster { double x0, x1, y0, y1; int cp; };
    std::vector<Cluster> clusters;
    PangoLayoutIter* it = pango_layout_get_iter(layout);
    do {
        PangoRectangle r;
        pango_layout_iter_get_cluster_extents(it, nullptr, &r);
        size_t idx = (size_t)pango_layout_iter_get_index(it);
        int cp = idx < orig_of_laid.size() ? cp_of_byte[orig_of_laid[idx]] : ncp;
        clusters.push_back({r.x / (double)PANGO_SCALE, (r.x + r.width) / (double)PANGO_SCALE, r.y / (double)PANGO_SCALE,
                            (r.y + r.height) / (double)PANGO_SCALE, cp});
    } while (pango_layout_iter_next_cluster(it));
    pango_layout_iter_free(it);

    auto to_m = [s](double x, double y) { return Vec3{x * s, -y * s, 0}; };
    std::vector<MobPtr> glyphs(clusters.size());
    VMobject sub;  // current contour
    Vec3 cur, start;
    std::vector<std::vector<Vec3>> contours;
    std::vector<Vec3> contour;
    std::vector<std::pair<double, double>> contour_center;  // in pango px
    auto flush = [&]() {
        if (contour.size() >= 4) contours.push_back(contour);
        contour.clear();
    };
    for (int i = 0; i < path->num_data; i += path->data[i].header.length) {
        auto* d = &path->data[i];
        switch (d->header.type) {
            case CAIRO_PATH_MOVE_TO:
                flush();
                cur = start = to_m(d[1].point.x, d[1].point.y);
                break;
            case CAIRO_PATH_LINE_TO: {
                Vec3 p = to_m(d[1].point.x, d[1].point.y);
                contour.insert(contour.end(), {cur, lerp(cur, p, 1.0 / 3), lerp(cur, p, 2.0 / 3), p});
                cur = p;
                break;
            }
            case CAIRO_PATH_CURVE_TO: {
                Vec3 a = to_m(d[1].point.x, d[1].point.y), b = to_m(d[2].point.x, d[2].point.y),
                     c = to_m(d[3].point.x, d[3].point.y);
                contour.insert(contour.end(), {cur, a, b, c});
                cur = c;
                break;
            }
            case CAIRO_PATH_CLOSE_PATH:
                if (!approx(cur, start)) contour.insert(contour.end(), {cur, lerp(cur, start, 1.0 / 3), lerp(cur, start, 2.0 / 3), start});
                cur = start;
                flush();
                break;
        }
    }
    flush();
    cairo_path_destroy(path);

    auto group = VMobject::make("Text");
    for (auto& ct : contours) {
        Vec3 lo{1e18, 1e18, 0}, hi{-1e18, -1e18, 0};
        for (auto& p : ct) { lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); }
        double cx = (lo.x + hi.x) / 2 / s, cy = -(lo.y + hi.y) / 2 / s;
        size_t best = 0;
        double bestd = 1e18;
        for (size_t k = 0; k < clusters.size(); ++k) {
            auto& c = clusters[k];
            double dx = cx < c.x0 ? c.x0 - cx : cx > c.x1 ? cx - c.x1 : 0;
            double dy = cy < c.y0 ? c.y0 - cy : cy > c.y1 ? cy - c.y1 : 0;
            double dist = dx * dx + dy * dy;
            if (dist < bestd) { bestd = dist; best = k; }
        }
        if (!glyphs[best]) {
            glyphs[best] = VMobject::make("Glyph");
            style_filled(*glyphs[best], C("WHITE"));
        }
        glyphs[best]->points.insert(glyphs[best]->points.end(), ct.begin(), ct.end());
    }
    for (auto& g : glyphs) if (g) { manim_close_glyph(g->points); group->add(g); }
    style_filled(*group, opts.color);
    for (size_t k = 0; k < glyphs.size(); ++k) {
        if (!glyphs[k]) continue;
        int cp = clusters[k].cp;
        glyphs[k]->fill_color = glyphs[k]->stroke_color = cp >= 0 && cp < ncp && has_color[cp] ? cp_color[cp] : opts.color;
    }
    place_text(*group, s, opts.height, opts.width, opts.should_center);
    if (opts.disable_ligatures) {  // Text._gen_chars (it walks the original text, tabs included): one submobject per character
        std::vector<MobPtr> glyph_list = group->submobjects, chars;
        size_t next = 0;
        size_t n = 0;
        for (size_t i = 0; i < text_in.size(); ++i) {
            unsigned char c = (unsigned char)text_in[i];
            if ((c & 0xC0) == 0x80) continue;
            bool space = c == ' ' || (c >= 9 && c <= 13) || (c >= 28 && c <= 31) || (c == 0xC2 && i + 1 < text_in.size() && (unsigned char)text_in[i + 1] == 0xA0);
            if (space) {
                auto dot = Dot(ORIGIN, 0);
                dot->fill_opacity = 0; dot->stroke_opacity = 0;
                if (!glyph_list.empty()) dot->move_to((n == 0 ? glyph_list[0] : next == 0 ? glyph_list.back() : glyph_list[next - 1])->get_center());
                chars.push_back(dot);
            } else {
                if (next >= glyph_list.size())
                    throw std::runtime_error("Text " + text_in + " rendered fewer glyph(s) than its non-space characters even with disable_ligatures=True.");
                chars.push_back(glyph_list[next++]);
            }
            ++n;
        }
        group->submobjects = chars;
    }

    group->attrs["text_initial_height"] = group->height();  // Text.initial_height, for the font_size setter
    group->attrs["text_font_size"] = font_size;
    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_new_path(cr);
    return group;
}

// ------------------------------------------------------------------ MarkupText
namespace {
// MarkupText._count_real_chars: characters outside tags, without blanks; an entity counts as one
size_t count_real_chars(const std::string& s) {
    size_t count = 0;
    int level = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&') {
            size_t semi = s.find(';', i);
            if (semi != std::string::npos && semi > i + 1) { i = semi; if (level == 0) ++count; continue; }
        }
        if (c == '<') ++level;
        if (c == '>' && level > 0) --level;
        else if (c != ' ' && c != '\t' && level == 0 && (c & 0xC0) != 0x80) ++count;
    }
    return count;
}
// A <gradient from= to= offset="a,b"> or the deprecated <color col= offset="a,b"> tag: the characters it covers, less the offsets.
struct GradientTag { long start, end; Color from, to; bool single = false; };
std::string attribute(const std::string& tag, const std::string& name) {
    size_t a = tag.find(name + "=\"");
    if (a == std::string::npos) return "";
    a += name.size() + 2;
    size_t b = tag.find('"', a);
    return b == std::string::npos ? "" : tag.substr(a, b - a);
}
// Takes the <gradient> (or <color>) tags out of the text and says which characters they cover (_extract_gradient_tags,
// _extract_color_tags: int(offsets[0]), int(offsets[1]) of offset="a,b").
std::string extract_gradients(const std::string& original, std::vector<GradientTag>& tags, const char* name = "gradient") {
    std::string out, open_tag = std::string("<") + name, close_tag = std::string("</") + name + ">";
    size_t pos = 0, search = 0;
    for (;;) {
        size_t open = original.find(open_tag, search);
        // the tag name must be followed by whitespace, as in the regex
        if (open != std::string::npos && (open + open_tag.size() >= original.size() || !std::isspace((unsigned char)original[open + open_tag.size()]))) {
            search = open + 1;
            continue;
        }
        size_t open_end = open == std::string::npos ? open : original.find('>', open);
        size_t close = open_end == std::string::npos ? open_end : original.find(close_tag, open_end);
        if (close == std::string::npos) break;
        std::string head = original.substr(open, open_end - open), body = original.substr(open_end + 1, close - open_end - 1);
        GradientTag t;
        t.start = (long)count_real_chars(original.substr(0, open));
        t.end = t.start + (long)count_real_chars(body);
        t.single = std::string(name) == "color";
        t.from = parse_color(attribute(head, t.single ? "col" : "from"));
        t.to = t.single ? t.from : parse_color(attribute(head, "to"));
        std::string off = attribute(head, "offset");
        long so = 0, eo = 0;
        if (!off.empty()) {
            size_t comma = off.find(',');
            std::string a = off.substr(0, comma), b = comma == std::string::npos ? "" : off.substr(comma + 1);
            auto to_int = [](const std::string& x) { try { return std::stol(x); } catch (std::exception&) { return 0L; } };
            so = to_int(a);
            if (comma != std::string::npos && b.find(',') == std::string::npos) eo = to_int(b);
        }
        t.start -= so;
        t.end -= so + eo;
        tags.push_back(t);
        out += original.substr(pos, open - pos) + body;
        pos = close + close_tag.size();
        search = pos;
    }
    return out + original.substr(pos);
}
}  // namespace

static MobPtr build_markup(const std::string& original, double font_size, const std::string& font, const std::string& weight,
                           const std::string& slant, const Color& color, bool justify, double line_spacing,
                           const std::vector<Color>& gradient, double height, double width, bool should_center,
                           bool disable_ligatures) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    std::vector<GradientTag> colour_tags, tags;
    std::string text = extract_gradients(extract_gradients(original, colour_tags, "color"), tags);
    Color opaque = color;
    opaque.a = 1;
    std::string markup = "<span foreground=\"" + opaque.to_hex().substr(0, 7) + "\">" + text + "</span>";
    if (disable_ligatures) markup = "<span font_features=\"liga=0,clig=0\">" + markup + "</span>";
    GError* error = nullptr;
    if (!pango_parse_markup(markup.c_str(), -1, 0, nullptr, nullptr, nullptr, &error)) {
        std::string why = error ? error->message : "invalid markup";
        if (error) g_error_free(error);
        throw std::runtime_error("MarkupText: " + why);
    }
    // manimpango's MarkupUtils.text2svg: font_size / 4.8 points, wrapped at 500 points
    const double PX = font_size / 4.8, s = 0.05;
    auto* surf = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, nullptr);
    auto* cr = cairo_create(surf);
    auto* layout = pango_cairo_create_layout(cr);
    pango_context_set_round_glyph_positions(pango_layout_get_context(layout), FALSE);
    {   // an SVG surface, which Manim draws on, does not round the font metrics: the lines are a little closer
        cairo_font_options_t* fo = cairo_font_options_create();
        cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
        cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
        pango_cairo_context_set_font_options(pango_layout_get_context(layout), fo);
        cairo_font_options_destroy(fo);
        pango_layout_context_changed(layout);
    }
    pango_layout_set_width(layout, pango_units_from_double(500));
    if (justify) pango_layout_set_justify(layout, TRUE);
    (void)line_spacing;  // Manim 0.22 hands it to manimpango in an unused argument: the lines keep Pango's spacing
    auto* desc = make_desc(font, weight, slant, PX);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_markup(layout, markup.c_str(), -1);

    auto group = VMobject::make("MarkupText");
    auto to_m = [s](double x, double y) { return Vec3{x * s, -y * s, 0}; };
    auto take_path = [&](const Color& c) {  // the current Cairo path as one filled submobject
        cairo_path_t* path = cairo_copy_path(cr);
        auto glyph = VMobject::make("Glyph");
        Vec3 cur, start;
        for (int i = 0; i < path->num_data; i += path->data[i].header.length) {
            auto* d = &path->data[i];
            switch (d->header.type) {
                case CAIRO_PATH_MOVE_TO: cur = start = to_m(d[1].point.x, d[1].point.y); break;
                case CAIRO_PATH_LINE_TO: {
                    Vec3 p = to_m(d[1].point.x, d[1].point.y);
                    glyph->points.insert(glyph->points.end(), {cur, lerp(cur, p, 1.0 / 3), lerp(cur, p, 2.0 / 3), p});
                    cur = p;
                    break;
                }
                case CAIRO_PATH_CURVE_TO: {
                    Vec3 c3 = to_m(d[3].point.x, d[3].point.y);
                    glyph->points.insert(glyph->points.end(), {cur, to_m(d[1].point.x, d[1].point.y), to_m(d[2].point.x, d[2].point.y), c3});
                    cur = c3;
                    break;
                }
                case CAIRO_PATH_CLOSE_PATH:
                    if (!approx(cur, start)) glyph->points.insert(glyph->points.end(), {cur, lerp(cur, start, 1.0 / 3), lerp(cur, start, 2.0 / 3), start});
                    cur = start;
                    break;
            }
        }
        cairo_path_destroy(path);
        cairo_new_path(cr);
        if (glyph->points.empty()) return;
        manim_close_glyph(glyph->points);
        glyph->fill_color = glyph->stroke_color = c;
        glyph->fill_opacity = 1;
        glyph->stroke_width = 0;
        group->add(glyph);
    };

    PangoLayoutIter* it = pango_layout_get_iter(layout);
    do {
        PangoLayoutRun* run = pango_layout_iter_get_run_readonly(it);
        if (!run) continue;
        PangoRectangle logical;
        pango_layout_iter_get_run_extents(it, nullptr, &logical);
        double x = logical.x / (double)PANGO_SCALE;
        double y = (pango_layout_iter_get_baseline(it) - run->y_offset) / (double)PANGO_SCALE;
        Color c = opaque;
        bool underline = false, strike = false;
        for (GSList* l = run->item->analysis.extra_attrs; l; l = l->next) {
            auto* a = (PangoAttribute*)l->data;
            if (a->klass->type == PANGO_ATTR_FOREGROUND) {
                PangoColor pc = ((PangoAttrColor*)a)->color;
                c = Color{pc.red / 65535.0, pc.green / 65535.0, pc.blue / 65535.0, 1};
            } else if (a->klass->type == PANGO_ATTR_UNDERLINE) underline = ((PangoAttrInt*)a)->value != PANGO_UNDERLINE_NONE;
            else if (a->klass->type == PANGO_ATTR_STRIKETHROUGH) strike = ((PangoAttrInt*)a)->value != 0;
        }
        double pen = x;
        for (int i = 0; i < run->glyphs->num_glyphs; ++i) {
            PangoGlyphInfo info = run->glyphs->glyphs[i];
            gint cluster = 0;
            PangoGlyphString one;
            one.num_glyphs = 1; one.glyphs = &info; one.log_clusters = &cluster;
            cairo_new_path(cr);
            cairo_move_to(cr, pen, y);
            pango_cairo_glyph_string_path(cr, run->item->analysis.font, &one);
            take_path(c);
            pen += info.geometry.width / (double)PANGO_SCALE;
        }
        if (underline || strike) {
            PangoFontMetrics* fm = pango_font_get_metrics(run->item->analysis.font, run->item->analysis.language);
            auto bar = [&](int position, int thickness) {
                double top = y - position / (double)PANGO_SCALE, h = thickness / (double)PANGO_SCALE;
                cairo_new_path(cr);
                cairo_rectangle(cr, x, top, pen - x, h);
                take_path(c);
            };
            if (underline) bar(pango_font_metrics_get_underline_position(fm), pango_font_metrics_get_underline_thickness(fm));
            if (strike) bar(pango_font_metrics_get_strikethrough_position(fm), pango_font_metrics_get_strikethrough_thickness(fm));
            pango_font_metrics_unref(fm);
        }
    } while (pango_layout_iter_next_run(it));
    pango_layout_iter_free(it);

    auto& chars = group->submobjects;
    if (gradient.size() > 1) {
        auto cols = color_gradient(gradient, chars.size());
        for (size_t i = 0; i < chars.size(); ++i) chars[i]->fill_color = chars[i]->stroke_color = cols[i];
    } else if (gradient.size() == 1) for (auto& ch : chars) ch->fill_color = ch->stroke_color = gradient[0];
    for (auto* list : {&colour_tags, &tags})  // the <color> tags first, then the <gradient> tags
        for (auto& t : *list) {
            long n = (long)chars.size(), lo = t.start < 0 ? t.start + n : t.start, hi = t.end < 0 ? t.end + n : t.end;  // Python slice indices
            size_t a = (size_t)std::clamp<long>(lo, 0, n), b = (size_t)std::clamp<long>(hi, 0, n);
            if (b <= a) continue;
            auto cols = t.single ? std::vector<Color>(b - a, t.from) : color_gradient({t.from, t.to}, b - a);
            for (size_t i = a; i < b; ++i) chars[i]->fill_color = chars[i]->stroke_color = cols[i - a];
        }
    group->fill_color = group->stroke_color = opaque;
    group->fill_opacity = 1;
    group->stroke_width = 0;
    place_text(*group, 0.05, height, width, should_center);
    group->attrs["text_initial_height"] = group->height();
    group->attrs["text_font_size"] = font_size;

    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return group;
}

MobPtr MarkupText(const std::string& text, double font_size, const std::string& font, const std::string& weight, const std::string& slant,
                  const Color& color, bool justify, double line_spacing, const std::vector<Color>& gradient, double height, double width,
                  bool should_center, bool disable_ligatures) {
    static std::mutex mu;
    static std::map<std::string, MobPtr> cache;
    std::string key = text;
    key += '\0'; key += font; key += '\0'; key += weight; key += '\0'; key += slant; key += '\0'; key += color.to_hex();
    key += std::to_string(font_size) + (justify ? "j" : "-") + std::to_string(line_spacing);
    for (auto& c : gradient) key += c.to_hex();
    key += "|" + std::to_string(height) + "|" + std::to_string(width) + (should_center ? "C" : "-") + (disable_ligatures ? "L" : "-");
    MobPtr proto;
    {
        std::lock_guard<std::mutex> lock(mu);
        auto found = cache.find(key);
        if (found != cache.end()) proto = found->second;
    }
    if (!proto) {
        proto = build_markup(text, font_size, font, weight, slant, color, justify, line_spacing, gradient, height, width, should_center, disable_ligatures);
        std::lock_guard<std::mutex> lock(mu);
        if (cache.size() >= 512) cache.clear();
        cache[key] = proto;
    }
    return proto->copy();
}

// ------------------------------------------------------------------ ImageMobject
MobPtr ImageMobject(const std::string& file_name, double scale_to_resolution, bool invert) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const ImageData>> cache;
    std::string key = file_name + (invert ? "\ninverted" : "");
    std::shared_ptr<const ImageData> data;
    {
        std::lock_guard<std::mutex> lock(mu);
        auto it = cache.find(key);
        if (it != cache.end()) data = it->second;
    }
    if (!data) {
        // utils/file_ops.py seek_full_path_from_defaults: the name as given, then assets_dir (./) / name with the extensions
        // "", .jpg, .jpeg, .png, .gif, .ico (utils/images.py:27); the C++ engine reads PNG files, so the first of them that
        // exists and reads is taken. An assets/ folder is searched too.
        std::vector<std::string> candidates = {file_name};
        for (const char* dir : {"", "assets/"})
            for (const char* ext : {"", ".jpg", ".jpeg", ".png", ".gif", ".ico"}) candidates.push_back(std::string(dir) + file_name + ext);
        cairo_surface_t* png = nullptr;
        std::string why = "no such file";
        for (auto& c : candidates) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(std::filesystem::u8path(c), ec)) continue;
            cairo_surface_t* trial = cairo_image_surface_create_from_png(c.c_str());
            if (cairo_surface_status(trial) == CAIRO_STATUS_SUCCESS) { png = trial; break; }
            why = c + ": " + cairo_status_to_string(cairo_surface_status(trial));
            cairo_surface_destroy(trial);
        }
        if (!png) throw std::runtime_error("ImageMobject: cannot read " + file_name + " (" + why + "; the C++ engine reads PNG files)");
        auto im = std::make_shared<ImageData>();
        im->width = cairo_image_surface_get_width(png);
        im->height = cairo_image_surface_get_height(png);
        int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, im->width);
        im->pixels.assign((size_t)stride * im->height, 0);
        cairo_surface_t* argb = cairo_image_surface_create_for_data(im->pixels.data(), CAIRO_FORMAT_ARGB32, im->width, im->height, stride);
        cairo_t* cr = cairo_create(argb);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr, png, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(argb);
        cairo_surface_destroy(argb);
        cairo_surface_destroy(png);
        if (invert)  // 255 - colour, on premultiplied pixels: alpha - value
            for (int y = 0; y < im->height; ++y)
                for (int x = 0; x < im->width; ++x) {
                    unsigned char* px = &im->pixels[(size_t)y * stride + 4 * (size_t)x];
                    for (int ch = 0; ch < 3; ++ch) px[ch] = (unsigned char)(px[3] - px[ch]);
                }
        data = im;
        // (by size, not by count: a scene made of a hundred computed pictures reads each of them once, not at every frame)
        static size_t bytes = 0;
        std::lock_guard<std::mutex> lock(mu);
        if (bytes + data->pixels.size() > ((size_t)1 << 30)) { cache.clear(); bytes = 0; }
        cache[key] = data;
        bytes += data->pixels.size();
    }
    return ImageMobjectFromData(data, scale_to_resolution);
}

MobPtr ImageMobjectFromData(std::shared_ptr<const ImageData> data, double scale_to_resolution) {
    auto m = VMobject::make("ImageMobject");
    double height = scale_to_resolution > 0 ? data->height / scale_to_resolution * 8.0 : 3.0, width = height * data->width / data->height;
    m->points = {{-width / 2, height / 2, 0}, {width / 2, height / 2, 0}, {-width / 2, -height / 2, 0}, {width / 2, -height / 2, 0}};
    m->image = data;
    m->fill_opacity = 1;
    m->stroke_width = 0;
    return m;
}

MobPtr SurroundingRectangle(const VMobject& m, double buff_x, double buff_y, double corner_radius) {
    double w = m.width() + 2 * buff_x, h = m.height() + 2 * buff_y;
    auto r = corner_radius != 0 ? RoundedRectangle(w, h, corner_radius) : Rectangle(w, h);
    r->type_name = "SurroundingRectangle";
    r->move_to(m.get_center());
    style_stroke(*r, C("YELLOW"));
    return r;
}

MobPtr SurroundingRectangle(const VMobject& m, double buff, double corner_radius) { return SurroundingRectangle(m, buff, buff, corner_radius); }

MobPtr BackgroundRectangle(const VMobject& m, double buff_x, double buff_y, double fill_opacity, double corner_radius) {
    double w = m.width() + 2 * buff_x, h = m.height() + 2 * buff_y;
    auto r = corner_radius != 0 ? RoundedRectangle(w, h, corner_radius) : Rectangle(w, h);
    r->type_name = "BackgroundRectangle";
    r->move_to(m.get_center());
    r->stroke_width = 0;
    r->stroke_opacity = 0;
    r->fill_color = r->stroke_color = Color{frame_config().background[0], frame_config().background[1], frame_config().background[2], 1};  // config.background_color
    r->fill_opacity = fill_opacity;
    r->attrs["original_fill_opacity"] = fill_opacity;  // pointwise_become_partial only fades the fill
    return r;
}

MobPtr BackgroundRectangle(const VMobject& m, double buff, double fill_opacity) { return BackgroundRectangle(m, buff, buff, fill_opacity, 0); }

MobPtr Underline(const VMobject& m, double buff) {
    Vec3 lo, hi;
    m.bounding_box(lo, hi);
    auto l = Line({lo.x, lo.y - buff, 0}, {hi.x, lo.y - buff, 0});
    l->type_name = "Underline";
    return l;
}

MobPtr ArcBetweenPoints(const Vec3& s, const Vec3& e, double angle) {
    auto m = Line(s, e, 0, angle);
    m->type_name = "ArcBetweenPoints";
    return m;
}

MobPtr CurvedArrow(const Vec3& s, const Vec3& e, double angle, bool both, double tip_length, const std::string& tip_shape,
                   const std::string& tip_shape_start, const TipStyle& tip_style) {
    auto m = ArcBetweenPoints(s, e, angle);
    m->type_name = both ? "CurvedDoubleArrow" : "CurvedArrow";
    m->attrs["tip_length"] = tip_length;
    // Manim's add_tip: the tip points along the last handle, then the whole arc is rotated and scaled
    // (put_start_and_end_on) so that it ends at the base of the tip.
    if (m->points.size() < 4) return m;
    add_tip(*m, tip_shape, -1, -1, false, tip_style);
    if (both) add_tip(*m, tip_shape_start, -1, -1, true, tip_style);
    return m;
}

MobPtr Cross(const VMobject* m, double sw, double sf) {
    Vec3 lo{-1, -1, 0}, hi{1, 1, 0};
    if (m) m->bounding_box(lo, hi);
    auto a = Line({lo.x, hi.y, 0}, {hi.x, lo.y, 0}), b = Line({hi.x, hi.y, 0}, {lo.x, lo.y, 0});
    auto g = VGroup({a, b});
    g->type_name = "Cross";
    g->set_stroke(C("RED"), sw);
    g->scale(sf);
    return g;
}

// ------------------------------------------------------------------ more arcs and polygons
double arc_angle_for_radius(const Vec3& a, const Vec3& b, double radius, double fallback) {
    double sign = radius < 0 ? -2 : 2, half = (a - b).norm() / 2;
    radius = std::abs(radius);
    if (radius <= 0) return fallback;
    if (radius < half) throw std::runtime_error("ArcBetweenPoints called with a radius that is smaller than half the distance between the points.");
    return std::acos(std::sqrt(std::max(0.0, radius * radius - half * half)) / radius) * sign;
}

MobPtr AnnularSector(double ri, double ro, double angle, double start_angle) {
    auto m = VMobject::make("AnnularSector");
    auto inner = Arc(ri, start_angle, angle), outer = Arc(ro, start_angle, angle);
    outer->reverse_points();
    m->points = inner->points;
    m->add_line_to(outer->points.front());
    m->points.insert(m->points.end(), outer->points.begin(), outer->points.end());
    m->add_line_to(inner->points.front());
    style_filled(*m, C("WHITE"));
    return m;
}

MobPtr AnnotationDot(const Vec3& point, double radius, double stroke_width) {
    auto m = Dot(point, radius);
    m->type_name = "AnnotationDot";
    m->stroke_width = stroke_width;
    m->stroke_color = C("WHITE");
    m->fill_color = C("BLUE");
    return m;
}

MobPtr CubicBezier(const Vec3& a, const Vec3& h1, const Vec3& h2, const Vec3& b) {
    auto m = VMobject::make("CubicBezier");
    m->add_cubic(a, h1, h2, b);
    style_stroke(*m, C("WHITE"));
    return m;
}

MobPtr ArcPolygon(const std::vector<Vec3>& v, double angle, double radius, const std::vector<std::pair<double, double>>* arc_config) {
    // Like Manim: the arcs are submobjects and the polygon repeats their points as its own outline.
    auto m = VMobject::make("ArcPolygon");
    size_t n = v.size();
    for (size_t k = 0; k < n && n >= 2; ++k) {
        const Vec3& a = v[k];
        const Vec3& b = v[(k + 1) % n];
        double ang = angle, rad = radius;
        if (arc_config && k < arc_config->size()) { ang = (*arc_config)[k].first; rad = (*arc_config)[k].second; }  // arc_config: per arc
        auto arc = ArcBetweenPoints(a, b, rad != 0 ? arc_angle_for_radius(a, b, rad, ang) : ang);
        m->points.insert(m->points.end(), arc->points.begin(), arc->points.end());
        m->add(arc);
    }
    style_stroke(*m, C("WHITE"));
    return m;
}

MobPtr Polygram(const std::vector<std::vector<Vec3>>& groups) {
    auto m = VMobject::make("Polygram");
    for (auto& g : groups)
        for (size_t i = 0; i < g.size() && g.size() >= 2; ++i) {
            const Vec3& a = g[i];
            const Vec3& b = g[(i + 1) % g.size()];
            m->add_cubic(a, lerp(a, b, 1.0 / 3), lerp(a, b, 2.0 / 3), b);
        }
    style_stroke(*m, C("BLUE"));
    return m;
}

MobPtr RegularPolygram(int num_vertices, int density, double radius, double start_angle) {
    num_vertices = std::max(num_vertices, 2);
    density = std::max(density, 1);
    int num_gons = std::gcd(num_vertices, density);
    num_vertices /= num_gons;
    density /= num_gons;
    // regular_vertices: without a start angle the first vertex is on the right (even n) or on top (odd n)
    if (start_angle < -1e8) start_angle = num_vertices % 2 == 0 ? 0 : TAU / 4;
    auto group = [&](double a0) {
        std::vector<Vec3> reg, out;
        for (int k = 0; k < num_vertices; ++k) {
            double a = a0 + TAU * k / num_vertices;
            reg.push_back({radius * std::cos(a), radius * std::sin(a), 0});
        }
        int i = 0;
        do { out.push_back(reg[i]); i = (i + density) % num_vertices; } while (i != 0);
        return out;
    };
    std::vector<std::vector<Vec3>> groups;
    for (int i = 0; i < num_gons; ++i) groups.push_back(group(start_angle + (double)i / num_gons * TAU / num_vertices));
    auto m = Polygram(groups);
    m->type_name = "RegularPolygram";
    return m;
}

MobPtr ConvexHull(const std::vector<Vec3>& points) {
    std::vector<Vec3> p = points, h;
    for (auto& q : p) q.z = 0;
    std::sort(p.begin(), p.end(), [](const Vec3& a, const Vec3& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) h = p;
    else {  // Andrew's monotone chain, counter-clockwise
        auto cross = [](const Vec3& o, const Vec3& a, const Vec3& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
        for (size_t i = 0; i < p.size(); ++i) {
            while (h.size() >= 2 && cross(h[h.size() - 2], h.back(), p[i]) <= 0) h.pop_back();
            h.push_back(p[i]);
        }
        size_t lower = h.size() + 1;
        for (size_t i = p.size() - 1; i-- > 0;) {
            while (h.size() >= lower && cross(h[h.size() - 2], h.back(), p[i]) <= 0) h.pop_back();
            h.push_back(p[i]);
        }
        h.pop_back();
    }
    auto m = Polygram({h});
    m->type_name = "ConvexHull";
    return m;
}

// shoelace_direction over the start anchors
static bool clockwise(const std::vector<Vec3>& pts) {
    double area = 0;
    for (size_t i = 0; i + 4 < pts.size(); i += 4) area += (pts[i + 4].x - pts[i].x) * (pts[i].y + pts[i + 4].y) / 2;
    return area > 0;
}

MobPtr Cutout(const VMobject& main_shape, const std::vector<MobPtr>& holes) {
    auto m = VMobject::make("Cutout");
    m->points = main_shape.points;
    bool hole_cw = !clockwise(main_shape.points);  // holes run the other way round, so the winding rule leaves them empty
    for (auto& h : holes) {
        if (!h) continue;
        if (clockwise(h->points) != hole_cw) std::reverse(h->points.begin(), h->points.end());  // force_direction reverses the hole itself
        m->points.insert(m->points.end(), h->points.begin(), h->points.end());
    }
    style_stroke(*m, C("WHITE"));
    return m;
}

MobPtr ScreenRectangle(double aspect_ratio, double height) {
    auto m = Rectangle(aspect_ratio * height, height);
    m->type_name = "ScreenRectangle";
    return m;
}

MobPtr FullScreenRectangle(double aspect_ratio, double height) {
    auto m = ScreenRectangle(aspect_ratio, height);
    m->type_name = "FullScreenRectangle";
    if (m->height() > 0) m->scale(frame_config().height / m->height());  // self.height = config.frame_height
    return m;
}

// ------------------------------------------------------------------ lines and angles
MobPtr TangentLine(const VMobject& vmob, double alpha, double length, double d_alpha) {
    Vec3 p1 = vmob.point_from_proportion(clamp01(alpha - d_alpha)), p2 = vmob.point_from_proportion(clamp01(alpha + d_alpha));
    auto m = Line(p1, p2);
    m->type_name = "TangentLine";
    double len = (p2 - p1).norm();
    if (len > 1e-15) m->scale(length / len);
    return m;
}

MobPtr Elbow(double width, double angle) {
    auto m = VMobject::make("Elbow");
    m->set_points_as_corners({UP, UP + RIGHT, RIGHT});
    m->scale(width, ORIGIN);  // scale_to_fit_width(width, about_point=ORIGIN); the corner is 1 wide
    m->rotate(angle, OUT, ORIGIN);
    style_stroke(*m, C("WHITE"));
    return m;
}

void line_ends(const VMobject& line, Vec3& start, Vec3& end) {
    if (!line.has_points()) {  // DashedLine: first dash to last dash
        // (asked only then: the family of an axis with numbers is large, and coords_to_point comes here three times a point)
        auto fam = line.family_with_points();
        if (!fam.empty()) {
            start = fam.front()->points.front();
            end = fam.back()->points.back();
            return;
        }
    }
    start = line.start_point();
    end = line.end_point();
    int tips = 0;
    for (auto& sm : line.submobjects) {
        if (!is_arrow_tip(*sm) || !sm->has_points()) continue;
        auto st = sm->attrs.find("at_start");  // tagged by add_tip; the others: the first is the end tip, the next the start tip
        if (st != sm->attrs.end()) (st->second != 0 ? start : end) = sm->points.front();
        else (tips++ == 0 ? end : start) = sm->points.front();
    }
}

bool arc_center_of(const VMobject& arc, Vec3& center) {
    if (arc.points.size() < 4) { center = ORIGIN; return false; }
    const Vec3 &a1 = arc.points[0], &h1 = arc.points[1], &h2 = arc.points[2], &a2 = arc.points[3];
    if ((a1 - a2).norm() == 0) { center = a1; return true; }  // radius zero: the centre is that point
    Vec3 t1 = h1 - a1, t2 = h2 - a2;
    Vec3 n1 = {-t1.y, t1.x, 0}, n2 = {-t2.y, t2.x, 0};  // rotate_vector(t, TAU / 4)
    // line_intersection((a1, a1 + n1), (a2, a2 + n2)): xy only
    double d = n1.x * n2.y - n1.y * n2.x;
    if (std::abs(d) < 1e-12) { center = ORIGIN; return false; }
    double s = ((a2.x - a1.x) * n2.y - (a2.y - a1.y) * n2.x) / d;
    center = {a1.x + s * n1.x, a1.y + s * n1.y, 0};
    return true;
}

static bool line_intersection(const Vec3& a1, const Vec3& a2, const Vec3& b1, const Vec3& b2, Vec3& out) {
    double d = (a1.x - a2.x) * (b1.y - b2.y) - (a1.y - a2.y) * (b1.x - b2.x);
    if (std::abs(d) < 1e-12) return false;  // parallel
    double ca = a1.x * a2.y - a1.y * a2.x, cb = b1.x * b2.y - b1.y * b2.x;
    out = {(ca * (b1.x - b2.x) - (a1.x - a2.x) * cb) / d, (ca * (b1.y - b2.y) - (a1.y - a2.y) * cb) / d, 0};
    return true;
}

MobPtr Angle(const VMobject& l1, const VMobject& l2, double radius, double q1, double q2, bool other_angle, bool dot,
             double dot_radius, double dot_distance, const Color& dot_color, bool elbow) {
    auto m = VMobject::make("Angle");
    style_stroke(*m, C("WHITE"));
    Vec3 s1, e1, s2, e2, inter;
    line_ends(l1, s1, e1);
    line_ends(l2, s2, e2);
    if (!line_intersection(s1, e1, s2, e2, inter)) return m;  // parallel lines: an angle of 0 without points
    if (radius < 0) {
        double d = std::min(((q1 == 1 ? e1 : s1) - inter).norm(), ((q2 == 1 ? e2 : s2) - inter).norm());
        radius = d < 0.6 ? 2.0 / 3 * d : 0.4;
    }
    Vec3 u1 = (e1 - s1).normalized() * (q1 * radius), u2 = (e2 - s2).normalized() * (q2 * radius);
    Vec3 a1 = inter + u1, a2 = inter + u2;
    if (elbow) {
        m->set_points_as_corners({a1, inter + u1 + u2, a2});
        return m;
    }
    double ang1 = std::atan2(u1.y, u1.x), ang2 = std::atan2(u2.y, u2.x);
    double value = !other_angle ? (ang2 > ang1 ? ang2 - ang1 : TAU - (ang1 - ang2))
                                : (ang2 < ang1 ? ang2 - ang1 : -TAU + (ang2 - ang1));
    m->attrs["angle_value"] = value;  // Angle.angle_value, for get_value()
    auto arc = Arc(radius, ang1, value, 9, inter);
    if (dot) {
        Vec3 dir = (arc->get_center() - inter).normalized();
        auto d = Dot(inter + dir * (radius * dot_distance), dot_radius < 0 ? radius / 10 : dot_radius);
        d->set_color(dot_color);
        m->add(d);
    }
    m->points = arc->points;
    return m;
}

MobPtr RightAngle(const VMobject& l1, const VMobject& l2, double length, double q1, double q2) {
    auto m = Angle(l1, l2, length, q1, q2, false, false, -1, 0.55, Color{1, 1, 1, 1}, true);
    m->type_name = "RightAngle";
    return m;
}

// ------------------------------------------------------------------ SVG paths and Brace
// svgelements' Arc (SVG endpoint parameterisation) approximated by quadratic curves the way Path.approximate_arcs_with_quads()
// does (error 0.1); the quadratics are appended as cubics, like the Q command.
static void svg_arc_to(std::vector<Vec3>& out, const Vec3& start, double rx, double ry, double rotation_deg, bool large_arc, bool sweep_flag,
                       const Vec3& end) {
    auto quad = [&](const Vec3& a, const Vec3& q, const Vec3& e) { out.insert(out.end(), {a, (a + q * 2) / 3, (q * 2 + e) / 3, e}); };
    rx = std::fabs(rx); ry = std::fabs(ry);
    if ((start - end).norm() <= 1e-12 || rx == 0 || ry == 0) {
        if (rx == 0 || ry == 0) out.insert(out.end(), {start, lerp(start, end, 1.0 / 3), lerp(start, end, 2.0 / 3), end});  // SVG: a straight line
        return;
    }
    double cosr = std::cos(rotation_deg * DEGREES), sinr = std::sin(rotation_deg * DEGREES);
    double dx = (start.x - end.x) / 2, dy = (start.y - end.y) / 2;
    double x1p = cosr * dx + sinr * dy, y1p = -sinr * dx + cosr * dy;
    double check = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry);
    if (check > 1) { rx *= std::sqrt(check); ry *= std::sqrt(check); }
    double rx_sq = rx * rx, ry_sq = ry * ry, t1 = rx_sq * y1p * y1p, t2 = ry_sq * x1p * x1p;
    double c = std::sqrt(std::fabs((rx_sq * ry_sq - t1 - t2) / (t1 + t2)));
    if (large_arc == sweep_flag) c = -c;
    double cxp = c * rx * y1p / ry, cyp = -c * ry * x1p / rx;
    double cx = cosr * cxp - sinr * cyp + (start.x + end.x) / 2, cy = sinr * cxp + cosr * cyp + (start.y + end.y) / 2;
    double ux = (x1p - cxp) / rx, uy = (y1p - cyp) / ry, vx = (-x1p - cxp) / rx, vy = (-y1p - cyp) / ry;
    double n = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy)), dd = std::clamp((ux * vx + uy * vy) / n, -1.0, 1.0);
    double delta = std::acos(dd) / DEGREES;
    if (ux * vy - uy * vx < 0) delta = -delta;
    delta = std::fmod(delta, 360.0);
    if (delta < 0) delta += 360.0;  // Python's %
    if (!sweep_flag) delta -= 360.0;
    double sweep = delta * DEGREES, rot = std::atan2(std::sin(rotation_deg * DEGREES), std::cos(rotation_deg * DEGREES));  // get_rotation(): the angle from the centre to prx
    // point_at_t / t_at_point of svgelements
    auto at_t = [&](double t) { return Vec3{cx + rx * std::cos(t) * std::cos(rot) - ry * std::sin(t) * std::sin(rot),
                                            cy + rx * std::cos(t) * std::sin(rot) + ry * std::sin(t) * std::cos(rot), 0}; };
    auto t_adjust = [&](double angle) {
        double t = std::atan2(rx * std::tan(angle), ry);
        double m = std::fmod(std::fabs(angle), TAU);
        if (3 * TAU / 4 >= m && m > TAU / 4) t += TAU / 2;
        return t;
    };
    auto t_at_point = [&](const Vec3& p) { return t_adjust(std::atan2(p.y - cy, p.x - cx) - rot); };
    // get_start_t: t_at_point(point_at_angle(angle to start))
    double a0 = std::atan2(start.y - cy, start.x - cx) - rot;
    Vec3 ps = rx == ry ? at_t(a0) : at_t(t_adjust(a0));
    double current_t = t_at_point(ps);
    int required = (int)std::ceil(std::fabs(sweep) / (TAU * 0.1));
    if (required == 0) return;
    double t_slice = sweep / required;
    Vec3 p_start = start;
    for (int k = 0; k < required; ++k) {
        double next_t = current_t + t_slice, mid_t = (next_t + current_t) / 2;
        Vec3 p_end = k == required - 1 ? end : at_t(next_t);
        double alpha = (4.0 - std::cos(t_slice)) / 3.0;
        Vec3 q{cx + alpha * (rx * std::cos(mid_t) * std::cos(rot) - ry * std::sin(mid_t) * std::sin(rot)),
               cy + alpha * (rx * std::cos(mid_t) * std::sin(rot) + ry * std::sin(mid_t) * std::cos(rot)), 0};
        quad(p_start, q, p_end);
        p_start = p_end;
        current_t = next_t;
    }
}

std::vector<Vec3> svg_path_points(const std::string& d) {
    std::vector<Vec3> out;
    Vec3 cur, start;
    size_t i = 0;
    char cmd = 0;
    auto skip = [&] { while (i < d.size() && (std::isspace((unsigned char)d[i]) || d[i] == ',')) ++i; };
    auto number = [&](double& v) {
        skip();
        size_t b = i;
        if (i < d.size() && (d[i] == '+' || d[i] == '-')) ++i;
        bool dot = false, digits = false;
        while (i < d.size() && (std::isdigit((unsigned char)d[i]) || (d[i] == '.' && !dot))) {
            if (d[i] == '.') dot = true; else digits = true;
            ++i;
        }
        if (!digits) { i = b; return false; }
        if (i < d.size() && (d[i] == 'e' || d[i] == 'E')) {
            size_t e = i + 1;
            if (e < d.size() && (d[e] == '+' || d[e] == '-')) ++e;
            if (e < d.size() && std::isdigit((unsigned char)d[e])) {
                while (e < d.size() && std::isdigit((unsigned char)d[e])) ++e;
                i = e;
            }
        }
        v = std::strtod(d.substr(b, i - b).c_str(), nullptr);
        return true;
    };
    auto line = [&](const Vec3& p) {
        out.insert(out.end(), {cur, lerp(cur, p, 1.0 / 3), lerp(cur, p, 2.0 / 3), p});
        cur = p;
    };
    Vec3 last_ctrl;        // second control point of the previous curve, for the shorthand commands S and T
    char last_curve = 0;   // 'C' or 'Q' when the previous command was such a curve
    for (;;) {
        skip();
        if (i >= d.size()) break;
        if (std::isalpha((unsigned char)d[i])) cmd = d[i++];
        else if (!cmd) break;
        bool rel = std::islower((unsigned char)cmd) != 0;
        char c = (char)std::toupper((unsigned char)cmd);
        Vec3 base = rel ? cur : ORIGIN;
        double a[6];
        int need = c == 'M' || c == 'L' || c == 'T' ? 2 : c == 'H' || c == 'V' ? 1 : c == 'C' ? 6 : c == 'S' || c == 'Q' ? 4 : 0;
        if (c == 'Z') {
            if ((cur - start).norm() > 1e-4) line(start);
            cur = start;
            cmd = 0;
            last_curve = 0;
            continue;
        }
        char prev_curve = last_curve;
        last_curve = 0;
        if (c == 'A') {  // rx ry x-axis-rotation large-arc-flag sweep-flag x y
            double r[3], f[2], ex, ey;
            auto flag = [&](double& v) { skip(); if (i < d.size() && (d[i] == '0' || d[i] == '1')) { v = d[i++] - '0'; return true; } return false; };
            if (!(number(r[0]) && number(r[1]) && number(r[2]) && flag(f[0]) && flag(f[1]) && number(ex) && number(ey))) break;
            Vec3 e = base + Vec3{ex, ey, 0};
            svg_arc_to(out, cur, r[0], r[1], r[2], f[0] != 0, f[1] != 0, e);
            cur = e;
            continue;
        }
        bool ok = need > 0;
        for (int k = 0; k < need && ok; ++k) ok = number(a[k]);
        if (!ok) break;  // unsupported command or malformed numbers
        if (c == 'M') {
            cur = start = base + Vec3{a[0], a[1], 0};
            cmd = rel ? 'l' : 'L';  // further coordinate pairs are lines
        } else if (c == 'L') line(base + Vec3{a[0], a[1], 0});
        else if (c == 'H') line({rel ? cur.x + a[0] : a[0], cur.y, 0});
        else if (c == 'V') line({cur.x, rel ? cur.y + a[0] : a[0], 0});
        else if (c == 'C' || c == 'S') {
            Vec3 h1, h2, e;
            if (c == 'C') { h1 = base + Vec3{a[0], a[1], 0}; h2 = base + Vec3{a[2], a[3], 0}; e = base + Vec3{a[4], a[5], 0}; }
            else { h1 = prev_curve == 'C' ? cur * 2 - last_ctrl : cur; h2 = base + Vec3{a[0], a[1], 0}; e = base + Vec3{a[2], a[3], 0}; }
            out.insert(out.end(), {cur, h1, h2, e});
            cur = e;
            last_ctrl = h2;
            last_curve = 'C';
        } else {  // Q, T: a quadratic curve as a cubic one
            Vec3 q, e;
            if (c == 'Q') { q = base + Vec3{a[0], a[1], 0}; e = base + Vec3{a[2], a[3], 0}; }
            else { q = prev_curve == 'Q' ? cur * 2 - last_ctrl : cur; e = base + Vec3{a[0], a[1], 0}; }
            out.insert(out.end(), {cur, (cur + q * 2) / 3, (q * 2 + e) / 3, e});
            cur = e;
            last_ctrl = q;
            last_curve = 'Q';
        }
    }
    return out;
}

MobPtr Brace(const VMobject& mobject, const Vec3& direction, double buff, double sharpness, size_t* tip_index) {
    // Manim's brace outline; the two h commands are the straight sections that grow with the width.
    static const char* parts[] = {
        "m0.01216 0c-0.01152 0-0.01216 6.103e-4 -0.01216 0.01311v0.007762c0.06776 0.122 0.1799 0.1455 0.2307 0.1455h",
        "c0.03046 3.899e-4 0.07964 0.00449 0.1246 0.02636 0.0537 0.02695 0.07418 0.05816 0.08648 0.07769 0.001562 0.002538 "
        "0.004539 0.002563 0.01098 0.002563 0.006444-2e-8 0.009421-2.47e-5 0.01098-0.002563 0.0123-0.01953 0.03278-0.05074 "
        "0.08648-0.07769 0.04491-0.02187 0.09409-0.02597 0.1246-0.02636h",
        "c0.05077 0 0.1629-0.02346 0.2307-0.1455v-0.007762c-1.78e-6 -0.0125-6.365e-4 -0.01311-0.01216-0.01311-0.006444-3.919e-8 "
        "-0.009348 2.448e-5 -0.01091 0.002563-0.0123 0.01953-0.03278 0.05074-0.08648 0.07769-0.04491 0.02187-0.09416 0.02597"
        "-0.1246 0.02636h",
        "c-0.04786 0-0.1502 0.02094-0.2185 0.1256-0.06833-0.1046-0.1706-0.1256-0.2185-0.1256h",
        "c-0.03046-3.899e-4 -0.07972-0.004491-0.1246-0.02636-0.0537-0.02695-0.07418-0.05816-0.08648-0.07769-0.001562-0.002538"
        "-0.004467-0.002563-0.01091-0.002563z"};
    const double default_min_width = 0.90552;
    double angle = -std::atan2(direction.x, direction.y) + PI;
    auto turned = mobject.copy();
    turned->rotate(-angle, OUT, ORIGIN);
    Vec3 left = turned->get_critical_point(DL), right = turned->get_critical_point(DR);
    double target_width = right.x - left.x;
    double linear = std::max(0.0, (target_width * sharpness - default_min_width) / 2);
    std::ostringstream path;
    path.precision(17);
    path << parts[0] << linear << parts[1] << linear << parts[2] << -linear << parts[3] << -linear << parts[4];
    auto m = VMobject::make("Brace");
    m->points = svg_path_points(path.str());
    style_filled(*m, C("WHITE"));
    m->rotate(PI, RIGHT);  // flip(RIGHT): SVG's y axis points down
    for (auto& p : m->points) p.z = 0;
    {  // the point closest to the middle of the lower edge
        Vec3 bottom = m->get_critical_point(DOWN);
        size_t tip = 0;
        for (size_t i = 1; i < m->points.size(); ++i)
            if ((m->points[i] - bottom).norm() < (m->points[tip] - bottom).norm()) tip = i;
        m->attrs["tip_index"] = (double)tip;  // Brace.get_tip / get_direction
        if (tip_index) *tip_index = tip;
    }
    m->stretch_to_fit(target_width, 0);
    m->shift(left - m->get_critical_point(UL) + DOWN * buff);
    m->rotate(angle, OUT, ORIGIN);
    return m;
}

MobPtr BraceBetweenPoints(const Vec3& p1, const Vec3& p2, const Vec3& direction, double buff, double sharpness) {
    Vec3 dir = direction;
    if (dir.norm() < 1e-12) dir = {(p2 - p1).y, -(p2 - p1).x, 0};
    auto m = Brace(*Line(p1, p2), dir, buff, sharpness);
    m->type_name = "BraceBetweenPoints";
    return m;
}

// ------------------------------------------------------------------ DashedVMobject
// VMobject.get_subcurve: the part of the outline between two proportions (by curve index, not by length).
static std::vector<Vec3> subcurve_points(const std::vector<Vec3>& pts, double a, double b) {
    VMobject src, dst;
    src.points = pts;
    a = clamp01(a);
    b = clamp01(b);
    dst.pointwise_become_partial(src, a, b);
    int n = (int)(pts.size() / 4);
    auto index = [n](double v) { return v >= 1 ? n - 1 : v <= 0 ? 0 : (int)(v * n); };
    size_t curves = (size_t)std::max(1, index(b) - index(a) + 1);
    if (dst.points.size() > curves * 4) dst.points.resize(curves * 4);  // drop the padding
    return dst.points;
}

bool arc_parameters(const VMobject& arc, Vec3& center, double& radius, double& start_angle, double& angle) {
    size_t n = arc.num_curves();
    if (n == 0) return false;
    // circumcentre of the start, the middle of the first curve and the end of the first curve
    auto bez = [&](double t) {
        double u = 1 - t;
        return arc.points[0] * (u * u * u) + arc.points[1] * (3 * u * u * t) + arc.points[2] * (3 * u * t * t) + arc.points[3] * (t * t * t);
    };
    Vec3 a = arc.points[0], b = bez(0.5), c = arc.points[3];
    double d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
    if (std::abs(d) < 1e-12) return false;
    double a2 = a.x * a.x + a.y * a.y, b2 = b.x * b.x + b.y * b.y, c2 = c.x * c.x + c.y * c.y;
    center = {(a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d, (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d, 0};
    radius = (a - center).norm();
    start_angle = std::atan2(a.y - center.y, a.x - center.x);
    angle = 0;
    for (size_t i = 0; i < n; ++i) {
        Vec3 p = arc.points[4 * i] - center, q = arc.points[4 * i + 3] - center;
        angle += std::atan2(p.x * q.y - p.y * q.x, p.x * q.x + p.y * q.y);
    }
    return true;
}

MobPtr ArcPolygonFromArcs(const std::vector<MobPtr>& arcs) {
    auto m = VMobject::make("ArcPolygonFromArcs");
    style_stroke(*m, C("WHITE"));
    for (auto& a : arcs) m->add(a);
    for (size_t i = 0; i < arcs.size(); ++i) {
        auto& a1 = *arcs[i];
        auto& a2 = *arcs[(i + 1) % arcs.size()];
        if (!a1.has_points() || !a2.has_points()) continue;
        m->points.insert(m->points.end(), a1.points.begin(), a1.points.end());
        auto line = Line(a1.points.back(), a2.points.front());
        double len = a1.arc_length();
        if (len < 1e-12) continue;
        line->insert_n_curves((int)(a1.num_curves() * ((a1.points.back() - a2.points.front()).norm() / len)));
        m->points.insert(m->points.end(), line->points.begin(), line->points.end());
    }
    return m;
}

MobPtr TangentialArc(const VMobject& line1, const VMobject& line2, double radius, int corner1, int corner2) {
    Vec3 s1, e1, s2, e2, x;
    line_ends(line1, s1, e1);
    line_ends(line2, s2, e2);
    if (!line_intersection(s1, e1, s2, e2, x)) throw std::runtime_error("TangentialArc: the lines are parallel");
    Vec3 u1 = (e1 - s1).normalized() * corner1, u2 = (e2 - s2).normalized() * corner2;
    double corner_angle = std::acos(std::max(-1.0, std::min(1.0, u1.dot(u2))));
    double dist = radius / std::tan(corner_angle / 2);
    Vec3 t1 = x + u1 * dist, t2 = x + u2 * dist;
    bool first = u1.x * u2.y - u1.y * u2.x < 0;
    Vec3 start = first ? t1 : t2, end = first ? t2 : t1;
    // ArcBetweenPoints(radius=...): the angle follows from the chord
    double half = (start - end).norm() / 2;
    double angle = 2 * std::asin(std::max(-1.0, std::min(1.0, half / radius)));
    auto m = ArcBetweenPoints(start, end, angle);
    m->type_name = "TangentialArc";
    return m;
}

MobPtr ArcBrace(const VMobject& arc, const Vec3& direction, double buff, double sharpness) {
    Vec3 center;
    double radius, start_angle, angle;
    // brace.py:448: the constructor's start_angle / angle / radius are used (stale after a rotate), only the centre is geometry
    if (!arc_parameters(arc, center, radius, start_angle, angle)) throw std::runtime_error("ArcBrace needs an arc");
    if (arc.attrs.count("arc_radius")) { start_angle = arc.attrs.at("arc_start_angle"); angle = arc.attrs.at("arc_angle"); radius = arc.attrs.at("arc_radius"); }
    auto line = Line(UP * start_angle, UP * (start_angle + angle));
    MobPtr m;
    if (radius >= 1) {
        line->scale(radius, ORIGIN);
        m = Brace(*line, direction, buff, sharpness);
        m->scale(1 / radius, ORIGIN);
    } else {
        m = Brace(*line, direction, buff, sharpness);
    }
    m->type_name = "ArcBrace";
    m->shift(RIGHT * std::log(std::max(radius, 0.3)));
    // apply_complex_function(exp), with the handles pulled to their anchors like VMobject.apply_function
    auto f = [](const Vec3& p) { double r = std::exp(p.x); return Vec3{r * std::cos(p.y), r * std::sin(p.y), p.z}; };
    auto& pts = m->points;
    for (size_t i = 0; i + 3 < pts.size(); i += 4) {
        Vec3 a1 = f(pts[i]), a2 = f(pts[i + 3]);
        Vec3 h1 = f(pts[i] + (pts[i + 1] - pts[i]) * 0.01), h2 = f(pts[i + 3] + (pts[i + 2] - pts[i + 3]) * 0.01);
        pts[i] = a1; pts[i + 1] = a1 + (h1 - a1) * 100; pts[i + 2] = a2 + (h2 - a2) * 100; pts[i + 3] = a2;
    }
    m->shift(center);
    return m;
}

MobPtr CurvesAsSubmobjects(const VMobject& vmobject) {
    auto g = VMobject::make("CurvesAsSubmobjects");
    for (size_t i = 0; i + 3 < vmobject.points.size(); i += 4) {
        auto part = VMobject::make("VMobject");
        part->points.assign(vmobject.points.begin() + i, vmobject.points.begin() + i + 4);
        part->match_style(vmobject);
        g->add(part);
    }
    return g;
}

MobPtr ParametricFunction(const std::string& function, const std::vector<double>& range, bool use_smoothing,
                          const std::vector<double>& discontinuities, double dt, double scale_base, double scale_factor) {
    Lambda f(function);
    return ParametricCurve([f](double t) { return f.point(t); }, range, use_smoothing, discontinuities, dt, scale_base, scale_factor);
}

MobPtr ParametricCurve(const std::function<Vec3(double)>& function, const std::vector<double>& range, bool use_smoothing,
                       const std::vector<double>& discontinuities, double dt, double scale_base, double scale_factor) {
    // scaling.function(np.arange(t1, t2, t_step)), scaling.function(t2): the function is asked at the scaled times
    struct { const std::function<Vec3(double)>& fn; double base, factor;
             Vec3 point(double t) const { return fn(scale_function(base, factor, t)); } } f{function, scale_base, scale_factor};
    double t_min = range.size() > 0 ? range[0] : 0, t_max = range.size() > 1 ? range[1] : 1, step = range.size() > 2 ? range[2] : 0.01;
    if (step == 0) throw std::runtime_error("ParametricFunction: the step of t_range must not be 0");  // numpy: ZeroDivisionError
    auto m = VMobject::make("ParametricFunction");
    style_stroke(*m, C("WHITE"));
    std::vector<double> bounds = {t_min, t_max};
    for (double d : discontinuities)
        if (d >= t_min && d <= t_max) { bounds.push_back(d - dt); bounds.push_back(d + dt); }
    if (!discontinuities.empty()) std::sort(bounds.begin(), bounds.end());  // Manim sorts only with discontinuities: t_range=[1, 0] is empty
    for (size_t b = 0; b + 1 < bounds.size(); b += 2) {
        double t1 = bounds[b], t2 = bounds[b + 1];
        std::vector<Vec3> pts;
        long n = std::max(0L, (long)std::ceil((t2 - t1) / step));  // np.arange(t1, t2, step): numpy's own length formula, no fudge
        for (long k = 0; k < n; ++k) pts.push_back(f.point(t1 + k * step));
        pts.push_back(f.point(t2));
        for (size_t k = 0; k + 1 < pts.size(); ++k) {  // start_new_path + add_points_as_corners
            m->points.push_back(pts[k]);
            m->points.push_back(pts[k] + (pts[k + 1] - pts[k]) * (1.0 / 3));
            m->points.push_back(pts[k] + (pts[k + 1] - pts[k]) * (2.0 / 3));
            m->points.push_back(pts[k + 1]);
        }
    }
    if (use_smoothing) m->make_smooth();
    m->attrs["t_min"] = t_min;
    m->attrs["t_max"] = t_max;
    m->curve = std::make_shared<const std::function<Vec3(double)>>(function);
    return m;
}

MobPtr FunctionGraph(const std::string& function, const std::vector<double>& x_range, bool use_smoothing,
                     const std::vector<double>& discontinuities, double dt) {
    const double frame_x_radius = mc::frame_x_radius();
    auto m = ParametricFunction(function, x_range.size() >= 2 ? x_range : std::vector<double>{-frame_x_radius, frame_x_radius},
                                use_smoothing, discontinuities, dt);
    m->type_name = "FunctionGraph";
    m->stroke_color = m->fill_color = C("PURE_YELLOW");
    return m;
}

MobPtr VectorizedPoint(const Vec3& location, double artificial_width, double artificial_height) {
    auto m = VMobject::make("VectorizedPoint");
    m->attrs["artificial_width"] = artificial_width;
    m->attrs["artificial_height"] = artificial_height;
    m->points = {location};
    m->stroke_color = m->fill_color = Color{0, 0, 0, 1};
    m->stroke_width = 0;
    m->fill_opacity = 0;
    return m;
}

MobPtr DashedVMobject(const VMobject& vmobject, int n, double r, double dash_offset, bool equal_lengths) {
    auto g = VMobject::make("DashedVMobject");
    g->match_style(vmobject);
    // vmobject.is_closed() reads points[0]: an IndexError for a mobject without points (Text, a group)
    if (n > 0 && !vmobject.has_points()) throw std::runtime_error("DashedVMobject: the mobject has no points");
    std::vector<Vec3> pts = vmobject.points;
    pts.resize(pts.size() - pts.size() % 4);
    // An arrow is dashed without its tips (pop_tips), which are added again at the end.
    std::vector<MobPtr> tips;
    for (auto& sm : vmobject.submobjects)
        if (is_arrow_tip(*sm)) tips.push_back(sm->copy());
    if (!tips.empty() && !pts.empty()) {
        Vec3 s, e;
        line_ends(vmobject, s, e);
        VMobject body;
        body.points = pts;
        put_start_and_end_on(body, s, e);
        pts = body.points;
    }
    if (n > 0 && pts.size() >= 4) {
        bool closed = approx(pts.front(), pts.back());
        double dash_len = r / n;
        double void_len = closed ? (1 - r) / n : n == 1 ? 1 - r : (1 - r) / (n - 1);
        double period = dash_len + void_len;
        double phase = (dash_offset - std::floor(dash_offset)) * period;
        double pattern_len = closed ? 1 : 1 + void_len;
        std::vector<double> starts, ends;
        for (int i = 0; i < n; ++i) {
            starts.push_back(std::fmod(i * period + phase, pattern_len));
            ends.push_back(std::fmod(i * period + dash_len + phase, pattern_len));
        }
        if (!closed) {  // dashes that would run past the end of an open curve
            if (ends.back() > 1 && starts.back() > 1) { ends.pop_back(); starts.pop_back(); }
            else if (ends.back() < dash_len) {
                if (starts.back() < 1) {
                    starts.push_back(0);
                    ends.push_back(ends.back());
                    ends[ends.size() - 2] = 1;
                } else starts.back() = 0;
            } else if (starts.back() > 1 - dash_len) ends.back() = 1;
        }
        // equal_lengths: map a proportion of the arc length to a proportion of the curve parameter
        std::vector<double> length_vals{0.0};
        if (equal_lengths)
            for (size_t k = 0; k + 3 < pts.size(); k += 4) {
                Vec3 prev = pts[k];
                for (int j = 1; j < 10; ++j) {
                    Vec3 q = bezier(pts[k], pts[k + 1], pts[k + 2], pts[k + 3], j / 9.0);
                    length_vals.push_back(length_vals.back() + (q - prev).norm());
                    prev = q;
                }
            }
        auto to_param = [&](double proportion) {
            if (!equal_lengths || length_vals.size() < 2 || length_vals.back() <= 0) return proportion;
            double x = proportion * length_vals.back();
            auto it = std::upper_bound(length_vals.begin(), length_vals.end(), x);
            if (it == length_vals.begin()) return 0.0;
            if (it == length_vals.end()) return 1.0;
            size_t hi = it - length_vals.begin(), lo = hi - 1;
            double seg = length_vals[hi] - length_vals[lo], f = seg > 0 ? (x - length_vals[lo]) / seg : 0;
            return (lo + f) / (double)(length_vals.size() - 1);
        };
        for (size_t i = 0; i < starts.size(); ++i) {
            double a = to_param(starts[i]), b = to_param(ends[i]);
            auto dash = VMobject::make("Dash");
            dash->match_style(vmobject);
            // each dash is vmobject.copy() cut to a subcurve: z_index and the (non-tip) submobjects stay
            dash->z_index = vmobject.z_index;
            for (auto& sm : vmobject.submobjects)
                if (!is_arrow_tip(*sm)) dash->submobjects.push_back(sm->copy());
            if (closed && a > b) {  // a dash across the start of a closed curve
                dash->points = subcurve_points(pts, a, 1);
                auto rest = subcurve_points(pts, 0, b);
                dash->points.insert(dash->points.end(), rest.begin(), rest.end());
            } else dash->points = subcurve_points(pts, a, b);
            g->add(dash);
        }
    }
    for (auto& t : tips) g->add(t);
    return g;
}

}  // namespace mc
