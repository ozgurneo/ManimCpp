#include "renderer.h"

#include <cstring>
#include <unordered_map>
#include <cairo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace mc {

Frame::Frame(int w, int h) : w_(w), h_(h) { surf_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); }
Frame::~Frame() { cairo_surface_destroy(surf_); }
const uint8_t* Frame::data() const {
    cairo_surface_flush(surf_);
    return cairo_image_surface_get_data(surf_);
}
uint8_t* Frame::mutable_data() {
    cairo_surface_flush(surf_);
    return cairo_image_surface_get_data(surf_);
}
void Frame::mark_dirty() { cairo_surface_mark_dirty(surf_); }
int Frame::stride() const { return cairo_image_surface_get_stride(surf_); }
bool Frame::write_png(const std::string& path) const {
    return cairo_surface_write_to_png(surf_, path.c_str()) == CAIRO_STATUS_SUCCESS;
}

Vec3 Camera3D::rotate(const Vec3& p) const {
    return rotate_vec(rotate_vec(rotate_vec(p, -theta - PI / 2, OUT), -phi, RIGHT), gamma, OUT);
}

Vec3 Camera3D::project(const Vec3& p) const {
    Vec3 q = rotate(p - frame_center);
    double factor;
    if (exponential_projection) factor = q.z < 0 ? focal_distance / (focal_distance - q.z) : std::exp(q.z / focal_distance);  // ThreeDCamera.project_points
    else factor = focal_distance - q.z < 0 ? 1e6 : focal_distance / (focal_distance - q.z);
    q.x *= factor * zoom;
    q.y *= factor * zoom;
    return q;
}

// The two colours of a shaded mobject (ThreeDCamera.modified_rgbas) and where its gradient runs.
struct Shade {
    double light0 = 0, light1 = 0, sheen = 0;
    Vec3 from, to;
};

static void set_paint(cairo_t* cr, const Color& c, double opacity, const Shade* s) {
    // the alpha of a colour is never used: ManimColor.to_rgba_with_alpha(opacity) replaces it (an 8-digit hex stays opaque)
    double a = std::clamp(opacity, 0.0, 1.0);
    if (!s) { cairo_set_source_rgba(cr, c.r, c.g, c.b, a); return; }
    auto ch = [](double v) { return std::clamp(v, 0.0, 1.0); };
    cairo_pattern_t* pat = cairo_pattern_create_linear(s->from.x, s->from.y, s->to.x, s->to.y);
    cairo_pattern_add_color_stop_rgba(pat, 0, ch(c.r + s->light0), ch(c.g + s->light0), ch(c.b + s->light0), a);
    cairo_pattern_add_color_stop_rgba(pat, 1, ch(ch(c.r + s->sheen) + s->light1), ch(ch(c.g + s->sheen) + s->light1),
                                      ch(ch(c.b + s->sheen) + s->light1), a);
    cairo_set_source(cr, pat);
    cairo_pattern_destroy(pat);
}

// manim.utils.space_ops.get_unit_normal
static Vec3 unit_normal(const Vec3& v1, const Vec3& v2) {
    const double tol = 1e-6;
    auto big = [](const Vec3& v) { return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}); };
    double d1 = big(v1), d2 = big(v2);
    Vec3 u;
    if (d1 == 0) {
        if (d2 == 0) return DOWN;
        u = v2 / d2;
    } else if (d2 == 0) {
        u = v1 / d1;
    } else {
        Vec3 cp = (v1 / d1).cross(v2 / d2);
        if (cp.norm() > tol) return cp / cp.norm();
        u = v1 / d1;
    }
    if (std::abs(u.x) < tol && std::abs(u.y) < tol) return DOWN;
    Vec3 cp{-u.x * u.z, -u.y * u.z, u.x * u.x + u.y * u.y};
    return cp / cp.norm();
}

// three_d_utils.get_3d_vmob_unit_normal followed by color.get_shaded_rgb: what is added to the colour at points[i]
static double light_at(const VMobject& m, size_t i, const Vec3& light_source) {
    const auto& p = m.points;
    size_t n = p.size();
    Vec3 normal = UP;
    if (n > 4) {
        size_t im3 = i > 2 ? i - 3 : n - 4, ip3 = i + 3 < n ? i + 3 : 3;
        normal = unit_normal(p[ip3] - p[i], p[im3] - p[i]);
        if (normal.norm() == 0) normal = UP;
    }
    double d = normal.dot((light_source - p[i]).normalized());
    double light = 0.5 * d * d * d;
    return light < 0 ? light * 0.5 : light;
}

static void build_path(cairo_t* cr, const VMobject& m) {
    cairo_new_path(cr);
    for (auto& sp : m.subpaths(true)) {
        cairo_new_sub_path(cr);
        cairo_move_to(cr, sp[0].x, sp[0].y);
        for (size_t i = 0; i + 3 < sp.size(); i += 4)
            cairo_curve_to(cr, sp[i + 1].x, sp[i + 1].y, sp[i + 2].x, sp[i + 2].y, sp[i + 3].x, sp[i + 3].y);
        if (VMobject::subpath_closed(sp, true)) cairo_close_path(cr);
    }
}

// ------------------------------------------------------------------ the coverage of long strokes, kept
// Stroking a path of thousands of curves takes Cairo tens of milliseconds (a plotted measurement of 10000 segments: 90 ms at
// 1080p), and most of that is finding which pixels the line covers. That coverage depends only on the points, the line and
// the camera, so for a long path that is stroked a second time it is kept (an 8-bit picture of the part of the frame the
// line is in) and put through the paint the way Cairo does it, which gives the same pixels: the frames of a video, the
// threads of a render and the redraws of the preview draw such a line once.
// MANIMCPP_STROKE_CACHE=0 turns it off; =all uses it for every stroke from the first time on (testing).
namespace {
struct StrokeMask { int x = 0, y = 0, w = 0, h = 0, stride = 0; std::vector<unsigned char> a8; uint64_t used = 0; };
struct StrokeMasks {
    std::mutex mu;
    std::unordered_map<uint64_t, std::shared_ptr<StrokeMask>> kept;
    std::unordered_map<uint64_t, char> seen;  // stroked once: kept when it comes again
    size_t bytes = 0;
    uint64_t clock = 0;
    int mode = 1;  // 0 off, 1 long paths at their second stroke, 2 every stroke
    size_t min_points = 2000;
    StrokeMasks() {
        const char* e = std::getenv("MANIMCPP_STROKE_CACHE");
        if (e && std::string(e) == "0") mode = 0;
        if (e && std::string(e) == "all") { mode = 2; min_points = 0; }
    }
};
StrokeMasks& stroke_masks() { static StrokeMasks s; return s; }
const size_t kStrokeMaskBytes = (size_t)384 << 20;

// cairo-image-compositor.c, what an opaque colour is blended with (_fill_xrgb32_lerp_opaque_spans)
inline uint32_t mul8x2_8(uint32_t a, uint8_t b) { uint32_t t = (a & 0xff00ff) * b + 0x7f007f; return ((t + ((t >> 8) & 0xff00ff)) >> 8) & 0xff00ff; }
inline uint32_t add8x2_8x2(uint32_t a, uint32_t b) { uint32_t t = a + b; t |= 0x1000100 - ((t >> 8) & 0xff00ff); return t & 0xff00ff; }
inline uint32_t lerp8x4(uint32_t src, uint8_t a, uint32_t dst) {
    return add8x2_8x2(mul8x2_8(src, a), mul8x2_8(dst, (uint8_t)~a)) | add8x2_8x2(mul8x2_8(src >> 8, a), mul8x2_8(dst >> 8, (uint8_t)~a)) << 8;
}
}  // namespace

// cairo_stroke_preserve with the current path, line and paint; `owner` is the mobject the path was built from.
static void stroke_path(cairo_t* cr, const VMobject* owner) {
    StrokeMasks& sm = stroke_masks();
    cairo_surface_t* target = cairo_get_target(cr);
    if (!owner || sm.mode == 0 || owner->points.size() < sm.min_points || cairo_get_group_target(cr) != target ||
        cairo_surface_get_type(target) != CAIRO_SURFACE_TYPE_IMAGE || cairo_get_dash_count(cr) != 0 ||
        (cairo_image_surface_get_format(target) != CAIRO_FORMAT_ARGB32 && cairo_image_surface_get_format(target) != CAIRO_FORMAT_RGB24)) {
        cairo_stroke_preserve(cr);
        return;
    }
    const int sw = cairo_image_surface_get_width(target), sh = cairo_image_surface_get_height(target);
    // Only a plain colour on the whole frame: with a gradient Cairo's own arithmetic differs from a mask's by one level
    // here and there, and a clip would be part of the coverage.
    if (cairo_pattern_get_type(cairo_get_source(cr)) != CAIRO_PATTERN_TYPE_SOLID || cairo_get_operator(cr) != CAIRO_OPERATOR_OVER) {
        cairo_stroke_preserve(cr);
        return;
    }
    {
        cairo_rectangle_list_t* clip = cairo_copy_clip_rectangle_list(cr);
        bool whole = clip->status == CAIRO_STATUS_SUCCESS && clip->num_rectangles == 1;
        if (whole) {
            double x0 = clip->rectangles[0].x, y0 = clip->rectangles[0].y, x1 = x0 + clip->rectangles[0].width, y1 = y0 + clip->rectangles[0].height;
            double cx[4] = {x0, x1, x0, x1}, cy[4] = {y0, y0, y1, y1}, lox = 1e300, loy = 1e300, hix = -1e300, hiy = -1e300;
            for (int k = 0; k < 4; ++k) {
                cairo_user_to_device(cr, &cx[k], &cy[k]);
                lox = std::min(lox, cx[k]); hix = std::max(hix, cx[k]); loy = std::min(loy, cy[k]); hiy = std::max(hiy, cy[k]);
            }
            whole = lox < 0.5 && loy < 0.5 && hix > sw - 0.5 && hiy > sh - 0.5;
        }
        cairo_rectangle_list_destroy(clip);
        if (!whole) { cairo_stroke_preserve(cr); return; }
    }
    cairo_matrix_t ctm;
    cairo_get_matrix(cr, &ctm);
    uint64_t key = 0x9E3779B97F4A7C15ull;
    auto word = [&](uint64_t w) { key = (key ^ w) * 0xFF51AFD7ED558CCDull; key ^= key >> 29; };
    auto num = [&](double v) { uint64_t w; std::memcpy(&w, &v, 8); word(w); };
    word(owner->points.size());
    for (auto& p : owner->points) { num(p.x); num(p.y); num(p.z); }
    for (double v : {ctm.xx, ctm.yx, ctm.xy, ctm.yy, ctm.x0, ctm.y0, cairo_get_line_width(cr), cairo_get_miter_limit(cr), cairo_get_tolerance(cr)}) num(v);
    word((uint64_t)sw << 32 | (uint64_t)sh);
    word((uint64_t)cairo_get_line_join(cr) | (uint64_t)cairo_get_line_cap(cr) << 8 | (uint64_t)cairo_get_antialias(cr) << 16);
    std::shared_ptr<StrokeMask> mask;
    {
        std::lock_guard<std::mutex> l(sm.mu);
        auto it = sm.kept.find(key);
        if (it != sm.kept.end()) { mask = it->second; mask->used = ++sm.clock; }
        else if (sm.mode == 1 && !sm.seen.count(key)) {  // the first time: only remembered
            if (sm.seen.size() > 8192) sm.seen.clear();
            sm.seen[key] = 1;
        } else mask = std::make_shared<StrokeMask>();  // (made below, outside the lock: two threads may both make it)
    }
    if (!mask) { cairo_stroke_preserve(cr); return; }
    if (mask->stride == 0) {
        // Drawn by this context itself, as a group the size of the frame: only then is it the coverage of exactly the path
        // Cairo would stroke (a path copied to another context comes back rounded and moves a pixel in a thousand by one level).
        cairo_push_group_with_content(cr, CAIRO_CONTENT_ALPHA);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_set_source_rgba(cr, 0, 0, 0, 1);
        cairo_stroke_preserve(cr);
        cairo_pattern_t* group = cairo_pop_group(cr);
        cairo_surface_t* gs = nullptr;
        double gox = 0, goy = 0;
        if (cairo_pattern_get_surface(group, &gs) == CAIRO_STATUS_SUCCESS && gs) cairo_surface_get_device_offset(gs, &gox, &goy);
        if (!gs || cairo_surface_get_type(gs) != CAIRO_SURFACE_TYPE_IMAGE || cairo_image_surface_get_format(gs) != CAIRO_FORMAT_A8 ||
            cairo_image_surface_get_width(gs) != sw || cairo_image_surface_get_height(gs) != sh || gox != 0 || goy != 0) {
            cairo_pattern_destroy(group);
            cairo_stroke_preserve(cr);
            return;
        }
        cairo_surface_flush(gs);
        const unsigned char* gd = cairo_image_surface_get_data(gs);
        const int gstride = cairo_image_surface_get_stride(gs);
        int bx0 = sw, by0 = sh, bx1 = 0, by1 = 0;  // the part of the frame the line is in
        for (int y = 0; y < sh; ++y) {
            const unsigned char* row = gd + (size_t)y * gstride;
            int first = 0;
            while (first < sw && !row[first]) ++first;
            if (first == sw) continue;
            int last = sw - 1;
            while (!row[last]) --last;
            bx0 = std::min(bx0, first); bx1 = std::max(bx1, last + 1);
            by0 = std::min(by0, y); by1 = y + 1;
        }
        auto made = std::make_shared<StrokeMask>();
        made->x = bx0; made->y = by0; made->w = std::max(0, bx1 - bx0); made->h = std::max(0, by1 - by0);
        made->stride = cairo_format_stride_for_width(CAIRO_FORMAT_A8, std::max(1, made->w));
        if (made->w > 0 && made->h > 0) {
            made->a8.assign((size_t)made->stride * made->h, 0);
            for (int y = 0; y < made->h; ++y) std::memcpy(made->a8.data() + (size_t)y * made->stride, gd + (size_t)(y + by0) * gstride + bx0, made->w);
        }
        cairo_pattern_destroy(group);
        std::lock_guard<std::mutex> l(sm.mu);
        auto& slot = sm.kept[key];
        if (!slot) {
            slot = made;
            sm.bytes += made->a8.size();
            while (sm.bytes > kStrokeMaskBytes && sm.kept.size() > 1) {  // the one not used for the longest time goes
                auto oldest = sm.kept.end();
                for (auto it = sm.kept.begin(); it != sm.kept.end(); ++it)
                    if (it->second != made && (oldest == sm.kept.end() || it->second->used < oldest->second->used)) oldest = it;
                if (oldest == sm.kept.end()) break;
                sm.bytes -= oldest->second->a8.size();
                sm.kept.erase(oldest);
            }
        }
        mask = slot;
        mask->used = ++sm.clock;
    }
    if (mask->w <= 0 || mask->h <= 0) return;  // (not in the frame)
    cairo_pattern_t* src = cairo_get_source(cr);
    double r, g, b, a;
    if (cairo_pattern_get_type(src) == CAIRO_PATTERN_TYPE_SOLID && cairo_pattern_get_rgba(src, &r, &g, &b, &a) == CAIRO_STATUS_SUCCESS &&
        (unsigned)(a * 65535.0 + 0.5) >= 0xff00u) {
        // an opaque colour: Cairo blends it itself, pixel by pixel
        auto ch = [](double v) { return (uint32_t)(((unsigned)(v * 65535.0 + 0.5) & 0xffffu) >> 8); };
        const uint32_t pixel = 0xff000000u | ch(r) << 16 | ch(g) << 8 | ch(b);
        cairo_surface_flush(target);
        unsigned char* data = cairo_image_surface_get_data(target);
        const int stride = cairo_image_surface_get_stride(target);
        for (int y = 0; y < mask->h; ++y) {
            const unsigned char* mrow = mask->a8.data() + (size_t)y * mask->stride;
            uint32_t* drow = (uint32_t*)(data + (size_t)(y + mask->y) * stride) + mask->x;
            for (int x = 0; x < mask->w; ++x) {
                unsigned char cov = mrow[x];
                if (cov == 0xff) drow[x] = pixel;
                else if (cov) drow[x] = lerp8x4(pixel, cov, drow[x]);
            }
        }
        cairo_surface_mark_dirty_rectangle(target, mask->x, mask->y, mask->w, mask->h);
        return;
    }
    // a translucent colour goes through the coverage as a mask (the path stays, as with cairo_stroke_preserve)
    cairo_surface_t* ms = cairo_image_surface_create_for_data(const_cast<unsigned char*>(mask->a8.data()), CAIRO_FORMAT_A8, mask->w, mask->h, mask->stride);
    cairo_save(cr);
    cairo_identity_matrix(cr);
    cairo_mask_surface(cr, ms, mask->x, mask->y);
    cairo_restore(cr);
    cairo_surface_destroy(ms);
}

static void stroke(cairo_t* cr, const Color& c, double width, double opacity, const Shade* shade = nullptr, const VMobject* owner = nullptr) {
    if (width <= 0 || opacity <= 0) return;
    set_paint(cr, c, opacity, shade);
    cairo_set_line_width(cr, width * 0.01);
    stroke_path(cr, owner);
}

static void draw_image(cairo_t* cr, const VMobject& m) {
    const ImageData& im = *m.image;
    if (m.points.size() < 3 || im.width <= 0 || im.height <= 0 || m.fill_opacity <= 0) return;
    const Vec3 &ul = m.points[0], &ur = m.points[1], &dl = m.points[2];
    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, im.width);
    if ((size_t)stride * im.height > im.pixels.size()) return;
    cairo_surface_t* surf = cairo_image_surface_create_for_data(const_cast<unsigned char*>(im.pixels.data()), CAIRO_FORMAT_ARGB32, im.width,
                                                                im.height, stride);
    cairo_save(cr);
    // Camera.display_image_mobject (camera.py): points_to_pixel_coords gives the corners in whole pixels (astype(int)),
    // the picture is resized to that many pixels (PIL, edges clamped) and pasted with its upper left corner there. An
    // upright picture is drawn exactly so, which matters when pictures lie side by side (a B-scan made of strips): they
    // meet on the same whole pixel, with no seam. A turned or sheared one (in 3D) is drawn through its corners as they are.
    double x0 = ul.x, y0 = ul.y, x1 = ur.x, y1 = ur.y, x2 = dl.x, y2 = dl.y;
    cairo_user_to_device(cr, &x0, &y0);
    cairo_user_to_device(cr, &x1, &y1);
    cairo_user_to_device(cr, &x2, &y2);
    const bool upright = std::abs(y1 - y0) < 1e-3 && std::abs(x2 - x0) < 1e-3 && x1 > x0 && y2 > y0 &&
                         std::abs(x0) < 1e9 && std::abs(x1) < 1e9 && std::abs(y0) < 1e9 && std::abs(y2) < 1e9;
    if (upright) {
        const double X0 = std::trunc(x0), Y0 = std::trunc(y0);
        const double W = std::max(std::trunc(x1) - X0, 1.0), H = std::max(std::trunc(y2) - Y0, 1.0);  // max(int(pdist), 1)
        cairo_identity_matrix(cr);
        cairo_translate(cr, X0, Y0);
        cairo_scale(cr, W / im.width, H / im.height);
    } else {
        cairo_matrix_t mat;
        cairo_matrix_init(&mat, (ur.x - ul.x) / im.width, (ur.y - ul.y) / im.width, (dl.x - ul.x) / im.height, (dl.y - ul.y) / im.height, ul.x, ul.y);
        cairo_transform(cr, &mat);
    }
    cairo_set_source_surface(cr, surf, 0, 0);
    {   // ImageMobject.resampling_algorithm (PIL Resampling): bicubic by default
        auto at = m.attrs.find("resampling_algorithm");
        int algo = at == m.attrs.end() ? 3 : (int)at->second;
        cairo_filter_t filter = algo == 0 ? CAIRO_FILTER_NEAREST : algo == 2 ? CAIRO_FILTER_BILINEAR : algo == 4 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BEST;
        cairo_pattern_set_filter(cairo_get_source(cr), filter);
        // (PIL's resize takes the edge pixels for what lies beyond them; Cairo's default, transparent there, fades the edges)
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    }
    cairo_rectangle(cr, 0, 0, im.width, im.height);
    cairo_clip(cr);
    cairo_paint_with_alpha(cr, std::clamp(m.fill_opacity, 0.0, 1.0));
    cairo_restore(cr);
    cairo_surface_destroy(surf);
}

// Camera.adjusted_thickness: config pixel sum / this camera's pixel sum. The outermost frame stands for the config; only a
// nested camera (a zoomed display's picture) has a smaller one.
static thread_local int t_render_depth = 0;
static thread_local double t_point_cloud_factor = 1;

static void draw_one(cairo_t* cr, const VMobject& m, const Shade* shade = nullptr) {
    const double point_cloud_factor = t_point_cloud_factor;
    if (m.image) { draw_image(cr, m); return; }
    if (!m.has_points()) return;
    if (m.point_cloud) {  // Camera.display_point_cloud: whole pixels, written over what is there
        // thickness = 1 + (sw - 1) * (config pixel sum / camera pixel sum), then int(): below 1 the nudge range is empty and nothing is drawn
        int thickness = (int)(1 + (m.stroke_width - 1) * point_cloud_factor), first = -(thickness / 2) + (thickness % 2 ? 0 : 1);
        if (thickness < 1) return;
        if (thickness == 1) first = 0;
        cairo_save(cr);
        cairo_matrix_t ctm;
        cairo_get_matrix(cr, &ctm);
        cairo_identity_matrix(cr);
        cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        const Color& c = m.stroke_color;
        cairo_set_source_rgba(cr, c.r, c.g, c.b, std::clamp(m.stroke_opacity, 0.0, 1.0));
        const bool per_point = m.point_colors.size() == m.points.size();
        for (size_t i = 0; i < m.points.size(); ++i) {
            const Vec3& p = m.points[i];
            double x = p.x, y = p.y;
            cairo_matrix_transform_point(&ctm, &x, &y);
            if (per_point) {  // rgbas: each point has its own colour and alpha
                const Color& k = m.point_colors[i];
                cairo_set_source_rgba(cr, k.r, k.g, k.b, std::clamp(k.a * m.stroke_opacity, 0.0, 1.0));
                cairo_rectangle(cr, std::trunc(x) + first, std::trunc(y) + first, thickness, thickness);
                cairo_fill(cr);
            } else cairo_rectangle(cr, std::trunc(x) + first, std::trunc(y) + first, thickness, thickness);
        }
        if (!per_point) cairo_fill(cr);
        cairo_restore(cr);
        return;
    }
    // Camera.apply_stroke: the line join and cap of this mobject (AUTO is Cairo's default: miter and butt)
    static const cairo_line_join_t joins[4] = {CAIRO_LINE_JOIN_MITER, CAIRO_LINE_JOIN_ROUND, CAIRO_LINE_JOIN_BEVEL, CAIRO_LINE_JOIN_MITER};
    static const cairo_line_cap_t caps[4] = {CAIRO_LINE_CAP_BUTT, CAIRO_LINE_CAP_ROUND, CAIRO_LINE_CAP_BUTT, CAIRO_LINE_CAP_SQUARE};
    cairo_line_cap_t own_cap = caps[std::clamp(m.cap_style, 0, 3)];
    cairo_set_line_join(cr, joins[std::clamp(m.joint_type, 0, 3)]);
    cairo_set_line_cap(cr, own_cap);
    build_path(cr, m);
    stroke(cr, m.background_stroke_color, m.background_stroke_width, m.background_stroke_opacity, shade, &m);
    // generate_rgbas_array: one colour and a sheen factor make a second, lighter colour (a gradient); fill and stroke have their own lists
    bool sheen_2d = m.sheen_factor != 0 && !m.shade_in_3d;
    bool grad_fill = !shade && (m.fill_gradient.size() >= 2 || sheen_2d), grad_stroke = !shade && (m.stroke_gradient.size() >= 2 || m.stroke_opacities.size() >= 2 || sheen_2d);
    if (grad_fill || grad_stroke) {
        // VMobject.get_gradient_start_and_end_points: the corner towards sheen_direction (UL by default)
        Vec3 c = m.get_center();
        Vec3 off = (m.get_critical_point(RIGHT) - c) * m.sheen_direction.x + (m.get_critical_point(UP) - c) * m.sheen_direction.y +
                   (m.get_critical_point(OUT) - c) * m.sheen_direction.z;
        Vec3 from = c - off, to = c + off;
        auto paint = [&](double opacity, const Color& base, const std::vector<Color>& list) {
            cairo_pattern_t* pat = cairo_pattern_create_linear(from.x, from.y, to.x, to.y);
            std::vector<Color> colors = list;
            if (colors.size() < 2) {
                double k = m.sheen_factor;
                colors = {base, Color{std::clamp(base.r + k, 0.0, 1.0), std::clamp(base.g + k, 0.0, 1.0), std::clamp(base.b + k, 0.0, 1.0), base.a}};
            }
            size_t n = colors.size();
            const std::vector<double>* ops = &list == &m.stroke_gradient && m.stroke_opacities.size() >= 2 ? &m.stroke_opacities : nullptr;
            if (ops) {  // make_even(colors, opacities): both lists stretched to the longer one
                if (list.size() < 2) colors = {base};
                size_t nc = colors.size(), no = ops->size();
                n = std::max(nc, no);
                for (size_t i = 0; i < n; ++i) {
                    const Color& k = colors[i * nc / n];
                    cairo_pattern_add_color_stop_rgba(pat, i / (double)(n - 1), k.r, k.g, k.b, std::clamp((*ops)[i * no / n], 0.0, 1.0));
                }
            } else for (size_t i = 0; i < n; ++i) {
                const Color& k = colors[i];
                cairo_pattern_add_color_stop_rgba(pat, i / (double)(n - 1), k.r, k.g, k.b, std::clamp(opacity, 0.0, 1.0));
            }
            cairo_set_source(cr, pat);
            cairo_pattern_destroy(pat);
        };
        if (m.fill_opacity > 0) {
            cairo_set_fill_rule(cr, m.even_odd_fill ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
            if (grad_fill) paint(m.fill_opacity, m.fill_color, m.fill_gradient);
            else set_paint(cr, m.fill_color, m.fill_opacity, nullptr);
            cairo_fill_preserve(cr);
        }
        if (m.stroke_width > 0 && m.stroke_opacity > 0) {
            if (grad_stroke) paint(m.stroke_opacity, m.stroke_color, m.stroke_gradient);
            else set_paint(cr, m.stroke_color, m.stroke_opacity, nullptr);
            cairo_set_line_width(cr, m.stroke_width * 0.01);
            stroke_path(cr, &m);
        }
        cairo_new_path(cr);
        return;
    }
    if (m.fill_opacity > 0) {
        cairo_set_fill_rule(cr, m.even_odd_fill ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
        set_paint(cr, m.fill_color, m.fill_opacity, shade);
        cairo_fill_preserve(cr);
    }
    if (m.color_field && m.stroke_width > 0 && m.stroke_opacity > 0) {
        // The colours (one per curve, taken where the curve is) are painted generously into a group,
        // and the path is stroked once with that group as its paint, so there are no seams between the curves.
        cairo_save(cr);
        cairo_set_line_width(cr, m.stroke_width * 0.01);
        double x0, y0, x1, y1;
        cairo_stroke_extents(cr, &x0, &y0, &x1, &y1);
        cairo_path_t* whole = cairo_copy_path(cr);
        cairo_new_path(cr);
        cairo_rectangle(cr, x0 - 0.02, y0 - 0.02, x1 - x0 + 0.04, y1 - y0 + 0.04);
        cairo_clip(cr);
        cairo_push_group(cr);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, m.stroke_width * 0.03 + 0.02);
        const auto& p = m.points;
        for (size_t i = 0; i + 3 < p.size(); i += 4) {
            Color c = (*m.color_field)(bezier(p[i], p[i + 1], p[i + 2], p[i + 3], 0.5));
            cairo_move_to(cr, p[i].x, p[i].y);
            cairo_curve_to(cr, p[i + 1].x, p[i + 1].y, p[i + 2].x, p[i + 2].y, p[i + 3].x, p[i + 3].y);
            cairo_set_source_rgb(cr, c.r, c.g, c.b);
            cairo_stroke(cr);
        }
        cairo_pattern_t* colours = cairo_pop_group(cr);
        cairo_set_line_cap(cr, own_cap);
        cairo_set_line_width(cr, m.stroke_width * 0.01);
        cairo_append_path(cr, whole);
        cairo_path_destroy(whole);
        cairo_push_group(cr);
        cairo_push_group(cr);
        cairo_set_source(cr, colours);
        cairo_stroke(cr);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, std::clamp(m.stroke_opacity, 0.0, 1.0));
        cairo_pattern_t* stroked = cairo_pop_group(cr);
        // Manim multiplies its (premultiplied) stroke image with the colours and then blends it as if it were not
        // premultiplied: the coverage counts twice, which makes the edges of these strokes darker
        cairo_set_source(cr, stroked);
        cairo_mask(cr, stroked);
        cairo_pattern_destroy(stroked);
        cairo_pattern_destroy(colours);
        cairo_restore(cr);
    } else stroke(cr, m.stroke_color, m.stroke_width, m.stroke_opacity, shade, &m);
    cairo_new_path(cr);
}

// Near-plane clipping: a ManimCpp option, NOT Manim's behaviour (Manim's ThreeDCamera.project_points has no clipping and
// sends points behind the camera 10**6 units away). The curves are cut where their depth reaches a plane just in front of
// the camera (the projection factor there is 50) and the parts behind it are dropped. bridge: for fills, each gap is closed
// with a straight line along the plane, so a cut shape stays a closed area; strokes keep the gaps.
// Returns false when nothing reaches the plane (out is not touched).
static bool clip_near(const std::vector<Vec3>& points, const Camera3D& v, bool bridge, std::vector<Vec3>& out) {
    const double near = v.focal_distance * 0.98;
    auto depth = [&](const Vec3& p) { return v.rotate(p - v.frame_center).z - near; };  // < 0: in front of the plane
    bool reaches = false;
    for (auto& p : points) if (depth(p) >= 0) { reaches = true; break; }
    if (!reaches) return false;
    VMobject tmp;
    tmp.points = points;
    out.clear();
    struct Piece { std::array<Vec3, 4> c; bool fresh; };
    for (auto& sp : tmp.subpaths()) {
        std::vector<Piece> pieces;
        bool cont = false;  // the last kept piece ended at the end of the previous curve
        for (size_t i = 0; i + 3 < sp.size(); i += 4) {
            const Vec3* c = &sp[i];
            double d[4] = {depth(c[0]), depth(c[1]), depth(c[2]), depth(c[3])};
            auto D = [&](double t) { double s = 1 - t; return s * s * s * d[0] + 3 * s * s * t * d[1] + 3 * s * t * t * d[2] + t * t * t * d[3]; };
            if (d[0] < 0 && d[1] < 0 && d[2] < 0 && d[3] < 0) {  // the control polygon is in front: the whole curve is
                pieces.push_back({{c[0], c[1], c[2], c[3]}, !cont});
                cont = true;
                continue;
            }
            if (d[0] >= 0 && d[1] >= 0 && d[2] >= 0 && d[3] >= 0) { cont = false; continue; }
            std::vector<double> ts{0};
            const int N = 24;
            double prev = D(0);
            for (int k = 1; k <= N; ++k) {
                double t = (double)k / N, cur = D(t);
                if ((prev < 0) != (cur < 0)) {
                    double a = (double)(k - 1) / N, b = t;
                    for (int it = 0; it < 50; ++it) { double mid = (a + b) / 2; ((D(mid) < 0) == (D(a) < 0) ? a : b) = mid; }
                    ts.push_back((a + b) / 2);
                }
                prev = cur;
            }
            ts.push_back(1);
            for (size_t j = 0; j + 1 < ts.size(); ++j) {
                double a = ts[j], b = ts[j + 1];
                if (b - a < 1e-12 || D((a + b) / 2) >= 0) { cont = false; continue; }
                Piece pc;
                partial_bezier(c, a, b, pc.c.data());
                pc.fresh = !(a == 0 && cont);
                pieces.push_back(pc);
                cont = b == 1;
            }
        }
        if (pieces.empty()) continue;
        // A closed outline cut open: start at the first cut, so the piece through the start point stays in one run.
        if (VMobject::subpath_closed(sp) && approx(pieces.front().c[0], sp.front()) &&
            approx(pieces.back().c[3], sp.back())) {
            size_t k = 1;
            while (k < pieces.size() && !pieces[k].fresh) ++k;
            if (k < pieces.size()) {
                pieces[0].fresh = false;
                std::rotate(pieces.begin(), pieces.begin() + k, pieces.end());
                pieces[0].fresh = true;
            }
        }
        size_t first = out.size();
        auto line = [&](const Vec3& a, const Vec3& b) {
            out.insert(out.end(), {a, a + (b - a) * (1.0 / 3), a + (b - a) * (2.0 / 3), b});
        };
        for (auto& pc : pieces) {
            if (bridge && pc.fresh && out.size() > first) line(out.back(), pc.c[0]);
            out.insert(out.end(), pc.c.begin(), pc.c.end());
        }
        if (bridge && !approx(out.back(), out[first])) line(out.back(), out[first]);
    }
    return true;
}

// ThreeDCamera: the mobjects that are shaded come first, the farthest first; then every point is projected.
struct Item3D {
    const VMobject* m;
    int mode;     // 0 projected, 1 fixed in frame, 2 fixed orientation
    Vec3 centre;  // mode 2: the centre of the mobject that was fixed
    double depth;
    const VMobject* sheen_axis = nullptr;  // ThreeDAxes axis whose edge centres are the ends of the sheen gradient (get_gradient_start_and_end_points)
};

static void collect_3d(const VMobject& m, int mode, Vec3 centre, std::vector<Item3D>& out, const VMobject* axis = nullptr) {
    if (m.fixed_in_frame) mode = 1;
    else if (m.fixed_orientation && mode == 0) { mode = 2; centre = m.has_fixed_center ? m.fixed_center : m.get_center(); }
    if (m.attrs.count("sheen_light_x")) axis = &m;
    out.push_back({&m, mode, centre, 0, axis});
    for (auto& s : m.submobjects) collect_3d(*s, mode, centre, out, axis);
}

static void render_3d_group(cairo_t* cr, const std::vector<MobPtr>& mobs, const Camera3D& view) {
    std::vector<Item3D> all, order;
    for (auto& top : mobs) collect_3d(*top, 0, ORIGIN, all);
    std::unordered_map<const VMobject*, int> left;
    for (auto& it : all) ++left[it.m];
    const double inf = std::numeric_limits<double>::infinity();
    for (auto& it : all)
        if (--left[it.m] == 0 && (it.m->has_points() || it.m->image)) {
            it.depth = it.m->shade_in_3d ? view.rotate(it.m->get_center()).z : inf;
            order.push_back(it);
        }
    std::stable_sort(order.begin(), order.end(), [](const Item3D& a, const Item3D& b) { return a.m->z_index < b.m->z_index; });
    std::stable_sort(order.begin(), order.end(), [](const Item3D& a, const Item3D& b) { return a.depth < b.depth; });
    VMobject flat;
    for (auto& it : order) {
        const VMobject& m = *it.m;
        Vec3 offset = it.mode == 2 ? view.project(it.centre) - it.centre : Vec3();
        auto map = [&](const Vec3& p) { return it.mode == 1 ? p : it.mode == 2 ? p + offset : view.project(p); };
        flat = m;
        flat.submobjects.clear();
        bool finite = true;  // Camera.transform_points_pre_display: one non-finite point makes all the points a single zero point
        for (auto& p : flat.points) finite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        if (!finite) flat.points = {Vec3()};
        // Near-plane clipping (ManimCpp option, not Manim): the fill is drawn from the bridged outline, the strokes from the cut one
        std::vector<Vec3> cut;
        std::unique_ptr<VMobject> fill_part;
        if (view.near_clip && it.mode == 0 && finite && !m.image && !m.point_cloud && clip_near(m.points, view, false, cut)) {
            if (cut.empty()) continue;  // all of it is behind the camera
            if (m.fill_opacity > 0) {
                fill_part = std::make_unique<VMobject>(flat);
                clip_near(m.points, view, true, fill_part->points);
                for (auto& p : fill_part->points) p = map(p);
                fill_part->stroke_width = fill_part->background_stroke_width = 0;
            }
            flat.points = cut;
            flat.fill_opacity = 0;
        }
        for (auto& p : flat.points) p = map(p);
        if (m.shade_in_3d && !m.points.empty() && !m.image) {
            Shade s;
            size_t end = (m.points.size() - 1) / 6 * 3;
            s.light0 = light_at(m, 0, view.light_source);
            s.light1 = light_at(m, end, view.light_source);
            s.sheen = m.sheen_factor;
            bool own = m.gradient_points.size() == 2;
            Vec3 g0 = own ? m.gradient_points[0] : m.points[0], g1 = own ? m.gradient_points[1] : m.points[end];
            if (it.sheen_axis && own) {  // axis.get_edge_center(-vect), axis.get_edge_center(vect), asked at draw time
                Vec3 vect{it.sheen_axis->attrs.at("sheen_light_x"), it.sheen_axis->attrs.at("sheen_light_y"), it.sheen_axis->attrs.at("sheen_light_z")};
                g0 = it.sheen_axis->get_critical_point(vect * -1.0);
                g1 = it.sheen_axis->get_critical_point(vect);
            }
            s.from = map(g0);
            s.to = map(g1);
            if (fill_part) draw_one(cr, *fill_part, &s);
            draw_one(cr, flat, &s);
        } else {
            if (fill_part) draw_one(cr, *fill_part);
            draw_one(cr, flat);
        }
    }
}

// Scene.play draws the static mobjects once, sorted among themselves, and the moving ones (from the first animated mobject in
// scene order) over that picture, sorted among themselves (get_moving_and_static_mobjects, ThreeDCamera.get_mobjects_to_display).
static void render_3d(cairo_t* cr, const std::vector<MobPtr>& mobs, const Camera3D& view) {
    size_t split = mobs.size();
    if (view.moving_from)
        for (size_t i = 0; i < mobs.size(); ++i) if (mobs[i].get() == view.moving_from) { split = i; break; }
    if (split == 0 || split == mobs.size()) { render_3d_group(cr, mobs, view); return; }
    render_3d_group(cr, std::vector<MobPtr>(mobs.begin(), mobs.begin() + split), view);
    render_3d_group(cr, std::vector<MobPtr>(mobs.begin() + split, mobs.end()), view);
}

// Manim's MultiCamera: every display gets the picture its own camera takes of the scene (without the display itself),
// at the size the display has in this frame.
static void capture_views(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam) {
    bool moving = cam.view.moving && cam.view.moving_width > 1e-9 && cam.view.moving_height > 1e-9;
    double fw = moving ? cam.view.moving_width : cam.frame_width(), fh = moving ? cam.view.moving_height : cam.frame_height;
    for (auto& top : mobs)
        for (auto* m : top->family()) {
            if (!m->view_of || m->points.size() < 3) continue;
            double w = (m->points[1] - m->points[0]).norm(), h = (m->points[2] - m->points[0]).norm();
            int pw = (int)(frame.width() * w / fw), ph = (int)(frame.height() * h / fh);
            if (pw < 1 || ph < 1 || pw > 8192 || ph > 8192) continue;
            std::vector<MobPtr> others;
            for (auto& o : mobs) {
                bool own = false;
                for (auto* f : o->family()) own = own || f == m;
                if (!own) others.push_back(o);
            }
            CameraConfig sub = cam;
            sub.pixel_width = pw; sub.pixel_height = ph;
            sub.view.moving = true;
            sub.view.moving_center = m->view_of->get_center();
            sub.view.moving_width = m->view_of->width();
            sub.view.moving_height = m->view_of->height();
            sub.background.a = 1;
            Frame picture(pw, ph);
            render_mobjects(picture, others, sub);
            auto im = std::make_shared<ImageData>();
            im->width = pw; im->height = ph;
            int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, pw);
            im->pixels.resize((size_t)stride * ph);
            for (int y = 0; y < ph; ++y) std::memcpy(&im->pixels[(size_t)y * stride], picture.data() + (size_t)y * picture.stride(), (size_t)pw * 4);
            m->image = im;
        }
}

static thread_local double t_outer_pixel_sum = 0;

// A mobject that is in the scene more than once (itself and inside a group, or in two groups) is drawn once,
// where it comes last: Manim's Scene.add moves it there.
static std::vector<const VMobject*> flat_order(const std::vector<MobPtr>& mobs) {
    std::unordered_map<const VMobject*, int> left;
    for (auto& top : mobs)
        for (auto* m : static_cast<const VMobject&>(*top).family()) ++left[m];
    std::vector<const VMobject*> order;
    for (auto& top : mobs)
        for (auto* m : static_cast<const VMobject&>(*top).family())
            if (--left[m] == 0) order.push_back(m);
    // Stable sort of every family member by z_index, like Manim (the edges of a Graph lie under its vertices).
    std::stable_sort(order.begin(), order.end(), [](const VMobject* a, const VMobject* b) { return a->z_index < b->z_index; });
    return order;
}

namespace {
struct Fingerprint {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    void word(uint64_t w) { h = (h ^ w) * 0xFF51AFD7ED558CCDull; h ^= h >> 29; }
    void bytes(const void* data, size_t n) {
        const unsigned char* p = (const unsigned char*)data;
        word(n);
        for (; n >= 8; n -= 8, p += 8) { uint64_t w; std::memcpy(&w, p, 8); word(w); }
        if (n) { uint64_t w = 0; std::memcpy(&w, p, n); word(w); }
    }
    void num(double v) { uint64_t w; std::memcpy(&w, &v, 8); word(w); }
    void vec(const Vec3& v) { num(v.x); num(v.y); num(v.z); }
    void color(const Color& c) { num(c.r); num(c.g); num(c.b); num(c.a); }
};
}  // namespace

// Everything draw_one reads from a mobject.
static uint64_t look_of(const VMobject& m) {
    Fingerprint f;
    f.word((uint64_t)(uintptr_t)m.image.get());
    f.word((uint64_t)(uintptr_t)m.color_field.get());
    f.word(m.points.size());
    for (auto& p : m.points) f.vec(p);
    f.color(m.fill_color); f.color(m.stroke_color); f.color(m.background_stroke_color);
    f.num(m.fill_opacity); f.num(m.stroke_opacity); f.num(m.stroke_width);
    f.num(m.background_stroke_width); f.num(m.background_stroke_opacity);
    f.word((m.even_odd_fill ? 1u : 0u) | (m.point_cloud ? 2u : 0u) | (m.shade_in_3d ? 4u : 0u) | ((uint64_t)(unsigned)m.joint_type << 8) | ((uint64_t)(unsigned)m.cap_style << 16));
    f.word(m.point_colors.size());
    for (auto& c : m.point_colors) f.color(c);
    f.word(m.fill_gradient.size());
    for (auto& c : m.fill_gradient) f.color(c);
    f.word(m.stroke_gradient.size());
    for (auto& c : m.stroke_gradient) f.color(c);
    f.word(m.stroke_opacities.size());
    for (double o : m.stroke_opacities) f.num(o);
    f.num(m.sheen_factor); f.vec(m.sheen_direction);
    if (m.image) { auto at = m.attrs.find("resampling_algorithm"); f.num(at == m.attrs.end() ? 3 : at->second); }
    // a gradient runs between corners of the whole family (get_critical_point): the submobjects count
    if (m.sheen_factor != 0 || m.fill_gradient.size() >= 2 || m.stroke_gradient.size() >= 2 || m.stroke_opacities.size() >= 2) {
        f.vec(m.get_center());
        f.vec(m.get_critical_point(RIGHT)); f.vec(m.get_critical_point(UP)); f.vec(m.get_critical_point(OUT));
    }
    return f.h;
}

std::vector<DrawEntry> draw_entries(const std::vector<MobPtr>& mobs, const CameraConfig& cam) {
    std::vector<DrawEntry> out;
    if (cam.view.on) return out;
    auto order = flat_order(mobs);
    for (auto* m : order) if (m->view_of) return out;
    out.reserve(order.size());
    for (auto* m : order) {
        if (!m->image && !m->has_points()) continue;  // (draws nothing)
        out.push_back({m, look_of(*m), (uint32_t)(m->image ? 2000 : m->points.size() + 8)});
    }
    return out;
}

static void render_range(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam, bool layer, size_t first, size_t last, const uint8_t* under);
void render_mobjects(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam) { render_range(frame, mobs, cam, false, 0, 0, nullptr); }
void render_layer(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam, size_t first, size_t last, const uint8_t* under) {
    render_range(frame, mobs, cam, true, first, last, under);
}

static void render_range(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam, bool layer, size_t first, size_t last, const uint8_t* under) {
    struct Depth {
        double saved_factor, saved_outer;
        Depth(double sum) : saved_factor(t_point_cloud_factor), saved_outer(t_outer_pixel_sum) {
            if (t_render_depth++ == 0) t_outer_pixel_sum = sum;
            t_point_cloud_factor = t_outer_pixel_sum / sum;
        }
        ~Depth() { --t_render_depth; t_point_cloud_factor = saved_factor; t_outer_pixel_sum = saved_outer; }
    } depth((double)frame.width() + frame.height());
    if (!cam.view.on && !layer) capture_views(frame, mobs, cam);
    if (layer && under) {  // start from the picture of the entries before `first`
        cairo_surface_flush(frame.surface());
        std::memcpy(frame.mutable_data(), under, (size_t)frame.stride() * frame.height());
        frame.mark_dirty();
    }
    cairo_t* cr = cairo_create(frame.surface());
    const Color& bg = cam.background;
    if (!(layer && under)) {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, bg.r, bg.g, bg.b, bg.a);
        cairo_paint(cr);
    }
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    // Manim units -> pixels, y up.
    bool moving = cam.view.moving && cam.view.moving_width > 1e-9 && cam.view.moving_height > 1e-9;
    double sx = frame.width() / (moving ? cam.view.moving_width : cam.frame_width());
    double sy = frame.height() / (moving ? cam.view.moving_height : cam.frame_height);
    Vec3 centre = moving ? cam.view.moving_center : cam.frame_center;
    cairo_translate(cr, frame.width() / 2.0, frame.height() / 2.0);
    cairo_scale(cr, sx, -sy);
    cairo_translate(cr, -centre.x, -centre.y);
    // Manim's ThreeDCamera subtracts its frame centre when it projects and again in the Cairo matrix
    if (cam.view.on) cairo_translate(cr, -cam.view.frame_center.x, -cam.view.frame_center.y);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);  // Manim's Cairo camera keeps Cairo's default for joint_type AUTO
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    if (cam.view.on) {
        render_3d(cr, mobs, cam.view);
        cairo_destroy(cr);
        return;
    }
    std::vector<const VMobject*> order = flat_order(mobs);
    if (layer) {  // the entries of draw_entries: the ones that draw something
        size_t at = 0;
        for (auto* m : order) {
            if (!m->image && !m->has_points()) continue;
            if (at >= first && at < last) draw_one(cr, *m);
            ++at;
        }
    } else
        for (auto* m : order) draw_one(cr, *m);
    cairo_destroy(cr);
}

}  // namespace mc
