#pragma once

#include "spes/core/types.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"

namespace spes {

// Rotation quaternion, stored as (x, y, z, w) with w the scalar part. The identity is (0, 0, 0, 1).
struct Quat {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 1.0f;

    constexpr Quat() = default;
    constexpr Quat(f32 px, f32 py, f32 pz, f32 pw) : x(px), y(py), z(pz), w(pw) {}

    constexpr bool operator==(const Quat&) const = default;
};

static_assert(sizeof(Quat) == 16, "unexpected Quat size");

constexpr Quat operator-(Quat q) {
    return Quat(-q.x, -q.y, -q.z, -q.w);
}
constexpr Quat operator+(Quat a, Quat b) {
    return Quat(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w);
}
constexpr Quat operator*(Quat q, f32 s) {
    return Quat(q.x * s, q.y * s, q.z * s, q.w * s);
}

// Hamilton product. (a * b) applies b first, then a.
constexpr Quat operator*(Quat a, Quat b) {
    return Quat(a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}

constexpr f32 dot(Quat a, Quat b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}
constexpr Quat conjugate(Quat q) {
    return Quat(-q.x, -q.y, -q.z, q.w);
}

inline Quat normalize(Quat q) {
    const f32 lengthSq = dot(q, q);
    return lengthSq <= kEpsilon * kEpsilon ? Quat() : q * (1.0f / std::sqrt(lengthSq));
}

// Axis does not need to be normalized. Angle is in radians.
inline Quat quatFromAxisAngle(Vec3 axis, f32 angle) {
    const Vec3 n = normalize(axis);
    const f32 half = angle * 0.5f;
    const f32 s = std::sin(half);
    return Quat(n.x * s, n.y * s, n.z * s, std::cos(half));
}

// Rotates a vector by a unit quaternion.
constexpr Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 qv(q.x, q.y, q.z);
    const Vec3 t = cross(qv, v) * 2.0f;
    return v + t * q.w + cross(qv, t);
}

constexpr bool nearlyEqual(Quat a, Quat b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.x, b.x, tolerance) && nearlyEqual(a.y, b.y, tolerance) &&
           nearlyEqual(a.z, b.z, tolerance) && nearlyEqual(a.w, b.w, tolerance);
}

// Spherical interpolation along the shortest arc. Inputs should be unit quaternions.
Quat slerp(Quat a, Quat b, f32 t);

// Rotation matrices from a unit quaternion.
Mat3 toMat3(Quat q);
Mat4 toMat4(Quat q);

// Builds translation * rotation * scale.
Mat4 composeTRS(Vec3 translationValue, Quat rotation, Vec3 scale);

}  // namespace spes
