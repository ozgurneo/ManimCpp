#include "renderer.h"

#include <cstring>
#include <unordered_map>
#include <cairo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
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

// Manim's PNG of a transparent picture: the bytes of the pixel array as they are (Cairo's writer divides them by the alpha,
// Manim does not). A plain PNG writer: rows as the difference to the row above, runs of equal bytes, fixed Huffman codes.
static bool write_raw_png(const std::string& path, const uint8_t* bgra, int stride, int w, int h) {
    std::vector<uint32_t> table(256);
    for (uint32_t n = 0; n < 256; ++n) { uint32_t c = n; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; table[n] = c; }
    std::string file("\x89PNG\r\n\x1a\n", 8);
    auto be = [](std::string& s, uint32_t v) { for (int k = 24; k >= 0; k -= 8) s += (char)(v >> k & 255); };
    auto chunk = [&](const char* type, const std::string& data) {
        be(file, (uint32_t)data.size());
        std::string body = type + data;
        uint32_t c = 0xFFFFFFFFu;
        for (unsigned char b : body) c = table[(c ^ b) & 255] ^ (c >> 8);
        file += body;
        be(file, c ^ 0xFFFFFFFFu);
    };
    std::string z("\x78\x01", 2);
    uint32_t acc = 0, a1 = 1, a2 = 0;
    int bits = 0;
    auto put = [&](uint32_t v, int n) { acc |= v << bits; bits += n; while (bits >= 8) { z += (char)(acc & 255); acc >>= 8; bits -= 8; } };
    auto code = [&](uint32_t v, int n) { uint32_t r = 0; for (int k = 0; k < n; ++k) r |= (v >> k & 1) << (n - 1 - k); put(r, n); };
    auto symbol = [&](int s) { if (s < 144) code(48 + s, 8); else if (s < 256) code(400 + s - 144, 9); else if (s < 280) code(s - 256, 7); else code(192 + s - 280, 8); };
    put(1, 1); put(1, 2);  // the last block, fixed codes
    std::vector<uint8_t> above((size_t)w * 4, 0), row((size_t)w * 4), line((size_t)w * 4 + 1);
    int last = -1;
    size_t run = 0;
    auto flush_run = [&] {
        while (run >= 258) { symbol(285); code(0, 5); run -= 258; }  // 258 times the byte before
        for (; run > 0; --run) symbol(last);
    };
    for (int y = 0; y < h; ++y) {
        const uint32_t* px = (const uint32_t*)(bgra + (size_t)y * stride);
        for (int x = 0; x < w; ++x) {
            uint32_t p = px[x];
            row[x * 4] = (uint8_t)(p >> 16); row[x * 4 + 1] = (uint8_t)(p >> 8); row[x * 4 + 2] = (uint8_t)p; row[x * 4 + 3] = (uint8_t)(p >> 24);
        }
        line[0] = 2;  // filter "up"
        for (size_t k = 0; k < row.size(); ++k) line[k + 1] = (uint8_t)(row[k] - above[k]);
        above = row;
        for (uint8_t b : line) {
            a1 = (a1 + b) % 65521; a2 = (a2 + a1) % 65521;
            if (b == last) { ++run; continue; }
            flush_run();
            symbol(b);
            last = b;
        }
    }
    flush_run();
    symbol(256);
    if (bits > 0) put(0, 8 - bits);
    be(z, a2 << 16 | a1);
    std::string head;
    be(head, (uint32_t)w); be(head, (uint32_t)h);
    head += std::string("\x08\x06\0\0\0", 5);
    chunk("IHDR", head);
    chunk("IDAT", z);
    chunk("IEND", "");
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
    return std::fclose(f) == 0 && ok;
}

bool Frame::write_png(const std::string& path) const {
    const uint8_t* px = data();
    for (int y = 0; y < h_; ++y)
        for (int x = 0; x < w_; ++x)
            if ((((const uint32_t*)(px + (size_t)y * stride()))[x] >> 24) != 255) return write_raw_png(path, px, stride(), w_, h_);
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

// PIL's Geometry.c, as Image.transform(PERSPECTIVE) uses it: one source pixel for each centre of a target pixel, no
// averaging when the picture gets smaller. `px` has four 8-bit channels per pixel; false: outside the picture (transparent).
static inline int pil_clip(int v, int n) { return v < 0 ? 0 : v < n ? v : n - 1; }
static inline int pil_floor(double v) { return v < 0.0 ? (int)std::floor(v) : (int)v; }
static bool pil_sample(const unsigned char* px, int w, int h, int stride, int algo, double xin, double yin, unsigned char* out) {
    if (algo == 0) {  // nearest_filter32
        int x = xin < 0.0 ? -1 : (int)xin, y = yin < 0.0 ? -1 : (int)yin;
        if (x < 0 || x >= w || y < 0 || y >= h) return false;
        std::memcpy(out, px + (size_t)y * stride + 4 * (size_t)x, 4);
        return true;
    }
    if (xin < 0.0 || xin >= w || yin < 0.0 || yin >= h) return false;
    xin -= 0.5; yin -= 0.5;
    const int x = pil_floor(xin), y = pil_floor(yin);
    const double dx = xin - x, dy = yin - y;
    if (algo == 2) {  // bilinear_filter32RGB
        const unsigned char* r0 = px + (size_t)pil_clip(y, h) * stride;
        const unsigned char* r1 = y + 1 >= 0 && y + 1 < h ? px + (size_t)(y + 1) * stride : nullptr;
        const int x0 = pil_clip(x, w) * 4, x1 = pil_clip(x + 1, w) * 4;
        for (int b = 0; b < 4; ++b) {
            double v1 = r0[x0 + b] + (r0[x1 + b] - r0[x0 + b]) * dx;
            double v2 = r1 ? r1[x0 + b] + (r1[x1 + b] - r1[x0 + b]) * dx : v1;
            out[b] = (unsigned char)(v1 + (v2 - v1) * dy);
        }
        return true;
    }
    // bicubic_filter32RGB (the cubic with a = -1)
    auto cubic = [](double v1, double v2, double v3, double v4, double d) {
        double p1 = v2, p2 = -v1 + v3, p3 = 2 * (v1 - v2) + v3 - v4, p4 = -v1 + v2 - v3 + v4;
        return p1 + d * (p2 + d * (p3 + d * p4));
    };
    const int xs[4] = {pil_clip(x - 1, w) * 4, pil_clip(x, w) * 4, pil_clip(x + 1, w) * 4, pil_clip(x + 2, w) * 4};
    const unsigned char* rows[4] = {px + (size_t)pil_clip(y - 1, h) * stride, y >= 0 && y < h ? px + (size_t)y * stride : nullptr,
                                    y + 1 >= 0 && y + 1 < h ? px + (size_t)(y + 1) * stride : nullptr,
                                    y + 2 >= 0 && y + 2 < h ? px + (size_t)(y + 2) * stride : nullptr};
    for (int b = 0; b < 4; ++b) {
        double v[4];
        for (int k = 0; k < 4; ++k) {
            const unsigned char* r = rows[k];
            v[k] = r ? cubic(r[xs[0] + b], r[xs[1] + b], r[xs[2] + b], r[xs[3] + b], dx) : v[k - 1];
        }
        double c = cubic(v[0], v[1], v[2], v[3], dy);
        out[b] = c <= 0.0 ? 0 : c >= 255.0 ? 255 : (unsigned char)c;
    }
    return true;
}

// Camera.display_image_mobject (camera.py:1032): the four corners in pixels, the perspective transform that takes the
// picture to them (PIL's Image.transform with the mobject's resampling_algorithm), then Image.alpha_composite.
static void draw_image(cairo_t* cr, const VMobject& m) {
    const ImageData& im = *m.image;
    if (m.points.size() < 3 || im.width <= 0 || im.height <= 0 || m.fill_opacity <= 0) return;
    const int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, im.width);
    if ((size_t)stride * im.height > im.pixels.size()) return;
    // points_to_subpixel_coords; int_target_coords = astype(int64) (towards zero)
    const Vec3 corners[4] = {m.points[0], m.points[1], m.points[2], m.points.size() > 3 ? m.points[3] : m.points[1] + m.points[2] - m.points[0]};
    double tx[4], ty[4];
    long long shift_x = 0, shift_y = 0, size_x = 0, size_y = 0;
    for (int i = 0; i < 4; ++i) {
        tx[i] = corners[i].x; ty[i] = corners[i].y;
        cairo_user_to_device(cr, &tx[i], &ty[i]);
        if (!(std::abs(tx[i]) < 1e9) || !(std::abs(ty[i]) < 1e9)) return;
        long long ix = (long long)tx[i], iy = (long long)ty[i];
        if (i == 0 || ix < shift_x) shift_x = ix;
        if (i == 0 || iy < shift_y) shift_y = iy;
        if (i == 0 || ix > size_x) size_x = ix;
        if (i == 0 || iy > size_y) size_y = iy;
    }
    size_x -= shift_x; size_y -= shift_y;  // target_size: the smallest picture the corners fit in
    for (int i = 0; i < 4; ++i) { tx[i] -= (double)shift_x; ty[i] -= (double)shift_y; }
    if (size_x <= 0 || size_y <= 0) return;
    {   // nothing when the quadrilateral is flatter than half a pixel (the height from its longest side; Manim takes the
        // side before it twice)
        const int ring[4] = {0, 1, 3, 2};
        double sx[4], sy[4], len[4];
        int longest = 0;
        for (int i = 0; i < 4; ++i) {
            sx[i] = tx[ring[(i + 1) % 4]] - tx[ring[i]]; sy[i] = ty[ring[(i + 1) % 4]] - ty[ring[i]];
            len[i] = std::hypot(sx[i], sy[i]);
            if (len[i] > len[longest]) longest = i;
        }
        if (len[longest] == 0) return;
        const int prev = (longest + 3) % 4;
        if (std::abs(sx[longest] * sy[prev] - sy[longest] * sx[prev]) / len[longest] < 0.5) return;
    }
    // the coefficients of the transform: eight equations, np.linalg.solve
    double A[8][9];
    const double ox[4] = {0, (double)im.width, 0, (double)im.width}, oy[4] = {0, 0, (double)im.height, (double)im.height};
    for (int i = 0; i < 4; ++i) {
        const double r0[9] = {tx[i], ty[i], 1, 0, 0, 0, -ox[i] * tx[i], -ox[i] * ty[i], ox[i]};
        const double r1[9] = {0, 0, 0, tx[i], ty[i], 1, -oy[i] * tx[i], -oy[i] * ty[i], oy[i]};
        std::copy(r0, r0 + 9, A[2 * i]); std::copy(r1, r1 + 9, A[2 * i + 1]);
    }
    for (int c = 0; c < 8; ++c) {
        int p = c;
        for (int r = c + 1; r < 8; ++r) if (std::abs(A[r][c]) > std::abs(A[p][c])) p = r;
        if (A[p][c] == 0) return;  // (three corners on a line)
        if (p != c) std::swap_ranges(A[p], A[p] + 9, A[c]);
        const double rc = 1.0 / A[c][c];  // (LAPACK's order of operations: which pixels lie just inside an edge depends on the last bit)
        for (int r = c + 1; r < 8; ++r) {
            const double f = A[r][c] * rc;
            if (f != 0) for (int k = c; k < 9; ++k) A[r][k] -= f * A[c][k];
        }
    }
    double a[8];
    for (int c = 7; c >= 0; --c) {
        a[c] = A[c][8] / A[c][c];
        for (int r = 0; r < c; ++r) A[r][8] -= a[c] * A[r][c];
    }
    for (double v : a) if (!std::isfinite(v)) return;

    // ImageMobject.resampling_algorithm (PIL Resampling: 0 nearest, 2 bilinear, 3 bicubic; Image.transform takes no other)
    auto at = m.attrs.find("resampling_algorithm");
    const int algo = at == m.attrs.end() ? 3 : (int)at->second == 0 ? 0 : (int)at->second == 2 ? 2 : 3;
    // ImageMobject.set_opacity: pixel_array[:, :, 3] = orig_alpha * alpha, as 8 bits. PIL filters premultiplied pixels
    // (RGBA -> RGBa -> RGBA), except with nearest.
    const double opacity = std::clamp(m.fill_opacity, 0.0, 1.0);
    auto straight = [](unsigned char p, unsigned char al) { return al == 255 ? p : al == 0 ? (unsigned char)0 : (unsigned char)std::min(255, (2 * 255 * p + al) / (2 * al)); };
    auto muldiv = [](unsigned v, unsigned al) { unsigned t = v * al + 128; return (unsigned char)(((t >> 8) + t) >> 8); };
    std::vector<unsigned char> faded;
    const unsigned char* src = im.pixels.data();
    if (opacity < 1 && algo != 0) {
        faded.resize((size_t)stride * im.height);
        for (int y = 0; y < im.height; ++y)
            for (int x = 0; x < im.width; ++x) {
                const unsigned char* p = src + (size_t)y * stride + 4 * (size_t)x;
                unsigned char* q = &faded[(size_t)y * stride + 4 * (size_t)x];
                q[3] = (unsigned char)(p[3] * opacity);
                for (int k = 0; k < 3; ++k) q[k] = muldiv(straight(p[k], p[3]), q[3]);
            }
        src = faded.data();
    }

    // The frame itself when Cairo draws straight into it; else a picture of the target's size, painted where it belongs
    cairo_surface_t* target = cairo_get_target(cr);
    const bool direct = cairo_get_group_target(cr) == target && cairo_surface_get_type(target) == CAIRO_SURFACE_TYPE_IMAGE &&
                        (cairo_image_surface_get_format(target) == CAIRO_FORMAT_ARGB32 || cairo_image_surface_get_format(target) == CAIRO_FORMAT_RGB24);
    long long fx0 = shift_x, fy0 = shift_y, fx1 = shift_x + size_x, fy1 = shift_y + size_y;
    unsigned char* data = nullptr;
    int dstride = 0;
    std::vector<unsigned char> own;
    bool opaque_target = false;
    if (direct) {
        cairo_surface_flush(target);
        data = cairo_image_surface_get_data(target);
        dstride = cairo_image_surface_get_stride(target);
        opaque_target = cairo_image_surface_get_format(target) == CAIRO_FORMAT_RGB24;
        fx0 = std::max<long long>(fx0, 0); fy0 = std::max<long long>(fy0, 0);
        fx1 = std::min<long long>(fx1, cairo_image_surface_get_width(target)); fy1 = std::min<long long>(fy1, cairo_image_surface_get_height(target));
        if (!data) return;
    } else {
        double cx0, cy0, cx1, cy1;
        cairo_save(cr);
        cairo_identity_matrix(cr);
        cairo_clip_extents(cr, &cx0, &cy0, &cx1, &cy1);
        cairo_restore(cr);
        fx0 = std::max<long long>(fx0, (long long)std::floor(cx0)); fy0 = std::max<long long>(fy0, (long long)std::floor(cy0));
        fx1 = std::min<long long>(fx1, (long long)std::ceil(cx1)); fy1 = std::min<long long>(fy1, (long long)std::ceil(cy1));
        if (fx1 <= fx0 || fy1 <= fy0 || fx1 - fx0 > 16384 || fy1 - fy0 > 16384) return;
        dstride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, (int)(fx1 - fx0));
        own.assign((size_t)dstride * (size_t)(fy1 - fy0), 0);
        data = own.data();
    }
    if (fx1 <= fx0 || fy1 <= fy0) return;
    for (long long fy = fy0; fy < fy1; ++fy) {
        unsigned char* row = direct ? data + (size_t)fy * dstride : data + (size_t)(fy - fy0) * dstride - 4 * (size_t)fx0;
        const double yin = (double)(fy - shift_y) + 0.5;
        for (long long fx = fx0; fx < fx1; ++fx) {
            const double xin = (double)(fx - shift_x) + 0.5, den = a[6] * xin + a[7] * yin + 1;
            unsigned char s[4];
            if (!pil_sample(src, im.width, im.height, stride, algo, (a[0] * xin + a[1] * yin + a[2]) / den, (a[3] * xin + a[4] * yin + a[5]) / den, s)) continue;
            if (algo == 0) {
                const unsigned char al = s[3];
                s[3] = opacity < 1 ? (unsigned char)(al * opacity) : al;
                for (int k = 0; k < 3; ++k) s[k] = straight(s[k], al);
            } else if (s[3] != 255 && s[3] != 0)  // rgba2rgbA
                for (int k = 0; k < 3; ++k) s[k] = (unsigned char)std::min(255u, 255u * s[k] / s[3]);
            if (s[3] == 0) continue;
            unsigned char* d = row + 4 * (size_t)fx;
            if (!direct) { for (int k = 0; k < 3; ++k) d[k] = muldiv(s[k], s[3]); d[3] = s[3]; continue; }
            // ImagingAlphaComposite (AlphaComposite.c), on straight colours
            const uint32_t da = opaque_target ? 255u : d[3], blend = da * (255u - s[3]), outa255 = s[3] * 255u + blend;
            const uint32_t coef1 = s[3] * 255u * 255u * 128u / outa255, coef2 = 255u * 128u - coef1;
            const uint32_t t = outa255 + 0x80, oa = ((t >> 8) + t) >> 8;
            for (int k = 0; k < 3; ++k) {
                uint32_t v = s[k] * coef1 + straight(d[k], (unsigned char)da) * coef2 + (0x80u << 7);
                v = (((v >> 8) + v) >> 8) >> 7;
                d[k] = oa == 255 ? (unsigned char)v : muldiv(v, oa);
            }
            if (!opaque_target) d[3] = (unsigned char)oa;
        }
    }
    if (direct) { cairo_surface_mark_dirty_rectangle(target, (int)fx0, (int)fy0, (int)(fx1 - fx0), (int)(fy1 - fy0)); return; }
    cairo_surface_t* surf = cairo_image_surface_create_for_data(own.data(), CAIRO_FORMAT_ARGB32, (int)(fx1 - fx0), (int)(fy1 - fy0), dstride);
    cairo_save(cr);
    cairo_identity_matrix(cr);
    cairo_set_source_surface(cr, surf, (double)fx0, (double)fy0);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(surf);
}

// Camera.adjusted_thickness: config pixel sum / this camera's pixel sum. The outermost frame stands for the config; only a
// nested camera (a zoomed display's picture) has a smaller one.
static thread_local int t_render_depth = 0;
static thread_local double t_point_cloud_factor = 1;

// VMobject.color_using_background_image(VectorField.get_colored_background_image()): the colours of the field at every
// fifth pixel of the frame (truncated to bytes), enlarged to the frame by Pillow's Image.resize (bicubic). A table of what a
// function gives, kept per field and frame size; nullptr when the target is not an image.
static std::shared_ptr<const std::vector<uint32_t>> field_background(const std::shared_ptr<const std::function<Color(const Vec3&)>>& field,
                                                                     int W, int H) {
    struct Entry { std::weak_ptr<const std::function<Color(const Vec3&)>> field; int w, h; std::shared_ptr<const std::vector<uint32_t>> image; };
    static std::mutex mutex;
    static std::vector<Entry> entries;
    int pw = W / 5, ph = H / 5;
    if (pw < 2 || ph < 2) return nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const Entry& e) { return e.field.expired(); }), entries.end());
    for (auto& e : entries) if (e.w == W && e.h == H && e.field.lock() == field) return e.image;
    std::vector<double> small((size_t)pw * ph * 3);
    for (int j = 0; j < ph; ++j)
        for (int i = 0; i < pw; ++i) {
            // np.linspace(-fw / 2, fw / 2, pw), np.linspace(fh / 2, -fh / 2, ph)
            Color c = (*field)(Vec3{-frame_x_radius() + 2 * frame_x_radius() * i / (pw - 1), frame_y_radius() - 2 * frame_y_radius() * j / (ph - 1), 0});
            double* o = &small[((size_t)j * pw + i) * 3];
            o[0] = std::floor(std::clamp(c.r, 0.0, 1.0) * 255); o[1] = std::floor(std::clamp(c.g, 0.0, 1.0) * 255); o[2] = std::floor(std::clamp(c.b, 0.0, 1.0) * 255);
        }
    // Pillow's resampling: for each output pixel the source pixels within 2 of its centre, weighted with the bicubic kernel
    // (a = -0.5), rows first and then columns, each pass rounded to a byte
    auto taps = [](int in, int out, std::vector<int>& first, std::vector<std::array<double, 5>>& weight, std::vector<int>& count) {
        double scale = (double)in / out;
        first.resize(out); weight.resize(out); count.resize(out);
        for (int x = 0; x < out; ++x) {
            double center = (x + 0.5) * scale;
            int lo = std::max(0, (int)(center - 2 + 0.5)), hi = std::min(in, (int)(center + 2 + 0.5));
            double sum = 0;
            int n = std::min(5, hi - lo);
            for (int k = 0; k < n; ++k) {
                double t = std::abs(lo + k - center + 0.5), w = 0;
                if (t < 1) w = (1.5 * t - 2.5) * t * t + 1;
                else if (t < 2) w = ((-0.5 * t + 2.5) * t - 4) * t + 2;
                weight[x][k] = w; sum += w;
            }
            for (int k = 0; k < n; ++k) weight[x][k] /= sum;
            first[x] = lo; count[x] = n;
        }
    };
    auto to_byte = [](double v) { return std::clamp(std::floor(v + 0.5), 0.0, 255.0); };
    std::vector<int> first, count;
    std::vector<std::array<double, 5>> weight;
    taps(pw, W, first, weight, count);
    std::vector<double> wide((size_t)W * ph * 3);
    for (int j = 0; j < ph; ++j)
        for (int x = 0; x < W; ++x)
            for (int ch = 0; ch < 3; ++ch) {
                double v = 0;
                for (int k = 0; k < count[x]; ++k) v += weight[x][k] * small[((size_t)j * pw + first[x] + k) * 3 + ch];
                wide[((size_t)j * W + x) * 3 + ch] = to_byte(v);
            }
    taps(ph, H, first, weight, count);
    auto image = std::make_shared<std::vector<uint32_t>>((size_t)W * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            uint32_t px = 0xff000000u;
            for (int ch = 0; ch < 3; ++ch) {
                double v = 0;
                for (int k = 0; k < count[y]; ++k) v += weight[y][k] * wide[((size_t)(first[y] + k) * W + x) * 3 + ch];
                px |= (uint32_t)to_byte(v) << (16 - 8 * ch);
            }
            (*image)[(size_t)y * W + x] = px;
        }
    if (entries.size() >= 8) entries.erase(entries.begin());
    entries.push_back({field, W, H, image});
    return image;
}

// BackgroundColoredVMobjectDisplayer.display: the mobjects of a run, drawn in white (`white`, premultiplied as Cairo keeps it),
// are multiplied with the background image (their own colour, white unless it was set, counts too) and the product is laid over the frame as if it were not premultiplied, so the
// coverage A counts twice in the colour: colour * A * A + (1 - A) * what is below.
static thread_local bool t_field_run = false;
static void field_compose(cairo_t* cr, cairo_pattern_t* white, const VMobject& m) {
    cairo_surface_t* target = cairo_get_target(cr);
    std::shared_ptr<const std::vector<uint32_t>> image;
    int W = 0, H = 0;
    if (cairo_surface_get_type(target) == CAIRO_SURFACE_TYPE_IMAGE) {
        W = cairo_image_surface_get_width(target); H = cairo_image_surface_get_height(target);
        image = field_background(m.color_field, W, H);
    }
    cairo_surface_t* drawn = nullptr;
    if (image && (cairo_pattern_get_surface(white, &drawn) != CAIRO_STATUS_SUCCESS || cairo_surface_get_type(drawn) != CAIRO_SURFACE_TYPE_IMAGE ||
                  cairo_image_surface_get_format(drawn) != CAIRO_FORMAT_ARGB32)) image = nullptr;
    cairo_save(cr);
    cairo_pattern_t* colours = nullptr;
    if (image) {
        // the image belongs to the pixels of the frame, whatever the camera does. np.array(background * pixels / 255, uint8),
        // pixel by pixel (the drawn colours count as well: a line set to RED keeps the red part of the image)
        double ox = 0, oy = 0;
        cairo_surface_get_device_offset(drawn, &ox, &oy);
        int x0 = (int)std::lround(-ox), y0 = (int)std::lround(-oy), w = cairo_image_surface_get_width(drawn), h = cairo_image_surface_get_height(drawn);
        cairo_surface_flush(drawn);
        const unsigned char* src = cairo_image_surface_get_data(drawn);
        int src_stride = cairo_image_surface_get_stride(drawn);
        cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        unsigned char* dst = cairo_image_surface_get_data(out);
        int dst_stride = cairo_image_surface_get_stride(out);
        for (int y = 0; y < h; ++y) {
            int fy = std::clamp(y + y0, 0, H - 1);
            const uint32_t* in = (const uint32_t*)(src + (size_t)y * src_stride);
            uint32_t* o = (uint32_t*)(dst + (size_t)y * dst_stride);
            for (int x = 0; x < w; ++x) {
                uint32_t px = in[x], alpha = px >> 24;
                if (!alpha) { o[x] = 0; continue; }
                uint32_t back = (*image)[(size_t)fy * W + std::clamp(x + x0, 0, W - 1)], res = alpha << 24;
                for (int sh = 0; sh < 24; sh += 8) {
                    uint32_t straight = ((back >> sh) & 255) * ((px >> sh) & 255) / 255;  // Manim's product, read as not premultiplied
                    res |= ((straight * alpha + 127) / 255) << sh;
                }
                o[x] = res;
            }
        }
        cairo_surface_mark_dirty(out);
        cairo_new_path(cr);
        cairo_identity_matrix(cr);
        cairo_set_source_surface(cr, out, x0, y0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
        cairo_paint(cr);
        cairo_surface_destroy(out);
        cairo_restore(cr);
        return;
    } else {  // not an image to draw on: the colour of the field where each curve is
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
        colours = cairo_pop_group(cr);
    }
    cairo_new_path(cr);
    cairo_push_group(cr);                              // (colour * A * A, A), premultiplied:
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_mask(cr, white);                             //   (0, A)
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
    cairo_set_source(cr, white);
    cairo_paint(cr);                                   //   (0, A * (1 - A))
    cairo_push_group(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source(cr, colours);
    cairo_mask(cr, white);                             //   (colour * A, A)
    cairo_pattern_t* product = cairo_pop_group(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
    cairo_set_source(cr, product);
    cairo_mask(cr, white);                             //   + (colour * A * A, A * A)
    cairo_pattern_destroy(product);
    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_paint(cr);
    cairo_pattern_destroy(colours);
    cairo_restore(cr);
}

// `ends`: where the gradient of the colours starts and ends, when it is not the mobject's own (an axis of ThreeDAxes)
static void draw_one(cairo_t* cr, const VMobject& m, const Shade* shade = nullptr, const std::array<Vec3, 2>* ends = nullptr) {
    const double point_cloud_factor = t_point_cloud_factor;
    if (m.image) { draw_image(cr, m); return; }
    if (!m.has_points()) return;
    if (m.point_cloud) {  // Camera.display_point_cloud: whole pixels, written over what is there
        // thickness = 1 + (sw - 1) * (config pixel sum / camera pixel sum), then int(): below 1 the nudge range is empty and nothing is drawn
        int thickness = (int)(1 + (m.stroke_width - 1) * point_cloud_factor), first = -(thickness / 2) + (thickness % 2 ? 0 : 1);
        if (thickness < 1) return;
        if (thickness == 1) first = 0;
        cairo_matrix_t ctm;
        cairo_get_matrix(cr, &ctm);
        cairo_surface_t* target = cairo_get_target(cr);
        if (cairo_get_group_target(cr) == target && cairo_surface_get_type(target) == CAIRO_SURFACE_TYPE_IMAGE &&
            (cairo_image_surface_get_format(target) == CAIRO_FORMAT_ARGB32 || cairo_image_surface_get_format(target) == CAIRO_FORMAT_RGB24)) {
            // display_point_cloud: rgbas as 8 bits (cut, not rounded), thickened_coordinates: every point moved by the first
            // nudge, then every point by the second...; where two squares overlap the later nudge wins, not the later point
            cairo_surface_flush(target);
            unsigned char* data = cairo_image_surface_get_data(target);
            const int W = cairo_image_surface_get_width(target), H = cairo_image_surface_get_height(target), stride = cairo_image_surface_get_stride(target);
            const bool per_point = m.point_colors.size() == m.points.size();
            auto pixel_of = [&](const Color& k, double alpha) {
                auto b8 = [](double v) { return (uint32_t)(unsigned char)(int)(255.0 * std::clamp(v, 0.0, 1.0)); };
                auto mul = [](uint32_t v, uint32_t al) { uint32_t t = v * al + 128; return ((t >> 8) + t) >> 8; };
                const uint32_t al = b8(alpha);
                return al << 24 | mul(b8(k.r), al) << 16 | mul(b8(k.g), al) << 8 | mul(b8(k.b), al);
            };
            const size_t n = m.points.size();
            std::vector<long long> px(n), py(n);
            std::vector<uint32_t> colour(per_point ? n : 1, pixel_of(m.stroke_color, m.stroke_opacity));
            for (size_t i = 0; i < n; ++i) {
                double x = m.points[i].x, y = m.points[i].y;
                cairo_matrix_transform_point(&ctm, &x, &y);
                const bool ok = std::abs(x) < 1e15 && std::abs(y) < 1e15;
                px[i] = ok ? (long long)x : -1000000; py[i] = ok ? (long long)y : -1000000;
                if (per_point) colour[i] = pixel_of(m.point_colors[i], m.point_colors[i].a * m.stroke_opacity);
            }
            if (!data) return;
            for (int a = first; a < first + thickness; ++a)
                for (int b = first; b < first + thickness; ++b)
                    for (size_t i = 0; i < n; ++i) {
                        const long long x = px[i] + a, y = py[i] + b;
                        if (x < 0 || x >= W || y < 0 || y >= H) continue;
                        *((uint32_t*)(data + (size_t)y * stride) + x) = colour[per_point ? i : 0];
                    }
            cairo_surface_mark_dirty(target);
            return;
        }
        cairo_save(cr);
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
    // generate_rgbas_array: one colour and a sheen factor make a second, lighter colour (a gradient); fill, stroke and background stroke have their own rows
    bool rows = m.sheen_factor != 0 || m.fill_gradient.size() >= 2 || m.stroke_gradient.size() >= 2 || m.stroke_opacities.size() >= 2 ||
                m.fill_opacities.size() >= 2 || m.background_stroke_gradient.size() >= 2;
    if (rows && shade) {
        // ThreeDCamera.modified_rgbas: the first two rows (one row twice), each with the light of its corner
        auto paint = [&](const std::vector<Color>& list) {
            auto ch = [](double v) { return std::clamp(v, 0.0, 1.0); };
            const Color &a = list[0], &b = list[list.size() > 1 ? 1 : 0];
            cairo_pattern_t* pat = cairo_pattern_create_linear(shade->from.x, shade->from.y, shade->to.x, shade->to.y);
            cairo_pattern_add_color_stop_rgba(pat, 0, ch(a.r + shade->light0), ch(a.g + shade->light0), ch(a.b + shade->light0), ch(a.a));
            cairo_pattern_add_color_stop_rgba(pat, 1, ch(b.r + shade->light1), ch(b.g + shade->light1), ch(b.b + shade->light1), ch(b.a));
            cairo_set_source(cr, pat);
            cairo_pattern_destroy(pat);
        };
        auto visible = [](const std::vector<Color>& list) { return list[0].a > 0 || (list.size() > 1 && list[1].a > 0); };
        std::vector<Color> back = m.stroke_rgbas(true), fill = m.fill_rgbas(), line = m.stroke_rgbas();
        if (m.background_stroke_width > 0 && !back.empty() && visible(back)) {
            paint(back);
            cairo_set_line_width(cr, m.background_stroke_width * 0.01);
            stroke_path(cr, &m);
        }
        if (!fill.empty() && visible(fill)) {
            cairo_set_fill_rule(cr, m.even_odd_fill ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
            paint(fill);
            cairo_fill_preserve(cr);
        }
        if (m.stroke_width > 0 && !line.empty() && visible(line)) {
            paint(line);
            cairo_set_line_width(cr, m.stroke_width * 0.01);
            stroke_path(cr, &m);
        }
        cairo_new_path(cr);
        return;
    }
    if (!rows || shade) stroke(cr, m.background_stroke_color, m.background_stroke_width, m.background_stroke_opacity, shade, &m);
    if (rows && !shade) {
        // VMobject.get_gradient_start_and_end_points: the corner towards sheen_direction (UL by default); with shade_in_3d the
        // first point and the "end corner" (get_3d_vmob_gradient_start_and_end_points)
        Vec3 c = m.get_center();
        Vec3 off = (m.get_critical_point(RIGHT) - c) * m.sheen_direction.x + (m.get_critical_point(UP) - c) * m.sheen_direction.y +
                   (m.get_critical_point(OUT) - c) * m.sheen_direction.z;
        Vec3 from = c - off, to = c + off;
        if (m.shade_in_3d) { from = m.points.empty() ? Vec3() : m.points[0]; to = m.points.empty() ? Vec3() : m.points[(m.points.size() - 1) / 6 * 3]; }
        if (ends) { from = (*ends)[0]; to = (*ends)[1]; }
        // Camera.set_cairo_context_color: one row is a plain colour, several are a linear gradient with even stops
        auto paint = [&](const std::vector<Color>& list) {
            if (list.size() == 1) { cairo_set_source_rgba(cr, list[0].r, list[0].g, list[0].b, std::clamp(list[0].a, 0.0, 1.0)); return; }
            cairo_pattern_t* pat = cairo_pattern_create_linear(from.x, from.y, to.x, to.y);
            for (size_t i = 0; i < list.size(); ++i)
                cairo_pattern_add_color_stop_rgba(pat, i / (double)(list.size() - 1), list[i].r, list[i].g, list[i].b, std::clamp(list[i].a, 0.0, 1.0));
            cairo_set_source(cr, pat);
            cairo_pattern_destroy(pat);
        };
        auto visible = [](const std::vector<Color>& list) { for (auto& k : list) if (k.a > 0) return true; return false; };
        std::vector<Color> back = m.stroke_rgbas(true), fill = m.fill_rgbas(), line = m.stroke_rgbas();
        if (m.background_stroke_width > 0 && visible(back)) {
            paint(back);
            cairo_set_line_width(cr, m.background_stroke_width * 0.01);
            stroke_path(cr, &m);
        }
        if (visible(fill)) {
            cairo_set_fill_rule(cr, m.even_odd_fill ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
            paint(fill);
            cairo_fill_preserve(cr);
        }
        if (m.stroke_width > 0 && visible(line)) {
            paint(line);
            cairo_set_line_width(cr, m.stroke_width * 0.01);
            stroke_path(cr, &m);
        }
        cairo_new_path(cr);
        return;
    }
    // Manim draws a run of the lines in the colours of a field in white into one image and multiplies it with the background image
    // (field_compose), the fill like the stroke; alone, this one is its own run
    const bool alone = m.color_field && !t_field_run;
    if (alone) cairo_push_group(cr);
    if (m.fill_opacity > 0) {
        cairo_set_fill_rule(cr, m.even_odd_fill ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
        set_paint(cr, m.fill_color, m.fill_opacity, shade);
        cairo_fill_preserve(cr);
    }
    if (m.color_field && m.stroke_width > 0 && m.stroke_opacity > 0) {
        cairo_set_line_width(cr, m.stroke_width * 0.01);
        cairo_set_source_rgba(cr, m.stroke_color.r, m.stroke_color.g, m.stroke_color.b, std::clamp(m.stroke_opacity, 0.0, 1.0));
        cairo_stroke(cr);
    } else stroke(cr, m.stroke_color, m.stroke_width, m.stroke_opacity, shade, &m);
    if (alone) {
        cairo_pattern_t* white = cairo_pop_group(cr);
        field_compose(cr, white, m);
        cairo_pattern_destroy(white);
    }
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
        if (m.shade_in_3d && view.should_apply_shading && !m.points.empty() && !m.image) {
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

// Camera.reset_pixel_shape -> resize_frame_shape: the zoomed camera's frame gets the shape of its pixels at every capture
void fit_zoomed_frame(VMobject& frame, int pixel_width, int pixel_height) {
    const double w = frame.width(), h = frame.height(), to = w * pixel_height / pixel_width;
    if (h <= 0 || std::abs(to - h) <= 1e-13 * h) return;
    const Vec3 at = frame.get_center();
    for (auto* m : frame.family()) for (auto& p : m->points) p.y = at.y + (p.y - at.y) * (to / h);
}

// Manim's MultiCamera: every display gets the picture its own camera takes of the scene (without the display itself),
// at the size the display has in this frame.
static void capture_views(Frame& frame, const std::vector<MobPtr>& mobs, const CameraConfig& cam) {
    bool moving = cam.view.moving && cam.view.moving_width > 1e-9 && cam.view.moving_height > 1e-9;
    double fw = moving ? cam.view.moving_width : cam.frame_width(), fh = moving ? cam.view.moving_height : cam.frame_height;
    size_t seen = 0;
    if (cam.view.seen_from) while (seen < mobs.size() && mobs[seen].get() != cam.view.seen_from) ++seen;
    if (seen == mobs.size()) seen = 0;
    for (auto& top : mobs)
        for (auto* m : top->family()) {
            if (!m->view_of && m->attrs.count("camera_opacity")) m->fill_opacity = 1;
            if (!m->view_of || m->points.size() < 3) continue;
            double w = m->width(), h = m->height();  // MultiCamera.update_sub_cameras: with the display frame
            int pw = (int)(frame.width() * w / fw), ph = (int)(frame.height() * h / fh);
            if (pw < 1 || ph < 1 || pw > 8192 || ph > 8192) continue;
            std::vector<MobPtr> others;
            for (size_t k = seen; k < mobs.size(); ++k) {
                auto& o = mobs[k];
                bool own = false;
                for (auto* f : o->family()) own = own || f == m;
                if (!own) others.push_back(o);
            }
            CameraConfig sub = cam;
            sub.pixel_width = pw; sub.pixel_height = ph;
            fit_zoomed_frame(*m->view_of, pw, ph);
            sub.view.moving = true;
            sub.view.moving_center = m->view_of->get_center();
            sub.view.moving_width = m->view_of->width();
            sub.view.moving_height = m->view_of->height();
            sub.view.has_background = false;
            sub.view.seen_from = nullptr;
            // MovingCamera(**zoomed_camera_config): its own background colour (config.background_color unless it is given)
            auto own_colour = [&](const char* k, double d) { auto it = m->attrs.find(k); return it == m->attrs.end() ? d : it->second; };
            sub.background = Color{own_colour("camera_red", sub.background.r), own_colour("camera_green", sub.background.g), own_colour("camera_blue", sub.background.b),
                                   own_colour("camera_opacity", 1)};
            m->fill_opacity = 1;  // the picture is the camera's own pixels: FadeOut and fade() reach the display frame only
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
static std::vector<const VMobject*> flat_order(const std::vector<MobPtr>& mobs, const Camera3D& view) {
    std::unordered_map<const VMobject*, int> left;
    for (auto& top : mobs)
        for (auto* m : static_cast<const VMobject&>(*top).family()) ++left[m];
    std::vector<const VMobject*> order;
    for (auto& top : mobs)
        for (auto* m : static_cast<const VMobject&>(*top).family())
            if (--left[m] == 0) order.push_back(m);
    // Stable sort of every family member by z_index, like Manim (the edges of a Graph lie under its vertices).
    std::stable_sort(order.begin(), order.end(), [](const VMobject* a, const VMobject* b) { return a->z_index < b->z_index; });
    if (!view.order.empty() && view.order.size() == order.size() && std::all_of(view.order.begin(), view.order.end(), [&](const VMobject* m) { return left.count(m) > 0; }))
        return view.order;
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
    for (auto& p : m.gradient_points) f.vec(p);
    f.word(m.background_stroke_gradient.size());
    for (auto& c : m.background_stroke_gradient) f.color(c);
    f.word(m.fill_opacities.size());
    for (double o : m.fill_opacities) f.num(o);
    if (m.image) { auto at = m.attrs.find("resampling_algorithm"); f.num(at == m.attrs.end() ? 3 : at->second); }
    // a gradient runs between corners of the whole family (get_critical_point): the submobjects count
    if (m.sheen_factor != 0 || m.fill_gradient.size() >= 2 || m.stroke_gradient.size() >= 2 || m.stroke_opacities.size() >= 2 ||
        m.fill_opacities.size() >= 2 || m.background_stroke_gradient.size() >= 2) {
        f.vec(m.get_center());
        f.vec(m.get_critical_point(RIGHT)); f.vec(m.get_critical_point(UP)); f.vec(m.get_critical_point(OUT));
    }
    return f.h;
}

std::vector<DrawEntry> draw_entries(const std::vector<MobPtr>& mobs, const CameraConfig& cam) {
    std::vector<DrawEntry> out;
    if (cam.view.on) return out;
    auto order = flat_order(mobs, cam.view);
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
    Color bg = cam.background;
    if (cam.view.has_background) { bg = cam.view.background; bg.a = cam.background.a; }
    if (!(layer && under)) {  // Camera.init_background: color_to_int_rgba truncates, and the colour is not multiplied with the opacity
        auto byte = [](double v) { return (uint32_t)(std::clamp(v, 0.0, 1.0) * 255); };
        const uint32_t pixel = byte(bg.a) << 24 | byte(bg.r) << 16 | byte(bg.g) << 8 | byte(bg.b);
        cairo_surface_flush(frame.surface());
        uint8_t* data = frame.mutable_data();
        for (int y = 0; y < frame.height(); ++y) std::fill_n((uint32_t*)(data + (size_t)y * frame.stride()), frame.width(), pixel);
        frame.mark_dirty();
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
    // Manim's ThreeDCamera subtracts its frame centre when it projects and again in the Cairo matrix (there the one of the
    // first frame drawn: the context is cached)
    if (cam.view.on) {
        const Vec3& cc = cam.view.cairo_center_set ? cam.view.cairo_center : cam.view.frame_center;
        cairo_translate(cr, -cc.x, -cc.y);
    }
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);  // Manim's Cairo camera keeps Cairo's default for joint_type AUTO
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    if (cam.view.on) {
        render_3d(cr, mobs, cam.view);
        cairo_destroy(cr);
        return;
    }
    std::vector<const VMobject*> order = flat_order(mobs, cam.view);
    std::vector<const VMobject*> run;
    // the parts of an axis of ThreeDAxes: axis.get_edge_center(-light), axis.get_edge_center(light), asked when it is drawn
    std::unordered_map<const VMobject*, std::array<Vec3, 2>> sheen_ends;
    for (auto* axis : order) {
        auto light = axis->attrs.find("sheen_light_x");
        if (light == axis->attrs.end()) continue;
        Vec3 vect{light->second, axis->attrs.at("sheen_light_y"), axis->attrs.at("sheen_light_z")};
        std::array<Vec3, 2> ends{axis->get_critical_point(vect * -1.0), axis->get_critical_point(vect)};
        for (auto* m : axis->family()) if (m->gradient_points.size() == 2) sheen_ends[m] = ends;
    }
    auto ends_of = [&](const VMobject* m) { auto it = sheen_ends.empty() ? sheen_ends.end() : sheen_ends.find(m); return it == sheen_ends.end() ? nullptr : &it->second; };
    if (layer) {  // the entries of draw_entries: the ones that draw something
        size_t at = 0;
        for (auto* m : order) {
            if (!m->image && !m->has_points()) continue;
            if (at >= first && at < last) run.push_back(m);
            ++at;
        }
    } else run = order;
    // it.groupby(vmobjects, lambda vm: vm.get_background_image()): neighbours with the same image are one picture
    for (size_t i = 0; i < run.size();) {
        size_t j = i + 1;
        auto in_field = [&](const VMobject* m) { return m->color_field && !m->image; };
        if (in_field(run[i])) while (j < run.size() && run[j]->color_field == run[i]->color_field && in_field(run[j])) ++j;
        if (j - i < 2) { draw_one(cr, *run[i], nullptr, ends_of(run[i])); i = j; continue; }
        cairo_push_group(cr);
        t_field_run = true;
        for (size_t k = i; k < j; ++k) draw_one(cr, *run[k], nullptr, ends_of(run[k]));
        t_field_run = false;
        cairo_pattern_t* white = cairo_pop_group(cr);
        field_compose(cr, white, *run[i]);
        cairo_pattern_destroy(white);
        i = j;
    }
    cairo_destroy(cr);
}

}  // namespace mc
