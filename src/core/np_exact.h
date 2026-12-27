#pragma once
// The arithmetic of numpy and scipy as Manim uses it, operation by operation. Two formulas that are equal on paper differ in
// the last bit, and Manim's numbers then decide things: whether a point of a graph lies on an axis (the colour of a Riemann
// rectangle), whether a line is 1.9999999999999998 or 2 long (the number of its dashes). So the points of a line, of its tip
// and of an axis are made the way Manim makes them, rounding by rounding. Measured against numpy 2.5 / scipy 1.18:
//   np.dot(points, matrix.T), two points or more (BLAS dgemm):  fma(z, c, fma(y, b, x * a)) for every row (a, b, c)
//   matrix @ vector and np.dot of a single point (dgemv):       fma(z, c, fma(x, a, y * b))
//   np.dot of two vectors, np.linalg.norm:                      (x * a + y * b) + z * c, not fused
//   np.sum of 8 numbers or more:                                eight partial sums, added in pairs, then the rest in order
#include <cmath>
#include <cstddef>

#include "core/math.h"

namespace mc {

// bezier.interpolate: (1 - alpha) * start + alpha * end (exactly start at 0 and end at 1, unlike start + alpha * (end - start))
inline double np_interpolate(double a, double b, double t) { return (1 - t) * a + t * b; }
inline Vec3 np_interpolate(const Vec3& a, const Vec3& b, double t) { return a * (1 - t) + b * t; }

// space_ops.normalize: vect / norm, zeros for a zero vector
inline Vec3 np_normalize(const Vec3& v) { double n = v.norm(); return n > 0 ? v / n : Vec3(); }

struct Mat3 { double m[3][3]; };

// space_ops.rotation_matrix(angle, axis) = scipy's Rotation.from_rotvec(angle * normalize(axis)).as_matrix(): through the
// quaternion, so a quarter turn is not cos / sin of the angle. A zero axis gives the identity.
inline Mat3 np_rotation_matrix(double angle, const Vec3& axis) {
    Vec3 rv = np_normalize(axis) * angle;
    double ang = rv.norm(), scale;
    if (ang <= 1e-3) { double a2 = ang * ang; scale = 0.5 - a2 / 48 + a2 * a2 / 3840; }
    else scale = std::sin(ang / 2) / ang;
    double x = scale * rv.x, y = scale * rv.y, z = scale * rv.z, w = std::cos(ang / 2);
    double x2 = x * x, y2 = y * y, z2 = z * z, w2 = w * w, xy = x * y, zw = z * w, xz = x * z, yw = y * w, yz = y * z, xw = x * w;
    return {{{x2 - y2 - z2 + w2, 2 * (xy - zw), 2 * (xz + yw)},
             {2 * (xy + zw), -x2 + y2 - z2 + w2, 2 * (yz - xw)},
             {2 * (xz - yw), 2 * (yz + xw), -x2 - y2 + z2 + w2}}};
}
// matrix @ vector (rotate_vector), and np.dot(points, matrix.T) of a mobject with one point
inline Vec3 np_matvec(const Mat3& r, const Vec3& v) {
    auto row = [&](const double* a) { return std::fma(v.z, a[2], std::fma(v.x, a[0], v.y * a[1])); };
    return {row(r.m[0]), row(r.m[1]), row(r.m[2])};
}
// one row of np.dot(points, matrix.T), for two points or more
inline Vec3 np_rowdot(const Mat3& r, const Vec3& p) {
    auto row = [&](const double* a) { return std::fma(p.z, a[2], std::fma(p.y, a[1], p.x * a[0])); };
    return {row(r.m[0]), row(r.m[1]), row(r.m[2])};
}
// space_ops.rotate_vector(vector, angle, axis)
inline Vec3 np_rotate_vector(const Vec3& v, double angle, const Vec3& axis = OUT) { return np_matvec(np_rotation_matrix(angle, axis), v); }

// space_ops.angle_between_vectors: 2 * arctan2(|n1 - n2|, |n1 + n2|); a few 1e-17 for parallel vectors, not 0
inline double np_angle_between(const Vec3& v1, const Vec3& v2) {
    Vec3 a = np_normalize(v1), b = np_normalize(v2);
    return 2 * std::atan2((a - b).norm(), (a + b).norm());
}

// bezier.bezier of a cubic: mt3 * P0 + 3 * t * mt2 * P1 + 3 * t2 * mt * P2 + t3 * P3
inline Vec3 np_bezier(const Vec3* p, double t) {
    double t2 = t * t, t3 = t2 * t, mt = 1 - t, mt2 = mt * mt, mt3 = mt2 * mt;
    return p[0] * mt3 + p[1] * (3 * t * mt2) + p[2] * (3 * t2 * mt) + p[3] * t3;
}

// np.sum of doubles (pairwise_sum in numpy's loops)
inline double np_sum(const double* a, std::size_t n) {
    if (n < 8) { double s = 0; for (std::size_t i = 0; i < n; ++i) s += a[i]; return n ? s : 0; }
    if (n > 128) { std::size_t h = (n / 2) - (n / 2) % 8; return np_sum(a, h) + np_sum(a + h, n - h); }
    double r[8];
    for (int j = 0; j < 8; ++j) r[j] = a[j];
    std::size_t i = 8;
    for (; i < n - n % 8; i += 8) for (int j = 0; j < 8; ++j) r[j] += a[i + j];
    double s = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
    for (; i < n; ++i) s += a[i];
    return s;
}

}  // namespace mc
