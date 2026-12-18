#pragma once

#include <cmath>

#include "spes/core/assert.h"
#include "spes/core/types.h"
#include "spes/math/scalar.h"

namespace spes {

struct Vec2 {
    f32 x = 0.0f;
    f32 y = 0.0f;

    constexpr Vec2() = default;
    constexpr explicit Vec2(f32 scalar) : x(scalar), y(scalar) {}
    constexpr Vec2(f32 px, f32 py) : x(px), y(py) {}

    constexpr f32& operator[](usize i) {
        SPES_ASSERT(i < 2, "Vec2 index out of range");
        return i == 0 ? x : y;
    }
    constexpr const f32& operator[](usize i) const {
        SPES_ASSERT(i < 2, "Vec2 index out of range");
        return i == 0 ? x : y;
    }

    constexpr bool operator==(const Vec2&) const = default;
};

struct Vec3 {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;

    constexpr Vec3() = default;
    constexpr explicit Vec3(f32 scalar) : x(scalar), y(scalar), z(scalar) {}
    constexpr Vec3(f32 px, f32 py, f32 pz) : x(px), y(py), z(pz) {}

    constexpr f32& operator[](usize i) {
        SPES_ASSERT(i < 3, "Vec3 index out of range");
        return i == 0 ? x : (i == 1 ? y : z);
    }
    constexpr const f32& operator[](usize i) const {
        SPES_ASSERT(i < 3, "Vec3 index out of range");
        return i == 0 ? x : (i == 1 ? y : z);
    }

    constexpr bool operator==(const Vec3&) const = default;
};

struct alignas(16) Vec4 {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 0.0f;

    constexpr Vec4() = default;
    constexpr explicit Vec4(f32 scalar) : x(scalar), y(scalar), z(scalar), w(scalar) {}
    constexpr Vec4(f32 px, f32 py, f32 pz, f32 pw) : x(px), y(py), z(pz), w(pw) {}
    constexpr Vec4(const Vec3& xyz, f32 pw) : x(xyz.x), y(xyz.y), z(xyz.z), w(pw) {}

    constexpr f32& operator[](usize i) {
        SPES_ASSERT(i < 4, "Vec4 index out of range");
        return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
    }
    constexpr const f32& operator[](usize i) const {
        SPES_ASSERT(i < 4, "Vec4 index out of range");
        return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
    }

    constexpr Vec3 xyz() const { return Vec3(x, y, z); }

    constexpr bool operator==(const Vec4&) const = default;
};

// ---- Vec2 ----------------------------------------------------------------------------------------

constexpr Vec2 operator-(Vec2 v) {
    return Vec2(-v.x, -v.y);
}
constexpr Vec2 operator+(Vec2 a, Vec2 b) {
    return Vec2(a.x + b.x, a.y + b.y);
}
constexpr Vec2 operator-(Vec2 a, Vec2 b) {
    return Vec2(a.x - b.x, a.y - b.y);
}
constexpr Vec2 operator*(Vec2 v, f32 s) {
    return Vec2(v.x * s, v.y * s);
}
constexpr Vec2 operator*(f32 s, Vec2 v) {
    return v * s;
}
constexpr Vec2 operator/(Vec2 v, f32 s) {
    return Vec2(v.x / s, v.y / s);
}
constexpr Vec2& operator+=(Vec2& a, Vec2 b) {
    return a = a + b;
}
constexpr Vec2& operator-=(Vec2& a, Vec2 b) {
    return a = a - b;
}
constexpr Vec2& operator*=(Vec2& v, f32 s) {
    return v = v * s;
}
constexpr Vec2& operator/=(Vec2& v, f32 s) {
    return v = v / s;
}

constexpr f32 dot(Vec2 a, Vec2 b) {
    return a.x * b.x + a.y * b.y;
}
constexpr f32 lengthSquared(Vec2 v) {
    return dot(v, v);
}
inline f32 length(Vec2 v) {
    return std::sqrt(lengthSquared(v));
}
inline Vec2 normalize(Vec2 v) {
    const f32 lengthSq = lengthSquared(v);
    return lengthSq <= kEpsilon * kEpsilon ? Vec2() : v * (1.0f / std::sqrt(lengthSq));
}
constexpr Vec2 lerp(Vec2 a, Vec2 b, f32 t) {
    return a + (b - a) * t;
}
constexpr bool nearlyEqual(Vec2 a, Vec2 b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.x, b.x, tolerance) && nearlyEqual(a.y, b.y, tolerance);
}

// ---- Vec3 ----------------------------------------------------------------------------------------

constexpr Vec3 operator-(Vec3 v) {
    return Vec3(-v.x, -v.y, -v.z);
}
constexpr Vec3 operator+(Vec3 a, Vec3 b) {
    return Vec3(a.x + b.x, a.y + b.y, a.z + b.z);
}
constexpr Vec3 operator-(Vec3 a, Vec3 b) {
    return Vec3(a.x - b.x, a.y - b.y, a.z - b.z);
}
constexpr Vec3 operator*(Vec3 v, f32 s) {
    return Vec3(v.x * s, v.y * s, v.z * s);
}
constexpr Vec3 operator*(f32 s, Vec3 v) {
    return v * s;
}
constexpr Vec3 operator/(Vec3 v, f32 s) {
    return Vec3(v.x / s, v.y / s, v.z / s);
}
constexpr Vec3& operator+=(Vec3& a, Vec3 b) {
    return a = a + b;
}
constexpr Vec3& operator-=(Vec3& a, Vec3 b) {
    return a = a - b;
}
constexpr Vec3& operator*=(Vec3& v, f32 s) {
    return v = v * s;
}
constexpr Vec3& operator/=(Vec3& v, f32 s) {
    return v = v / s;
}

constexpr f32 dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
constexpr Vec3 cross(Vec3 a, Vec3 b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
constexpr f32 lengthSquared(Vec3 v) {
    return dot(v, v);
}
inline f32 length(Vec3 v) {
    return std::sqrt(lengthSquared(v));
}
inline f32 distance(Vec3 a, Vec3 b) {
    return length(a - b);
}
// Returns the zero vector for (near-)zero input instead of producing NaNs.
inline Vec3 normalize(Vec3 v) {
    const f32 lengthSq = lengthSquared(v);
    return lengthSq <= kEpsilon * kEpsilon ? Vec3() : v * (1.0f / std::sqrt(lengthSq));
}
constexpr Vec3 lerp(Vec3 a, Vec3 b, f32 t) {
    return a + (b - a) * t;
}
constexpr Vec3 min(Vec3 a, Vec3 b) {
    return Vec3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z);
}
constexpr Vec3 max(Vec3 a, Vec3 b) {
    return Vec3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z);
}
constexpr bool nearlyEqual(Vec3 a, Vec3 b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.x, b.x, tolerance) && nearlyEqual(a.y, b.y, tolerance) &&
           nearlyEqual(a.z, b.z, tolerance);
}

// ---- Vec4 ----------------------------------------------------------------------------------------

constexpr Vec4 operator-(Vec4 v) {
    return Vec4(-v.x, -v.y, -v.z, -v.w);
}
constexpr Vec4 operator+(Vec4 a, Vec4 b) {
    return Vec4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w);
}
constexpr Vec4 operator-(Vec4 a, Vec4 b) {
    return Vec4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w);
}
constexpr Vec4 operator*(Vec4 v, f32 s) {
    return Vec4(v.x * s, v.y * s, v.z * s, v.w * s);
}
constexpr Vec4 operator*(f32 s, Vec4 v) {
    return v * s;
}
constexpr Vec4 operator/(Vec4 v, f32 s) {
    return Vec4(v.x / s, v.y / s, v.z / s, v.w / s);
}
constexpr Vec4& operator+=(Vec4& a, Vec4 b) {
    return a = a + b;
}
constexpr Vec4& operator-=(Vec4& a, Vec4 b) {
    return a = a - b;
}
constexpr Vec4& operator*=(Vec4& v, f32 s) {
    return v = v * s;
}
constexpr Vec4& operator/=(Vec4& v, f32 s) {
    return v = v / s;
}

constexpr f32 dot(Vec4 a, Vec4 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}
constexpr f32 lengthSquared(Vec4 v) {
    return dot(v, v);
}
inline f32 length(Vec4 v) {
    return std::sqrt(lengthSquared(v));
}
constexpr Vec4 lerp(Vec4 a, Vec4 b, f32 t) {
    return a + (b - a) * t;
}
constexpr bool nearlyEqual(Vec4 a, Vec4 b, f32 tolerance = 1e-5f) {
    return nearlyEqual(a.x, b.x, tolerance) && nearlyEqual(a.y, b.y, tolerance) &&
           nearlyEqual(a.z, b.z, tolerance) && nearlyEqual(a.w, b.w, tolerance);
}

static_assert(sizeof(Vec2) == 8 && sizeof(Vec3) == 12 && sizeof(Vec4) == 16, "unexpected vector sizes");
static_assert(alignof(Vec4) == 16, "Vec4 must be 16-byte aligned");

}  // namespace spes
