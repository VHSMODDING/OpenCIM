// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace ocim {

struct Vec2 { float x = 0, y = 0; };
struct Vec3 { float x = 0, y = 0, z = 0; };

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(Vec3 a) {
    const float l = length(a);
    return l > 0 ? a * (1.0f / l) : a;
}

constexpr float kPi = 3.14159265358979f;

/// Column-major 4x4 matrix, as OpenGL expects.
struct Mat4 {
    std::array<float, 16> m{};

    friend Mat4 operator*(const Mat4& a, const Mat4& b) {
        Mat4 r;
        for (int c = 0; c < 4; ++c)
            for (int row = 0; row < 4; ++row)
                for (int k = 0; k < 4; ++k) r.m[c * 4 + row] += a.m[k * 4 + row] * b.m[c * 4 + k];
        return r;
    }

    static Mat4 identity() {
        Mat4 r;
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1;
        return r;
    }

    Vec3 point(Vec3 v) const {
        return {m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12], m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13],
                m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14]};
    }
    Vec3 direction(Vec3 v) const {
        return {m[0] * v.x + m[4] * v.y + m[8] * v.z, m[1] * v.x + m[5] * v.y + m[9] * v.z, m[2] * v.x + m[6] * v.y + m[10] * v.z};
    }
    /// Inverse of an affine matrix; identity when it is singular.
    Mat4 affineInverse() const {
        const Vec3 a{m[0], m[1], m[2]}, b{m[4], m[5], m[6]}, c{m[8], m[9], m[10]};
        const Vec3 bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
        const float det = dot(a, bc);
        if (std::abs(det) < 1e-12f) return identity();
        Mat4 r;
        r.m = {bc.x / det, ca.x / det, ab.x / det, 0, bc.y / det, ca.y / det, ab.y / det, 0, bc.z / det, ca.z / det, ab.z / det, 0, 0, 0, 0, 1};
        const Vec3 t = r.direction({m[12], m[13], m[14]});
        r.m[12] = -t.x;
        r.m[13] = -t.y;
        r.m[14] = -t.z;
        return r;
    }

    static Mat4 orthographic(float halfWidth, float halfHeight, float zNear, float zFar) {
        Mat4 r;
        r.m[0] = 1 / halfWidth;
        r.m[5] = 1 / halfHeight;
        r.m[10] = -2 / (zFar - zNear);
        r.m[14] = -(zFar + zNear) / (zFar - zNear);
        r.m[15] = 1;
        return r;
    }

    static Mat4 perspective(float fovY, float aspect, float zNear, float zFar) {
        const float f = 1.0f / std::tan(fovY / 2);
        Mat4 r;
        r.m[0] = f / aspect;
        r.m[5] = f;
        r.m[10] = (zFar + zNear) / (zNear - zFar);
        r.m[11] = -1;
        r.m[14] = 2 * zFar * zNear / (zNear - zFar);
        return r;
    }

    static Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up) {
        const Vec3 f = normalize(target - eye);
        const Vec3 s = normalize(cross(f, up));
        const Vec3 u = cross(s, f);
        Mat4 r;
        r.m = {s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0, -dot(s, eye), -dot(u, eye), dot(f, eye), 1};
        return r;
    }
};

/// View frustum extracted from a view-projection matrix.
struct Frustum {
    struct Plane { Vec3 n; float d; };
    std::array<Plane, 6> planes;

    explicit Frustum(const Mat4& vp) {
        const auto& m = vp.m;
        const auto row = [&](int i) { return std::array<float, 4>{m[i], m[4 + i], m[8 + i], m[12 + i]}; };
        const auto w = row(3);
        for (int i = 0; i < 6; ++i) {
            const auto r = row(i / 2);
            const float s = (i & 1) ? -1.0f : 1.0f;
            const Vec3 n{w[0] + s * r[0], w[1] + s * r[1], w[2] + s * r[2]};
            const float l = length(n);
            planes[i] = {n * (1 / l), (w[3] + s * r[3]) / l};
        }
    }

    bool sphereVisible(Vec3 c, float radius) const {
        return std::all_of(planes.begin(), planes.end(),
                           [&](const Plane& p) { return dot(p.n, c) + p.d >= -radius; });
    }
};

} // namespace ocim
