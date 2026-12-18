#include <doctest.h>

#include <type_traits>

#include "spes/math/vec.h"

using namespace spes;

TEST_CASE("vectors zero-initialize and index correctly") {
    const Vec3 zero;
    CHECK(zero == Vec3(0.0f, 0.0f, 0.0f));

    Vec4 v(1.0f, 2.0f, 3.0f, 4.0f);
    CHECK(v[0] == 1.0f);
    CHECK(v[3] == 4.0f);
    v[2] = 9.0f;
    CHECK(v.z == 9.0f);
    CHECK(Vec4(Vec3(1.0f, 2.0f, 3.0f), 5.0f) == Vec4(1.0f, 2.0f, 3.0f, 5.0f));
}

TEST_CASE("arithmetic operators") {
    const Vec3 a(1.0f, 2.0f, 3.0f);
    const Vec3 b(4.0f, 5.0f, 6.0f);
    CHECK(a + b == Vec3(5.0f, 7.0f, 9.0f));
    CHECK(b - a == Vec3(3.0f, 3.0f, 3.0f));
    CHECK(a * 2.0f == Vec3(2.0f, 4.0f, 6.0f));
    CHECK(2.0f * a == Vec3(2.0f, 4.0f, 6.0f));
    CHECK(b / 2.0f == Vec3(2.0f, 2.5f, 3.0f));
    CHECK(-a == Vec3(-1.0f, -2.0f, -3.0f));

    Vec2 c(1.0f, 1.0f);
    c += Vec2(2.0f, 3.0f);
    c *= 2.0f;
    CHECK(c == Vec2(6.0f, 8.0f));
}

TEST_CASE("dot, cross and the right-handed basis") {
    const Vec3 x(1.0f, 0.0f, 0.0f);
    const Vec3 y(0.0f, 1.0f, 0.0f);
    const Vec3 z(0.0f, 0.0f, 1.0f);
    CHECK(dot(x, y) == 0.0f);
    CHECK(dot(Vec3(1.0f, 2.0f, 3.0f), Vec3(4.0f, 5.0f, 6.0f)) == 32.0f);
    CHECK(cross(x, y) == z);
    CHECK(cross(y, z) == x);
    CHECK(cross(z, x) == y);
    CHECK(cross(y, x) == -z);
}

TEST_CASE("length, normalize and distance") {
    CHECK(nearlyEqual(length(Vec3(3.0f, 4.0f, 0.0f)), 5.0f));
    CHECK(nearlyEqual(length(normalize(Vec3(3.0f, 4.0f, 12.0f))), 1.0f));
    CHECK(nearlyEqual(distance(Vec3(1.0f, 1.0f, 1.0f), Vec3(1.0f, 4.0f, 5.0f)), 5.0f));
    CHECK(nearlyEqual(length(Vec2(3.0f, 4.0f)), 5.0f));
}

TEST_CASE("normalizing a zero vector yields zero, not NaN") {
    CHECK(normalize(Vec3()) == Vec3());
    CHECK(normalize(Vec2()) == Vec2());
}

TEST_CASE("lerp, min and max") {
    CHECK(lerp(Vec3(0.0f), Vec3(10.0f, 20.0f, 30.0f), 0.5f) == Vec3(5.0f, 10.0f, 15.0f));
    CHECK(min(Vec3(1.0f, 5.0f, 3.0f), Vec3(2.0f, 4.0f, 3.0f)) == Vec3(1.0f, 4.0f, 3.0f));
    CHECK(max(Vec3(1.0f, 5.0f, 3.0f), Vec3(2.0f, 4.0f, 3.0f)) == Vec3(2.0f, 5.0f, 3.0f));
}

TEST_CASE("vector types are trivially copyable and have the expected layout") {
    static_assert(std::is_trivially_copyable_v<Vec2>);
    static_assert(std::is_trivially_copyable_v<Vec3>);
    static_assert(std::is_trivially_copyable_v<Vec4>);
    static_assert(std::is_standard_layout_v<Vec3>);
    CHECK(sizeof(Vec3) == 12);
    CHECK(alignof(Vec4) == 16);
}

TEST_CASE("vector math works in constant expressions") {
    constexpr Vec3 result = cross(Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f));
    static_assert(result == Vec3(0.0f, 0.0f, 1.0f));
    CHECK(result.z == 1.0f);
}
