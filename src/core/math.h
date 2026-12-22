#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mc {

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
struct FrameConfig { double width = 8.0 * 16.0 / 9.0, height = 8.0; double background[3] = {0, 0, 0}; };  // background: config.background_color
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
    Vec3 k = axis.normalized();
    double c = std::cos(angle), s = std::sin(angle);
    return v * c + k.cross(v) * s + k * (k.dot(v) * (1 - c));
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
    if (t1 <= t0) { for (int i = 0; i < 4; ++i) out[i] = bezier(p[0], p[1], p[2], p[3], t0); return; }
    Vec3 right[4];
    split(p, t0, nullptr, right);
    double tt = (t1 - t0) / (1 - t0 + 1e-15);
    if (t0 >= 1) { for (int i = 0; i < 4; ++i) out[i] = p[3]; return; }
    split(right, std::min(1.0, tt), out, nullptr);
}

struct Color {
    double r = 1, g = 1, b = 1, a = 1;
    static Color from_hex(const std::string& hex);
    std::string to_hex() const;          // Manim: truncates
    std::string to_hex_nearest() const;  // rounds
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
