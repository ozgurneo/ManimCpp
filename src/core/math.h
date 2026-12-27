#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mc {

// How much stack this thread has in use, measured from the least it was ever seen to have in use (stacks grow downwards
// on every system this is built for). The readers that call themselves for every bracket ask it besides counting their
// levels: a level costs a few KB in an optimised build and several times that in a Debug build, and a thread's stack is
// small (512 KB on macOS, 1 MB on Windows), so a count alone that is right for one build overflows in another.
inline std::size_t stack_used() {
    static thread_local std::uintptr_t top = 0;
    char here = 0;
    const std::uintptr_t at = (std::uintptr_t)&here;
    if (at > top) top = at;
    return (std::size_t)(top - at);
}
// What such a reader may use before it gives up: most of the smallest stack a thread gets on the system
#ifdef __APPLE__
constexpr std::size_t kStackForNesting = 384 * 1024;
#else
constexpr std::size_t kStackForNesting = 640 * 1024;
#endif


constexpr double PI = 3.14159265358979323846;
constexpr double TAU = 2.0 * PI;
constexpr double DEGREES = PI / 180.0;

struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3() = default;
    Vec3(double x_, double y_, double z_ = 0) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(double s) { x *= s; y *= s; z *= s; return *this; }
    bool operator==(const Vec3& o) const { return x == o.x && y == o.y && z == o.z; }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    double norm() const { return std::sqrt(x * x + y * y + z * z); }
    Vec3 normalized() const { double n = norm(); return n > 1e-12 ? *this / n : Vec3(); }
};
inline Vec3 operator*(double s, const Vec3& v) { return v * s; }

inline const Vec3 ORIGIN{0, 0, 0}, UP{0, 1, 0}, DOWN{0, -1, 0}, LEFT{-1, 0, 0}, RIGHT{1, 0, 0},
    UL{-1, 1, 0}, UR{1, 1, 0}, DL{-1, -1, 0}, DR{1, -1, 0}, IN{0, 0, -1}, OUT{0, 0, 1};

inline double lerp(double a, double b, double t) { return a + (b - a) * t; }
inline Vec3 lerp(const Vec3& a, const Vec3& b, double t) { return a + (b - a) * t; }
inline double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }
// The frame of the scene as Manim's `config` has it (frame_width, frame_height; 14.22 x 8 by default). evaluate() sets
// it from the project at every call (per thread), so the constants that depend on it (to_edge, the default size of
// axes, ...) follow config.frame_width / config.frame_height without any state being carried between frames.
struct FrameConfig { double width = 8.0 * 16.0 / 9.0, height = 8.0; double background[3] = {0, 0, 0}; int pixel_width = 1920; double camera_width = 0, camera_height = 0; };  // background: config.background_color
inline FrameConfig& frame_config() { static thread_local FrameConfig c; return c; }
inline double frame_x_radius() { return frame_config().width / 2; }
inline double frame_y_radius() { return frame_config().height / 2; }
inline bool approx(const Vec3& a, const Vec3& b, double tol = 1e-6) { return (a - b).norm() < tol; }
// VMobject.consider_points_equals_2d (what the camera splits and closes subpaths with): numpy.isclose on x and y only,
// |a - b| <= atol + 1e-5 * |b|
inline bool approx2d_rel(const Vec3& a, const Vec3& b, double atol = 1e-6) {
    auto close = [&](double x0, double x1) {
        if (x0 == x1) return true;
        double d = std::abs(x0 - x1);
        return std::isfinite(d) && d <= atol + 1e-5 * std::abs(x1);
    };
    return close(a.x, b.x) && close(a.y, b.y);
}

// Rotation of a point about an axis through the origin (Rodrigues).
inline Vec3 rotate_vec(const Vec3& v, double angle, const Vec3& axis = OUT) {
    if (axis.norm() <= 1e-12) return v;  // rotation_matrix with a zero axis: the identity (space_ops.py:264)
    // Rotation.from_rotvec(angle * normalize(axis)).as_matrix(), by way of the quaternion as in SciPy: a quarter turn makes
    // 1.0000000000000002 out of 1, and DashedLine counts its dashes with that (5.000000000000001 / 0.1 rounded up)
    const Vec3 r = axis.normalized() * angle;
    const double a = r.norm(), f = a <= 1e-3 ? 0.5 - a * a / 48 + a * a * a * a / 3840 : std::sin(a / 2) / a, w = std::cos(a / 2);
    const Vec3 q = r * f;
    const double x2 = q.x * q.x, y2 = q.y * q.y, z2 = q.z * q.z, w2 = w * w, xy = q.x * q.y, zw = q.z * w, xz = q.x * q.z, yw = q.y * w, yz = q.y * q.z, xw = q.x * w;
    return {v.x * (x2 - y2 - z2 + w2) + v.y * (2 * (xy - zw)) + v.z * (2 * (xz + yw)),
            v.x * (2 * (xy + zw)) + v.y * (-x2 + y2 - z2 + w2) + v.z * (2 * (yz - xw)),
            v.x * (2 * (xz - yw)) + v.y * (2 * (yz + xw)) + v.z * (-x2 - y2 + z2 + w2)};
}

// Cubic bezier evaluation.
inline Vec3 bezier(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, double t) {
    double u = 1 - t;
    return a * (u * u * u) + b * (3 * u * u * t) + c * (3 * u * t * t) + d * (t * t * t);
}

// Split cubic (a,b,c,d) at t; writes the part between t0 and t1 into out[4].
inline void partial_bezier(const Vec3* p, double t0, double t1, Vec3* out) {
    auto split = [](const Vec3* q, double t, Vec3* left, Vec3* right) {
        Vec3 ab = lerp(q[0], q[1], t), bc = lerp(q[1], q[2], t), cd = lerp(q[2], q[3], t);
        Vec3 abc = lerp(ab, bc, t), bcd = lerp(bc, cd, t), m = lerp(abc, bcd, t);
        if (left) { left[0] = q[0]; left[1] = ab; left[2] = abc; left[3] = m; }
        if (right) { right[0] = m; right[1] = bcd; right[2] = cd; right[3] = q[3]; }
    };
    if (t1 < t0 && t0 < 1 && t1 > 0) {  // backwards: Manim's portion matrix holds for any a, b (utils/bezier.py partial_bezier_points)
        const double a = t0, b = t1, ma = 1 - a, mb = 1 - b;
        const double m[4][4] = {{ma * ma * ma, 3 * ma * ma * a, 3 * ma * a * a, a * a * a},
                                {ma * ma * mb, 2 * ma * a * mb + ma * ma * b, a * a * mb + 2 * ma * a * b, a * a * b},
                                {ma * mb * mb, a * mb * mb + 2 * ma * mb * b, 2 * a * mb * b + ma * b * b, a * b * b},
                                {mb * mb * mb, 3 * mb * mb * b, 3 * mb * b * b, b * b * b}};
        for (int i = 0; i < 4; ++i) out[i] = p[0] * m[i][0] + p[1] * m[i][1] + p[2] * m[i][2] + p[3] * m[i][3];
        return;
    }
    if (t1 <= t0) { for (int i = 0; i < 4; ++i) out[i] = bezier(p[0], p[1], p[2], p[3], t1 < t0 && t1 <= 0 && t0 < 1 ? 0.0 : t0); return; }
    if (t0 >= 1) { for (int i = 0; i < 4; ++i) out[i] = p[3]; return; }
    if (t0 >= 0 && t1 <= 1) {
        // Manim's arithmetic (utils/bezier.py partial_bezier_points, the portion matrix): the last bit decides how many
        // dashes a DashedLine of a "round" length gets
        double a = t0, b = t1, ma = 1 - a, mb = 1 - b, a2 = a * a, b2 = b * b, ma2 = ma * ma, mb2 = mb * mb;
        double m[4][4] = {{ma2 * ma, 3 * ma2 * a, 3 * ma * a2, a2 * a},
                          {ma2 * mb, 2 * ma * a * mb + ma2 * b, a2 * mb + 2 * ma * a * b, a2 * b},
                          {ma * mb2, a * mb2 + 2 * ma * mb * b, 2 * a * mb * b + ma * b2, a * b2},
                          {mb2 * mb, 3 * mb2 * b, 3 * mb * b2, b2 * b}};
        for (int i = 0; i < 4; ++i) out[i] = p[0] * m[i][0] + p[1] * m[i][1] + p[2] * m[i][2] + p[3] * m[i][3];
        return;
    }
    Vec3 right[4];
    split(p, t0, nullptr, right);
    double tt = (t1 - t0) / (1 - t0 + 1e-15);
    split(right, std::min(1.0, tt), out, nullptr);
}

struct Color {
    double r = 1, g = 1, b = 1, a = 1;
    static Color from_hex(const std::string& hex);
    std::string to_hex() const;          // Manim: truncates
    std::string to_hex_nearest() const;  // rounds; "#RRRRGGGGBBBB" when 8 bits are not enough
    static Color interp(const Color& a, const Color& b, double t) {
        return {lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t), lerp(a.a, b.a, t)};
    }
    bool operator==(const Color& o) const { return r == o.r && g == o.g && b == o.b && a == o.a; }
};

// Manim's named colours (WHITE, BLUE, RED_A ...). Names resolve case-insensitively.
bool lookup_named_color(const std::string& name, Color& out);
Color parse_color(const std::string& s);  // "#RRGGBB", "#RRGGBBAA" or a Manim name
void register_named_color(const std::string& name, const std::string& hex);
const std::vector<std::pair<std::string, std::string>>& named_colors();
// The namespaced palettes XKCD, X11, SVGNAMES, DVIPSNAMES, BS381 and AS2700 (color_palettes.cpp): XKCD.AQUA is ("XKCD", "AQUA").
bool is_color_palette(const std::string& ns);
bool lookup_palette_color(const std::string& ns, const std::string& name, std::string& hex);

}  // namespace mc
