#include "mobject.h"

#include <cassert>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace mc {

MobPtr VMobject::make(const std::string& type) {
    auto m = std::make_shared<VMobject>();
    m->type_name = type;
    return m;
}

MobPtr VGroup(const std::vector<MobPtr>& mobs) {
    auto g = VMobject::make("VGroup");
    g->submobjects = mobs;
    return g;
}

MobPtr VMobject::copy() const {
    auto m = std::make_shared<VMobject>(*this);
    for (auto& s : m->submobjects) s = s->copy();
    for (auto& [name, part] : m->hidden_parts) part = part->copy();
    // Manim's deepcopy copies every attribute, target and saved_state included
    if (target) m->target = target->copy();
    if (saved_state) m->saved_state = saved_state->copy();
    return m;
}

void VMobject::become(const VMobject& other) {
    auto c = other.copy();
    auto keep = updaters;  // Manim's become() leaves the updaters alone
    auto keep_sources = updater_sources;  // (remove_updater matches on these)
    bool suspended = updating_suspended;
    // ... and everything else that is not points or colours: the saved state, the target, the 3D flags
    // (add_fixed_in_frame_mobjects survives an always_redraw), the time updater
    auto keep_saved = saved_state, keep_target = target;
    auto keep_time = time_updater;
    bool keep_fif = fixed_in_frame, keep_fo = fixed_orientation, keep_shade = shade_in_3d;
    // ... and the z_index: it only copies points and colours, family member by family member. So the layer given to an
    // always_redraw mobject (`dot = always_redraw(...); dot.set_z_index(3)`) stays, at every frame.
    std::vector<double> z;
    std::function<void(const VMobject&)> read = [&](const VMobject& m) { z.push_back(m.z_index); for (auto& s : m.submobjects) read(*s); };
    read(*this);
    *this = *c;
    updaters = std::move(keep);
    updater_sources = std::move(keep_sources);
    updating_suspended = suspended;
    saved_state = std::move(keep_saved); target = std::move(keep_target); time_updater = std::move(keep_time);
    fixed_in_frame = keep_fif; fixed_orientation = keep_fo; shade_in_3d = keep_shade;
    // (members by their place in the family, as Manim's zip does; a family of another shape keeps only the top one)
    size_t count = 0, at = 0;
    std::function<void(const VMobject&)> size = [&](const VMobject& m) { ++count; for (auto& s : m.submobjects) size(*s); };
    size(*this);
    std::function<void(VMobject&)> write = [&](VMobject& m) { m.z_index = z[at++]; for (auto& s : m.submobjects) write(*s); };
    if (count == z.size()) write(*this);
    else {
        std::function<void(VMobject&)> all = [&](VMobject& m) { m.z_index = z[0]; for (auto& s : m.submobjects) all(*s); };
        if (z[0] != 0) all(*this); else z_index = z[0];
    }
}

// ------------------------------------------------------------------ family
// Manim's get_family ends with remove_list_redundancies (utils/iterables.py:330): a mobject that is in the family twice
// (VGroup(a, VGroup(a, b))) is listed once, at its last place, so shift / scale / rotate treat it once.
template <class M>
static void collect_family(M* m, std::vector<M*>& out) {
    out.push_back(m);
    for (auto& s : m->submobjects) collect_family<M>(s.get(), out);
}
template <class M>
static void remove_list_redundancies(std::vector<M*>& v) {
    if (v.size() < 2) return;
    std::unordered_set<const VMobject*> used;
    used.reserve(v.size());
    bool dup = false;
    for (auto* m : v) if (!used.insert(m).second) { dup = true; break; }
    if (!dup) return;
    used.clear();
    std::vector<M*> rev;
    for (size_t i = v.size(); i-- > 0;) if (used.insert(v[i]).second) rev.push_back(v[i]);
    v.assign(rev.rbegin(), rev.rend());
}
std::vector<VMobject*> VMobject::family() {
    std::vector<VMobject*> out;
    collect_family<VMobject>(this, out);
    remove_list_redundancies(out);
    return out;
}
std::vector<const VMobject*> VMobject::family() const {
    std::vector<const VMobject*> out;
    collect_family<const VMobject>(this, out);
    remove_list_redundancies(out);
    return out;
}
std::vector<VMobject*> VMobject::family_with_points() {
    std::vector<VMobject*> out;
    for (auto* m : family()) if (m->has_points()) out.push_back(m);
    return out;
}
std::vector<const VMobject*> VMobject::family_with_points() const {
    std::vector<const VMobject*> out;
    for (auto* m : family()) if (m->has_points()) out.push_back(m);
    return out;
}

// ------------------------------------------------------------------ points
void VMobject::start_new_path(const Vec3& p) {
    // Manim: an unfinished curve at the end is completed with its start anchor, then the point is appended
    size_t n = points.size();
    if (n % 4) {
        Vec3 last_anchor = points[((n - 1) / 4) * 4];
        points.insert(points.end(), 4 - n % 4, last_anchor);
    }
    points.push_back(p);
}

void VMobject::add_cubic(const Vec3& a, const Vec3& h1, const Vec3& h2, const Vec3& b) {
    if (points.size() % 4 == 1) points.pop_back();
    points.insert(points.end(), {a, h1, h2, b});
}

void VMobject::add_line_to(const Vec3& p) {
    Vec3 last = points.empty() ? ORIGIN : points.back();
    add_cubic(last, lerp(last, p, 1.0 / 3), lerp(last, p, 2.0 / 3), p);
}

void VMobject::set_points_as_corners(const std::vector<Vec3>& c) {
    points.clear();
    for (size_t i = 0; i + 1 < c.size(); ++i)
        points.insert(points.end(), {c[i], lerp(c[i], c[i + 1], 1.0 / 3), lerp(c[i], c[i + 1], 2.0 / 3), c[i + 1]});
}

bool VMobject::is_closed() const {
    if (points.empty()) throw std::runtime_error("is_closed: the mobject has no points");
    return approx(points.front(), points.back());
}

void VMobject::close_path() {
    if (!is_closed()) add_line_to(subpaths().back().front());
}

static void need_points(const VMobject& m, const char* what) {
    if (!m.has_points()) throw std::runtime_error(std::string("Cannot call VMobject.") + what + " for a VMobject with no points");
}

void VMobject::add_line_to_checked(const Vec3& p) {
    need_points(*this, "add_cubic_bezier_curve_to");
    add_line_to(p);
}

void VMobject::add_cubic_bezier_curve_to(const Vec3& h1, const Vec3& h2, const Vec3& a) {
    need_points(*this, "add_cubic_bezier_curve_to");
    if (!has_new_path_started()) points.push_back(points.back());
    points.insert(points.end(), {h1, h2, a});
}

void VMobject::add_quadratic_bezier_curve_to(const Vec3& handle, const Vec3& a) {
    need_points(*this, "add_cubic_bezier_curve_to");
    Vec3 last = points.back();
    add_cubic_bezier_curve_to(handle * (2.0 / 3) + last * (1.0 / 3), handle * (2.0 / 3) + a * (1.0 / 3), a);
}

void VMobject::add_smooth_curve_to(const std::vector<Vec3>& pts) {
    if (pts.size() != 1 && pts.size() != 2) throw std::runtime_error("Only call add_smooth_curve_to with 1 or 2 points");
    Vec3 anchor = pts.back();
    if (has_new_path_started()) { add_line_to(anchor); return; }
    need_points(*this, "add_smooth_curve_to");
    Vec3 last_h2 = points[points.size() - 2], last_a2 = points.back();
    Vec3 tangent = last_a2 - last_h2, handle1 = last_a2 + tangent, handle2;
    if (pts.size() == 2) handle2 = pts[0];
    else {
        Vec3 axis = anchor - last_a2;
        Vec3 new_tangent = axis.norm() > 1e-12 ? rotate_vec(tangent, PI, axis.normalized()) : tangent;
        handle2 = anchor - new_tangent;
    }
    points.insert(points.end(), {last_a2, handle1, handle2, anchor});
}

void VMobject::add_points_as_corners(const std::vector<Vec3>& c) {
    need_points(*this, "add_points_as_corners");
    if (c.empty()) return;
    Vec3 start = points.back();
    if (has_new_path_started()) points.pop_back();
    for (size_t i = 0; i < c.size(); ++i) {
        Vec3 a = i == 0 ? start : c[i - 1], b = c[i];
        points.insert(points.end(), {a, lerp(a, b, 1.0 / 3), lerp(a, b, 2.0 / 3), b});
    }
}

std::vector<std::vector<Vec3>> VMobject::subpaths(bool camera) const {
    std::vector<std::vector<Vec3>> out;
    size_t n = num_curves();
    for (size_t i = 0; i < n; ++i) {
        const Vec3* c = &points[i * 4];
        if (out.empty() || !(camera ? approx2d_rel(out.back().back(), c[0]) : approx(out.back().back(), c[0]))) out.emplace_back();
        out.back().insert(out.back().end(), c, c + 4);
    }
    return out;
}

bool VMobject::subpath_closed(const std::vector<Vec3>& sp, bool camera) {
    return sp.size() >= 4 && (camera ? approx2d_rel(sp.front(), sp.back()) : approx(sp.front(), sp.back(), 1e-6));
}

Vec3 VMobject::start_point() const { return points.empty() ? ORIGIN : points.front(); }
Vec3 VMobject::end_point() const { return points.empty() ? ORIGIN : points.back(); }

// get_nth_curve_length: sample_points = 10, np.linspace(0, 1, 10): 9 chords per curve (vectorized_mobject.py:1517)
static double curve_length(const Vec3* p, int samples = 9) {
    double len = 0;
    Vec3 prev = p[0];
    for (int i = 1; i <= samples; ++i) {
        Vec3 q = bezier(p[0], p[1], p[2], p[3], (double)i / samples);
        len += (q - prev).norm();
        prev = q;
    }
    return len;
}

void VMobject::reverse_points() { std::reverse(points.begin(), points.end()); }

Vec3 VMobject::center_of_mass() const {
    Vec3 sum;
    size_t n = 0;
    for (auto* m : family())
        for (auto& p : m->points) { sum += p; ++n; }
    return n ? sum / (double)n : ORIGIN;
}

double VMobject::nth_curve_length(size_t n) const { return n < num_curves() ? curve_length(&points[n * 4]) : 0; }

// proportions_along_bezier_curve_for_point: is the point on this cubic? (the polynomial roots, found by sampling and refining;
// the largest parameter when there are several, as Manim's max(proportions_along_bezier))
static bool param_of_point(const Vec3* p, const Vec3& pt, double& t_out) {
    const int N = 256;
    auto dist = [&](double t) { return (bezier(p[0], p[1], p[2], p[3], t) - pt).norm(); };
    std::vector<double> d(N + 1);
    for (int i = 0; i <= N; ++i) d[i] = dist((double)i / N);
    bool found = false;
    double best = 0;
    for (int i = 0; i <= N; ++i) {
        bool low = (i == 0 || d[i] <= d[i - 1]) && (i == N || d[i] <= d[i + 1]);
        if (!low) continue;
        double lo = std::max(0.0, (i - 1.0) / N), hi = std::min(1.0, (i + 1.0) / N);
        for (int it = 0; it < 60; ++it) {  // golden-section search for the minimum
            double a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618;
            if (dist(a) < dist(b)) hi = b; else lo = a;
        }
        double t = (lo + hi) / 2;
        if (dist(t) < 1e-5 && (!found || t > best)) { best = t; found = true; }
    }
    t_out = best;
    return found;
}
double VMobject::proportion_from_point(const Vec3& pt) const {
    if (!has_points()) throw std::runtime_error("proportion_from_point: the mobject has no points");
    double total = arc_length(), target = 0;
    for (size_t n = 0; n < num_curves(); ++n) {
        double length = curve_length(&points[n * 4]), t;
        if (param_of_point(&points[n * 4], pt, t)) return (target + length * t) / total;
        target += length;
    }
    throw std::runtime_error("Point does not lie on this curve.");
}

double VMobject::arc_length() const {
    double l = 0;
    for (size_t i = 0; i < num_curves(); ++i) l += curve_length(&points[i * 4]);
    return l;
}

Vec3 VMobject::point_from_proportion(double alpha) const {
    if (type_name == "CurvesAsSubmobjects") {
        // CurvesAsSubmobjects.point_from_proportion (vectorized_mobject.py:2811): the chained arc lengths of the submobjects
        std::vector<const VMobject*> parts;
        for (auto& s : submobjects) if (s->has_points()) parts.push_back(s.get());
        if (parts.empty()) throw std::runtime_error("CurvesAsSubmobjects does not have any submobjects with points");
        alpha = clamp01(alpha);
        if (alpha == 1) return parts.back()->points.back();
        std::vector<double> lens;
        double total = 0;
        for (auto* p : parts) total += lens.emplace_back(p->arc_length());
        double target = alpha * total, current = 0;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (current + lens[i] >= target) return parts[i]->point_from_proportion(lens[i] > 0 ? (target - current) / lens[i] : 0);
            current += lens[i];
        }
        return parts.back()->points.back();
    }
    size_t n = num_curves();
    if (n == 0) return get_center();
    std::vector<double> lens(n);
    double total = 0;
    for (size_t i = 0; i < n; ++i) total += lens[i] = curve_length(&points[i * 4]);
    double target = clamp01(alpha) * total, acc = 0;
    for (size_t i = 0; i < n; ++i) {
        if (acc + lens[i] >= target || i + 1 == n) {
            double t = lens[i] > 0 ? (target - acc) / lens[i] : 0;
            const Vec3* p = &points[i * 4];
            return bezier(p[0], p[1], p[2], p[3], clamp01(t));
        }
        acc += lens[i];
    }
    return end_point();
}

// ------------------------------------------------------------------ geometry
void VMobject::apply_points(const std::function<Vec3(const Vec3&)>& f) {
    for (auto* m : family()) {
        for (auto& p : m->points) p = f(p);
        for (auto& p : m->gradient_points) p = f(p);
    }
}

bool VMobject::bounding_box(Vec3& lo, Vec3& hi, bool anchors_only) const {
    const double inf = std::numeric_limits<double>::infinity();
    lo = {inf, inf, inf};
    hi = {-inf, -inf, -inf};
    bool any = false;
    for (auto* m : family())
        for (size_t i = 0; i < m->points.size(); ++i) {
            if (anchors_only && m->points.size() >= 4 && (i % 4 == 1 || i % 4 == 2)) continue;
            const Vec3& p = m->points[i];
            any = true;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    if (!any) lo = hi = ORIGIN;
    return any;
}

Vec3 VMobject::get_critical_point(const Vec3& d) const {
    Vec3 lo, hi;
    bounding_box(lo, hi, true);
    auto pick = [](double dir, double a, double b) { return dir < 0 ? a : dir > 0 ? b : (a + b) / 2; };
    return {pick(d.x, lo.x, hi.x), pick(d.y, lo.y, hi.y), pick(d.z, lo.z, hi.z)};
}

Vec3 VMobject::get_center() const { return get_critical_point(ORIGIN); }
// VectorizedPoint overrides the width / height getters with artificial_width / artificial_height (0.01)
double VMobject::width() const {
    if (type_name == "VectorizedPoint") { auto it = attrs.find("artificial_width"); return it == attrs.end() ? 0.01 : it->second; }
    Vec3 lo, hi; bounding_box(lo, hi); return hi.x - lo.x;
}
double VMobject::height() const {
    if (type_name == "VectorizedPoint") { auto it = attrs.find("artificial_height"); return it == attrs.end() ? 0.01 : it->second; }
    Vec3 lo, hi; bounding_box(lo, hi); return hi.y - lo.y;
}

VMobject& VMobject::shift(const Vec3& v) { apply_points([&](const Vec3& p) { return p + v; }); return *this; }
VMobject& VMobject::move_to(const Vec3& p) { return shift(p - get_center()); }
VMobject& VMobject::scale(double f) { return scale(f, get_center()); }
VMobject& VMobject::scale(double f, const Vec3& c) {
    if (type_name.find("Table") != std::string::npos && attrs.count("h_buff")) { attrs["h_buff"] *= f; attrs["v_buff"] *= f; }  // Table.scale
    apply_points([&](const Vec3& p) { return c + (p - c) * f; });
    if (type_name == "Typst" || type_name == "MathTypst") typst_refresh_strokes(*this);  // Typst.scale
    return *this;
}
VMobject& VMobject::stretch(double f, int dim) {
    Vec3 c = get_center();
    apply_points([&](const Vec3& p) {
        Vec3 q = p;
        double* comp = dim == 0 ? &q.x : dim == 1 ? &q.y : &q.z;
        double cc = dim == 0 ? c.x : dim == 1 ? c.y : c.z;
        *comp = cc + (*comp - cc) * f;
        return q;
    });
    return *this;
}
VMobject& VMobject::stretch_to_fit(double size, int dim) {
    Vec3 lo, hi;
    bounding_box(lo, hi);
    double cur = dim == 0 ? hi.x - lo.x : dim == 1 ? hi.y - lo.y : hi.z - lo.z;
    if (cur > 1e-12) stretch(size / cur, dim);
    return *this;
}
VMobject& VMobject::rotate(double a, const Vec3& axis) { return rotate(a, axis, get_center()); }
VMobject& VMobject::rotate(double a, const Vec3& axis, const Vec3& c) {
    apply_points([&](const Vec3& p) { return c + rotate_vec(p - c, a, axis); });
    return *this;
}
VMobject& VMobject::flip(const Vec3& axis) { return rotate(PI, axis); }

VMobject& VMobject::next_to(const VMobject& other, const Vec3& dir, double buff) {
    Vec3 target = other.get_critical_point(dir);
    Vec3 anchor = get_critical_point(-dir);
    return shift(target - anchor + dir * buff);
}

VMobject& VMobject::to_edge(const Vec3& dir, double buff) {
    const double fx = frame_x_radius(), fy = frame_y_radius();
    auto sgn = [](double v) { return (double)((v > 0) - (v < 0)); };
    Vec3 target{sgn(dir.x) * fx, sgn(dir.y) * fy, 0};
    Vec3 pt = get_critical_point(dir);
    Vec3 s = target - pt - dir * buff;
    s = {s.x * std::abs(sgn(dir.x)), s.y * std::abs(sgn(dir.y)), 0};
    return shift(s);
}

// ------------------------------------------------------------------ style
// ImageMobject.set_color (image_mobject.py:220): pixel_array[:, :, :3] = color_to_int_rgb(color), the alpha stays
void VMobject::tint_image(const Color& c) {
    if (!image) return;
    auto out = std::make_shared<ImageData>(*image);
    const double rgb[3] = {c.b, c.g, c.r};  // premultiplied BGRA
    for (size_t i = 0; i + 3 < out->pixels.size(); i += 4)
        for (int k = 0; k < 3; ++k) out->pixels[i + k] = (unsigned char)std::lround(std::floor(rgb[k] * 255.0) * out->pixels[i + 3] / 255.0);
    image = out;
}
VMobject& VMobject::set_color(const Color& c) {
    for (auto* m : family()) m->tint_image(c);
    for (auto* m : family()) { m->fill_color = c; m->stroke_color = c; m->fill_gradient.clear(); m->stroke_gradient.clear(); m->stroke_opacities.clear(); }  // one colour replaces every row
    return *this;
}
VMobject& VMobject::set_fill(const Color& c, double o) {
    for (auto* m : family()) { m->fill_color = c; m->fill_gradient.clear(); if (o >= 0) m->fill_opacity = o; }
    return *this;
}
VMobject& VMobject::set_fill_opacity(double o) { for (auto* m : family()) m->fill_opacity = o; return *this; }
VMobject& VMobject::set_stroke(const Color& c, double w, double o) {
    for (auto* m : family()) {
        m->stroke_color = c;
        m->stroke_gradient.clear();
        if (w >= 0) m->stroke_width = w;
        if (o >= 0) m->stroke_opacity = o;
    }
    return *this;
}
VMobject& VMobject::set_stroke_width(double w) { for (auto* m : family()) m->stroke_width = w; return *this; }
// Mobject / Group / PMobject have no set_opacity (the __getattr__ setter only stores an attribute, mobject.py:884) and Mobject.fade only
// recurses, so a Group node and a point cloud are not touched by set_opacity / fade; an ImageMobject has its own of both.
static bool plain_mobject(const VMobject& m) { return m.point_cloud || m.type_name == "Group" || m.type_name == "PGroup"; }
VMobject& VMobject::set_opacity(double o) {
    std::function<void(VMobject&)> go = [&](VMobject& m) {
        if (plain_mobject(m)) return;
        m.fill_opacity = o; m.stroke_opacity = o; m.background_stroke_opacity = o;
        for (auto& s : m.submobjects) go(*s);
    };
    go(*this);
    return *this;
}
VMobject& VMobject::fade(double d) {
    for (auto* m : family()) {
        if (m->point_cloud) continue;
        m->fill_opacity *= (1 - d);
        m->stroke_opacity *= (1 - d);
        m->background_stroke_opacity *= (1 - d);
    }
    return *this;
}
void VMobject::match_style(const VMobject& o) {
    fill_color = o.fill_color; stroke_color = o.stroke_color; fill_gradient = o.fill_gradient; stroke_gradient = o.stroke_gradient; stroke_opacities = o.stroke_opacities; point_colors = o.point_colors;
    fill_opacity = o.fill_opacity; stroke_opacity = o.stroke_opacity; stroke_width = o.stroke_width;
    background_stroke_color = o.background_stroke_color;
    background_stroke_width = o.background_stroke_width;
    background_stroke_opacity = o.background_stroke_opacity;
    sheen_factor = o.sheen_factor; sheen_direction = o.sheen_direction;
}
// VMobject.match_style(family=True): the own style, then the submobject lists are paired with make_even (the shorter list
// repeats its earlier members) and matched recursively; a source without submobjects styles every target member alike.
void VMobject::match_style_family(const VMobject& o) {
    match_style(o);
    if (submobjects.empty()) return;
    std::vector<const VMobject*> s2;
    for (auto& s : o.submobjects) s2.push_back(s.get());
    if (s2.empty()) s2.push_back(&o);
    size_t n1 = submobjects.size(), n2 = s2.size(), length = std::max(n1, n2);
    for (size_t n = 0; n < length; ++n) submobjects[(n * n1) / length]->match_style_family(*s2[(n * n2) / length]);
}
Color VMobject::get_color() const {
    // vectorized_mobject.py:639: the mobject's own fill opacities, not the family's
    return fill_opacity > 0 ? fill_color : stroke_color;
}

// ------------------------------------------------------------------ partial / alignment
static void integer_interpolate(int start, int end, double alpha, int& idx, double& residue) {
    if (alpha >= 1) { idx = end - 1; residue = 1.0; return; }
    if (alpha <= 0) { idx = start; residue = 0.0; return; }
    double v = start + (end - start) * alpha;
    idx = (int)v;
    residue = v - idx;
}

void VMobject::pointwise_become_partial(const VMobject& src, double a, double b, bool exact) {
    if (type_name == "BackgroundRectangle" && attrs.count("original_fill_opacity")) {  // BackgroundRectangle: fades the fill, keeps the points
        fill_opacity = b * attrs["original_fill_opacity"];
        if (&src != this && points.empty()) points = src.points;
        return;
    }
    size_t n = src.num_curves();
    if (a <= 0 && b >= 1) { if (&src != this) points = src.points; return; }
    if (exact && n == 0) return;  // Manim returns before touching the points
    if (&src == this) { VMobject copy(src); pointwise_become_partial(copy, a, b, exact); return; }
    points.clear();
    if (n == 0) return;
    int li, ui;
    double lr, ur;
    integer_interpolate(0, (int)n, a, li, lr);
    integer_interpolate(0, (int)n, b, ui, ur);
    Vec3 tmp[4];
    if (li == ui) {
        partial_bezier(&src.points[li * 4], lr, ur, tmp);
        points.insert(points.end(), tmp, tmp + 4);
    } else {
        partial_bezier(&src.points[li * 4], lr, 1, tmp);
        points.insert(points.end(), tmp, tmp + 4);
        for (int i = li + 1; i < ui; ++i) points.insert(points.end(), &src.points[i * 4], &src.points[i * 4] + 4);
        partial_bezier(&src.points[ui * 4], 0, ur, tmp);
        points.insert(points.end(), tmp, tmp + 4);
    }
    // Keep the curve count stable (degenerate curves at the end) so later
    // interpolations stay aligned.
    if (exact) return;
    Vec3 last = points.back();
    while (points.size() < src.points.size()) points.push_back(last);
}

std::vector<Vec3> VMobject::insert_n_curves_to_point_list(int n, const std::vector<Vec3>& pts) {
    if (pts.size() == 1) return std::vector<Vec3>(4 * n, pts[0]);
    size_t curr = pts.size() / 4;
    if (curr == 0) return pts;
    size_t target = curr + n;
    std::vector<int> split(curr, 0);
    for (size_t i = 0; i < target; ++i) split[(i * curr) / target]++;
    std::vector<Vec3> out;
    out.reserve(target * 4);
    Vec3 tmp[4];
    for (size_t c = 0; c < curr; ++c) {
        int sf = split[c];
        for (int k = 0; k < sf; ++k) {
            partial_bezier(&pts[c * 4], (double)k / sf, (double)(k + 1) / sf, tmp);
            out.insert(out.end(), tmp, tmp + 4);
        }
    }
    return out;
}

// Manim's get_smooth_cubic_bezier_handle_points for anchors a[0..n] (n curves).
static void smooth_handles(const std::vector<Vec3>& a, std::vector<Vec3>& h1, std::vector<Vec3>& h2) {
    size_t n = a.size() - 1;
    h1.assign(n, Vec3{}); h2.assign(n, Vec3{});
    if (n == 1) { h1[0] = a[0] + (a[1] - a[0]) * (1.0 / 3); h2[0] = a[0] + (a[1] - a[0]) * (2.0 / 3); return; }
    auto isc = [](double x, double y) { return std::abs(x - y) <= 1e-8 + 1e-5 * std::abs(y); };  // np.allclose(anchors[0], anchors[-1]), per component
    bool closed = n >= 2 && isc(a[0].x, a[n].x) && isc(a[0].y, a[n].y) && isc(a[0].z, a[n].z);
    // tridiagonal solve (Thomas): lo[i] x[i-1] + di[i] x[i] + up[i] x[i+1] = r[i]
    auto solve = [n](std::vector<double> lo, std::vector<double> di, std::vector<double> up, std::vector<Vec3> r) {
        for (size_t i = 1; i < n; ++i) {
            double m = lo[i] / di[i - 1];
            di[i] -= m * up[i - 1];
            r[i] = r[i] - r[i - 1] * m;
        }
        r[n - 1] = r[n - 1] * (1 / di[n - 1]);
        for (size_t i = n - 1; i-- > 0;) r[i] = (r[i] - r[i + 1] * up[i]) * (1 / di[i]);
        return r;
    };
    std::vector<double> lo(n, 1), di(n, 4), up(n, 1);
    std::vector<Vec3> r(n);
    for (size_t i = 0; i < n; ++i) r[i] = a[i] * 4 + a[i + 1] * 2;
    if (closed) {
        // periodic system (corners 1, 1), by Sherman-Morrison
        const double gamma = -4;
        di[0] -= gamma;
        di[n - 1] -= 1 / gamma;
        auto x = solve(lo, di, up, r);
        std::vector<Vec3> u(n, Vec3{});
        u[0] = {gamma, gamma, gamma};
        u[n - 1] = {1, 1, 1};
        auto z = solve(lo, di, up, u);
        Vec3 num = x[0] + x[n - 1] * (1 / gamma);
        double den = 1 + z[0].x + z[n - 1].x / gamma;
        for (size_t i = 0; i < n; ++i) h1[i] = x[i] - Vec3{num.x * z[i].x, num.y * z[i].x, num.z * z[i].x} * (1 / den);
        for (size_t i = 0; i < n; ++i) h2[i] = a[i + 1] * 2 - h1[(i + 1) % n];
        return;
    }
    di[0] = 2; r[0] = a[0] + a[1] * 2;
    lo[n - 1] = 2; di[n - 1] = 7; r[n - 1] = a[n - 1] * 8 + a[n];
    h1 = solve(lo, di, up, r);
    for (size_t i = 0; i + 1 < n; ++i) h2[i] = a[i + 1] * 2 - h1[i + 1];
    h2[n - 1] = (a[n] + h1[n - 1]) * 0.5;
}

void VMobject::apply_function(const std::function<Vec3(const Vec3&)>& f, double k) {
    for (auto* m : family()) {
        auto& pts = m->points;
        size_t i = 0;
        for (; i + 3 < pts.size(); i += 4) {
            Vec3 a1 = f(pts[i]), a2 = f(pts[i + 3]);
            Vec3 h1 = f(pts[i] + (pts[i + 1] - pts[i]) * k), h2 = f(pts[i + 3] + (pts[i + 2] - pts[i + 3]) * k);
            pts[i] = a1; pts[i + 1] = a1 + (h1 - a1) / k; pts[i + 2] = a2 + (h2 - a2) / k; pts[i + 3] = a2;
        }
        for (; i < pts.size(); ++i) pts[i] = f(pts[i]);
    }
    // NumberPlane, ComplexPlane and PolarPlane have make_smooth_after_applying_functions=True (coordinate_systems.py:2779, 3049)
    if (type_name == "NumberPlane" || type_name == "ComplexPlane" || type_name == "PolarPlane" || attrs.count("make_smooth_after_applying_functions"))
        make_smooth();
}

void VMobject::make_smooth() { change_anchor_mode(true); }
void VMobject::make_jagged() { change_anchor_mode(false); }
// change_anchor_mode("smooth" / "jagged"): the handles of every subpath of every family member with points are recomputed.
void VMobject::change_anchor_mode(bool smooth) {
    for (auto* m : family()) {
        auto& p = m->points;
        size_t curves = p.size() / 4, begin = 0;
        while (begin < curves) {
            size_t end = begin + 1;  // one subpath: consecutive curves that share their anchor
            while (end < curves && (p[4 * end] - p[4 * end - 1]).norm() < 1e-6) ++end;
            std::vector<Vec3> anchors;
            for (size_t i = begin; i < end; ++i) anchors.push_back(p[4 * i]);
            anchors.push_back(p[4 * end - 1]);
            std::vector<Vec3> h1, h2;
            if (smooth) smooth_handles(anchors, h1, h2);
            else for (size_t i = 0; i + 1 < anchors.size(); ++i) {  // handles at 1/3 and 2/3 between the anchors: each curve is a segment
                h1.push_back(anchors[i] + (anchors[i + 1] - anchors[i]) * (1.0 / 3));
                h2.push_back(anchors[i] + (anchors[i + 1] - anchors[i]) * (2.0 / 3));
            }
            for (size_t i = begin; i < end; ++i) { p[4 * i + 1] = h1[i - begin]; p[4 * i + 2] = h2[i - begin]; }
            begin = end;
        }
    }
}

void VMobject::insert_n_curves(int n) {
    if (!has_points()) return;
    bool new_path = has_new_path_started();  // the dangling point that starts a new path is put back afterwards
    Vec3 last = points.back();
    if (new_path && points.size() > 1) points.pop_back();
    points = insert_n_curves_to_point_list(n, points);
    if (new_path) points.push_back(last);
}

void VMobject::align_points(VMobject& other) {
    if (points.size() == other.points.size()) return;
    for (VMobject* m : {this, &other}) {
        if (!m->has_points()) { Vec3 c = m->get_center(); m->points = {c, c, c, c}; }
        // a single point (VectorizedPoint) becomes a null curve, as Manim's add_line_to(last_point) does
        if (m->points.size() == 1) m->points.insert(m->points.end(), 3, m->points[0]);
        if (m->points.size() % 4) m->points.resize(m->points.size() - m->points.size() % 4);
    }
    auto s1 = subpaths(), s2 = other.subpaths();
    size_t ns = std::max(s1.size(), s2.size());
    auto nth = [&](std::vector<std::vector<Vec3>>& list, size_t n) -> std::vector<Vec3> {
        if (list.empty()) return std::vector<Vec3>(4, Vec3{});
        if (n >= list.size()) return std::vector<Vec3>(4, list.back().back());
        auto p = list[n];
        while (p.size() > 4) {
            bool degenerate = true;
            for (size_t i = p.size() - 4; i < p.size(); ++i)
                if (!approx(p[i], p[p.size() - 5])) degenerate = false;
            if (degenerate) p.resize(p.size() - 4);
            else break;
        }
        return p;
    };
    std::vector<Vec3> n1, n2;
    for (size_t i = 0; i < ns; ++i) {
        auto a = nth(s1, i), b = nth(s2, i);
        int d1 = std::max(0, (int)(b.size() - a.size()) / 4);
        int d2 = std::max(0, (int)(a.size() - b.size()) / 4);
        a = insert_n_curves_to_point_list(d1, a);
        b = insert_n_curves_to_point_list(d2, b);
        n1.insert(n1.end(), a.begin(), a.end());
        n2.insert(n2.end(), b.begin(), b.end());
    }
    points = std::move(n1);
    other.points = std::move(n2);
}

MobPtr VMobject::get_point_mobject() const {
    auto p = VMobject::make("VectorizedPoint");
    Vec3 c = get_center();
    p->points = {c, c, c, c};
    p->match_style(*this);
    return p;
}

void VMobject::push_self_into_submobjects() {
    auto c = std::make_shared<VMobject>(*this);
    c->submobjects.clear();
    points.clear();
    submobjects.push_back(c);  // Mobject.add appends
}

void VMobject::null_point_align(VMobject& other) {
    if (!has_points() && other.has_points() && !submobjects.empty()) other.push_self_into_submobjects();
    else if (!other.has_points() && has_points() && !other.submobjects.empty()) push_self_into_submobjects();
}

void VMobject::add_n_more_submobjects(int n) {
    if (n <= 0) return;
    if (submobjects.empty()) {
        for (int i = 0; i < n; ++i) submobjects.push_back(get_point_mobject());
        return;
    }
    size_t curr = submobjects.size(), target = curr + n;
    std::vector<int> split(curr, 0);
    for (size_t i = 0; i < target; ++i) split[(i * curr) / target]++;
    std::vector<MobPtr> out;
    for (size_t i = 0; i < curr; ++i) {
        out.push_back(submobjects[i]);
        for (int k = 1; k < split[i]; ++k) {
            auto c = submobjects[i]->copy();
            c->fade(1);
            out.push_back(c);
        }
    }
    submobjects = out;
}

void VMobject::align_submobjects(VMobject& other) {
    int n1 = (int)submobjects.size(), n2 = (int)other.submobjects.size();
    add_n_more_submobjects(std::max(0, n2 - n1));
    other.add_n_more_submobjects(std::max(0, n1 - n2));
}

void VMobject::align_data(VMobject& other) {
    null_point_align(other);
    int n1 = (int)submobjects.size(), n2 = (int)other.submobjects.size();
    add_n_more_submobjects(std::max(0, n2 - n1));
    other.add_n_more_submobjects(std::max(0, n1 - n2));
    align_points(other);
    for (size_t i = 0; i < submobjects.size(); ++i) submobjects[i]->align_data(*other.submobjects[i]);
}

void VMobject::interpolate_style(const VMobject& a, const VMobject& b, double t) {
    // a colour list is interpolated stop by stop (the shorter one is stretched, a single colour is a list of itself)
    auto blend = [t](std::vector<Color>& dst, const std::vector<Color>& ga, const std::vector<Color>& gb, const Color& ca, const Color& cb) {
        if (ga.size() < 2 && gb.size() < 2) { dst.clear(); return; }
        auto at = [](const std::vector<Color>& g, const Color& solid, size_t n, size_t i) {
            if (g.size() < 2) return solid;
            double x = n > 1 ? (double)i / (n - 1) * (g.size() - 1) : 0;
            size_t k = std::min((size_t)x, g.size() - 2);
            return Color::interp(g[k], g[k + 1], x - k);
        };
        size_t n = std::max(ga.size(), gb.size());
        std::vector<Color> out(n);
        for (size_t i = 0; i < n; ++i) out[i] = Color::interp(at(ga, ca, n, i), at(gb, cb, n, i), t);
        dst = std::move(out);
    };
    blend(fill_gradient, a.fill_gradient, b.fill_gradient, a.fill_color, b.fill_color);
    blend(stroke_gradient, a.stroke_gradient, b.stroke_gradient, a.stroke_color, b.stroke_color);
    fill_color = Color::interp(a.fill_color, b.fill_color, t);
    stroke_color = Color::interp(a.stroke_color, b.stroke_color, t);
    background_stroke_color = Color::interp(a.background_stroke_color, b.background_stroke_color, t);
    fill_opacity = lerp(a.fill_opacity, b.fill_opacity, t);
    stroke_opacity = lerp(a.stroke_opacity, b.stroke_opacity, t);
    stroke_width = lerp(a.stroke_width, b.stroke_width, t);
    background_stroke_width = lerp(a.background_stroke_width, b.background_stroke_width, t);
    background_stroke_opacity = lerp(a.background_stroke_opacity, b.background_stroke_opacity, t);
}

void VMobject::interpolate(const VMobject& a, const VMobject& b, double t,
                           const std::function<Vec3(const Vec3&, const Vec3&, double)>& path) {
    if (a.gradient_points.size() == 2 && b.gradient_points.size() == 2)
        gradient_points = {lerp(a.gradient_points[0], b.gradient_points[0], t), lerp(a.gradient_points[1], b.gradient_points[1], t)};
    size_t n = std::min(a.points.size(), b.points.size());
    points.resize(n);
    for (size_t i = 0; i < n; ++i) points[i] = path ? path(a.points[i], b.points[i], t) : lerp(a.points[i], b.points[i], t);
    interpolate_style(a, b, t);
    // ImageMobject.interpolate_color (image_mobject.py:263): the pixel arrays are blended as straight RGBA, truncated to 8 bits
    if (a.image && b.image && a.image->width == b.image->width && a.image->height == b.image->height) {
        if (t <= 0) image = a.image;
        else if (t >= 1) image = b.image;
        else {
            auto out = std::make_shared<ImageData>(*a.image);
            auto straight = [](const unsigned char* px, double* c) {
                double al = px[3];
                for (int k = 0; k < 3; ++k) c[k] = al > 0 ? std::min(255.0, std::round(px[k] * 255.0 / al)) : 0.0;
                c[3] = al;
            };
            for (size_t i = 0; i + 3 < out->pixels.size(); i += 4) {
                double ca[4], cb[4];
                straight(&a.image->pixels[i], ca);
                straight(&b.image->pixels[i], cb);
                double c[4];
                for (int k = 0; k < 4; ++k) c[k] = std::floor(ca[k] + (cb[k] - ca[k]) * t);
                for (int k = 0; k < 3; ++k) out->pixels[i + k] = (unsigned char)std::lround(c[k] * c[3] / 255.0);
                out->pixels[i + 3] = (unsigned char)c[3];
            }
            image = out;
        }
    }
}

std::function<Vec3(const Vec3&, const Vec3&, double)> path_along_arc(double arc, const Vec3& axis) {
    if (std::abs(arc) < 0.01) return nullptr;  // STRAIGHT_PATH_THRESHOLD
    Vec3 unit = axis.norm() > 0 ? axis.normalized() : OUT;  // normalize(axis, fall_back=OUT)
    return [arc, unit](const Vec3& s, const Vec3& e, double t) {
        Vec3 v = e - s;
        Vec3 c = s + v * 0.5;
        if (std::abs(arc - PI) > 1e-9) c += unit.cross(v * 0.5) / std::tan(arc / 2);
        return c + rotate_vec(s - c, t * arc, unit);
    };
}

std::function<Vec3(const Vec3&, const Vec3&, double)> spiral_path(double angle, const Vec3& axis) {
    if (std::abs(angle) < 0.01) return nullptr;  // STRAIGHT_PATH_THRESHOLD
    Vec3 unit = axis.norm() > 0 ? axis.normalized() : OUT;  // normalize(axis, fall_back=OUT)
    return [angle, unit](const Vec3& s, const Vec3& e, double t) { return s + rotate_vec(e - s, (t - 1) * angle, unit) * t; };
}

std::function<Vec3(const Vec3&, const Vec3&, double)> path_along_circles(double arc, const Vec3& center, const Vec3& axis) {
    Vec3 unit = axis.norm() > 0 ? axis.normalized() : OUT;  // normalize(axis, fall_back=OUT)
    return [arc, center, unit](const Vec3& s, const Vec3& e, double t) {
        Vec3 detransformed = center + rotate_vec(e - center, -arc, unit);
        return center + rotate_vec(lerp(s, detransformed, t) - center, t * arc, unit);
    };
}

}  // namespace mc
