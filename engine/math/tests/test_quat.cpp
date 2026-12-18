#include <doctest.h>

#include "spes/math/quat.h"

using namespace spes;

TEST_CASE("the identity quaternion does not rotate") {
    const Quat q;
    CHECK(rotate(q, Vec3(1.0f, 2.0f, 3.0f)) == Vec3(1.0f, 2.0f, 3.0f));
    CHECK(nearlyEqual(toMat3(q), Mat3()));
}

TEST_CASE("rotating about Z by 90 degrees takes X to Y (right-handed)") {
    const Quat q = quatFromAxisAngle(Vec3(0.0f, 0.0f, 1.0f), radians(90.0f));
    CHECK(nearlyEqual(rotate(q, Vec3(1.0f, 0.0f, 0.0f)), Vec3(0.0f, 1.0f, 0.0f)));
    CHECK(nearlyEqual(rotate(q, Vec3(0.0f, 1.0f, 0.0f)), Vec3(-1.0f, 0.0f, 0.0f)));
    CHECK(nearlyEqual(rotate(q, Vec3(0.0f, 0.0f, 1.0f)), Vec3(0.0f, 0.0f, 1.0f)));
}

TEST_CASE("axis-angle ignores the axis length") {
    const Quat a = quatFromAxisAngle(Vec3(0.0f, 5.0f, 0.0f), radians(30.0f));
    const Quat b = quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), radians(30.0f));
    CHECK(nearlyEqual(a, b));
    CHECK(nearlyEqual(dot(a, a), 1.0f));
}

TEST_CASE("multiplication composes rotations, rightmost first") {
    const Quat aboutZ = quatFromAxisAngle(Vec3(0.0f, 0.0f, 1.0f), radians(90.0f));
    const Quat aboutX = quatFromAxisAngle(Vec3(1.0f, 0.0f, 0.0f), radians(90.0f));
    const Vec3 v(1.0f, 0.0f, 0.0f);

    // (aboutX * aboutZ) rotates about Z first (X -> Y), then about X (Y -> Z).
    CHECK(nearlyEqual(rotate(aboutX * aboutZ, v), Vec3(0.0f, 0.0f, 1.0f)));
    CHECK(nearlyEqual(rotate(aboutX * aboutZ, v), rotate(aboutX, rotate(aboutZ, v))));
}

TEST_CASE("conjugate undoes a unit rotation") {
    const Quat q = quatFromAxisAngle(Vec3(1.0f, 2.0f, 3.0f), 1.234f);
    const Vec3 v(0.3f, -1.2f, 2.5f);
    CHECK(nearlyEqual(rotate(conjugate(q), rotate(q, v)), v));
    CHECK(nearlyEqual(q * conjugate(q), Quat()));
}

TEST_CASE("matrix conversion agrees with quaternion rotation") {
    const Quat q = quatFromAxisAngle(Vec3(1.0f, -2.0f, 0.5f), 2.1f);
    const Vec3 v(1.5f, -0.5f, 2.0f);
    CHECK(nearlyEqual(toMat3(q) * v, rotate(q, v)));
    CHECK(nearlyEqual(transformDirection(toMat4(q), v), rotate(q, v)));
}

TEST_CASE("rotation matrices are orthonormal with determinant 1") {
    const Quat q = quatFromAxisAngle(Vec3(0.2f, 1.0f, -0.7f), 0.9f);
    const Mat3 r = toMat3(q);
    CHECK(nearlyEqual(determinant(r), 1.0f));
    CHECK(nearlyEqual(r * transpose(r), Mat3(), 1e-5f));
}

TEST_CASE("slerp hits its endpoints and the midpoint") {
    const Quat a;
    const Quat b = quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), radians(90.0f));
    CHECK(nearlyEqual(slerp(a, b, 0.0f), a));
    CHECK(nearlyEqual(slerp(a, b, 1.0f), b));

    const Quat halfway = slerp(a, b, 0.5f);
    CHECK(nearlyEqual(halfway, quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), radians(45.0f))));
    CHECK(nearlyEqual(dot(halfway, halfway), 1.0f));
}

TEST_CASE("slerp takes the shortest arc and handles nearly equal inputs") {
    const Quat a;
    const Quat b = quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), radians(90.0f));
    // -b is the same rotation as b, so the result must not change.
    CHECK(nearlyEqual(slerp(a, -b, 0.5f), slerp(a, b, 0.5f)));

    const Quat close = quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), 1e-4f);
    const Quat result = slerp(a, close, 0.5f);
    CHECK(nearlyEqual(dot(result, result), 1.0f));
}

TEST_CASE("composeTRS applies scale, then rotation, then translation") {
    const Vec3 t(10.0f, 0.0f, 0.0f);
    const Quat r = quatFromAxisAngle(Vec3(0.0f, 0.0f, 1.0f), radians(90.0f));
    const Vec3 s(2.0f, 2.0f, 2.0f);

    const Mat4 trs = composeTRS(t, r, s);
    CHECK(nearlyEqual(trs, translation(t) * toMat4(r) * scaling(s)));
    // (1,0,0) -> scaled to (2,0,0) -> rotated to (0,2,0) -> translated to (10,2,0)
    CHECK(nearlyEqual(transformPoint(trs, Vec3(1.0f, 0.0f, 0.0f)), Vec3(10.0f, 2.0f, 0.0f)));
}
