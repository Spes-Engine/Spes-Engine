#pragma once

#include "spes/core/types.h"
#include "spes/math/simd.h"
#include "spes/math/vec.h"

namespace spes {

// Conventions (see README): column-major storage, column vectors (result = M * v),
// right-handed coordinates, Y up, the camera looks down -Z.

struct Mat3 {
    Vec3 cols[3] = {Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f)};

    constexpr Mat3() = default;
    constexpr Mat3(Vec3 c0, Vec3 c1, Vec3 c2) : cols{c0, c1, c2} {}

    constexpr f32& operator()(usize row, usize col) { return cols[col][row]; }
    constexpr const f32& operator()(usize row, usize col) const { return cols[col][row]; }

    constexpr bool operator==(const Mat3&) const = default;
};

struct Mat4 {
    Vec4 cols[4] = {Vec4(1.0f, 0.0f, 0.0f, 0.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), Vec4(0.0f, 0.0f, 1.0f, 0.0f),
                    Vec4(0.0f, 0.0f, 0.0f, 1.0f)};

    constexpr Mat4() = default;
    constexpr Mat4(Vec4 c0, Vec4 c1, Vec4 c2, Vec4 c3) : cols{c0, c1, c2, c3} {}

    constexpr f32& operator()(usize row, usize col) { return cols[col][row]; }
    constexpr const f32& operator()(usize row, usize col) const { return cols[col][row]; }

    constexpr bool operator==(const Mat4&) const = default;
};

static_assert(sizeof(Mat3) == 36 && sizeof(Mat4) == 64, "unexpected matrix sizes");

// ---- Mat3 ----------------------------------------------------------------------------------------

constexpr Vec3 operator*(const Mat3& m, Vec3 v) {
    return m.cols[0] * v.x + m.cols[1] * v.y + m.cols[2] * v.z;
}

constexpr Mat3 operator*(const Mat3& a, const Mat3& b) {
    return Mat3(a * b.cols[0], a * b.cols[1], a * b.cols[2]);
}

constexpr Mat3 transpose(const Mat3& m) {
    return Mat3(Vec3(m(0, 0), m(0, 1), m(0, 2)), Vec3(m(1, 0), m(1, 1), m(1, 2)),
                Vec3(m(2, 0), m(2, 1), m(2, 2)));
}

constexpr f32 determinant(const Mat3& m) {
    return m(0, 0) * (m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1)) -
           m(0, 1) * (m(1, 0) * m(2, 2) - m(1, 2) * m(2, 0)) +
           m(0, 2) * (m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0));
}

// Returns the identity and sets *ok to false when the matrix is singular (ok may be null).
Mat3 inverse(const Mat3& m, bool* ok = nullptr);

constexpr bool nearlyEqual(const Mat3& a, const Mat3& b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.cols[0], b.cols[0], tolerance) && nearlyEqual(a.cols[1], b.cols[1], tolerance) &&
           nearlyEqual(a.cols[2], b.cols[2], tolerance);
}

// ---- Mat4 ----------------------------------------------------------------------------------------

inline Vec4 operator*(const Mat4& m, Vec4 v) {
#if SPES_MATH_SSE2
    __m128 result = _mm_mul_ps(_mm_load_ps(&m.cols[0].x), _mm_set1_ps(v.x));
    result = _mm_add_ps(result, _mm_mul_ps(_mm_load_ps(&m.cols[1].x), _mm_set1_ps(v.y)));
    result = _mm_add_ps(result, _mm_mul_ps(_mm_load_ps(&m.cols[2].x), _mm_set1_ps(v.z)));
    result = _mm_add_ps(result, _mm_mul_ps(_mm_load_ps(&m.cols[3].x), _mm_set1_ps(v.w)));
    Vec4 out;
    _mm_store_ps(&out.x, result);
    return out;
#else
    return m.cols[0] * v.x + m.cols[1] * v.y + m.cols[2] * v.z + m.cols[3] * v.w;
#endif
}

inline Mat4 operator*(const Mat4& a, const Mat4& b) {
    return Mat4(a * b.cols[0], a * b.cols[1], a * b.cols[2], a * b.cols[3]);
}

constexpr Mat4 transpose(const Mat4& m) {
    return Mat4(Vec4(m(0, 0), m(0, 1), m(0, 2), m(0, 3)), Vec4(m(1, 0), m(1, 1), m(1, 2), m(1, 3)),
                Vec4(m(2, 0), m(2, 1), m(2, 2), m(2, 3)), Vec4(m(3, 0), m(3, 1), m(3, 2), m(3, 3)));
}

// General 4x4 inverse. Returns the identity and sets *ok to false when singular (ok may be null).
Mat4 inverse(const Mat4& m, bool* ok = nullptr);

constexpr bool nearlyEqual(const Mat4& a, const Mat4& b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.cols[0], b.cols[0], tolerance) && nearlyEqual(a.cols[1], b.cols[1], tolerance) &&
           nearlyEqual(a.cols[2], b.cols[2], tolerance) && nearlyEqual(a.cols[3], b.cols[3], tolerance);
}

constexpr Mat4 translation(Vec3 t) {
    return Mat4(Vec4(1.0f, 0.0f, 0.0f, 0.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), Vec4(0.0f, 0.0f, 1.0f, 0.0f),
                Vec4(t, 1.0f));
}

constexpr Mat4 scaling(Vec3 s) {
    return Mat4(Vec4(s.x, 0.0f, 0.0f, 0.0f), Vec4(0.0f, s.y, 0.0f, 0.0f), Vec4(0.0f, 0.0f, s.z, 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

// Transforms a point (w = 1, no perspective divide) or a direction (w = 0).
inline Vec3 transformPoint(const Mat4& m, Vec3 p) {
    return (m * Vec4(p, 1.0f)).xyz();
}
inline Vec3 transformDirection(const Mat4& m, Vec3 d) {
    return (m * Vec4(d, 0.0f)).xyz();
}

// View matrix for a right-handed camera at `eye` looking at `target`.
Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up);

// Perspective projection with a reversed depth range and an infinite far plane.
// Vulkan clip space: depth 1 at the near plane, approaching 0 at infinity; +Y in clip space points down.
// `verticalFov` is in radians.
Mat4 perspectiveReverseZ(f32 verticalFov, f32 aspectRatio, f32 nearPlane);

}  // namespace spes
