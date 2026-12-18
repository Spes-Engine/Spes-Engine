#include <doctest.h>

#include "spes/math/mat.h"
#include "spes/math/scalar.h"

using namespace spes;

namespace {

// Deterministic pseudo-random values in [-2, 2] so failures are reproducible.
struct Lcg {
    u32 state = 12345u;
    f32 next() {
        state = state * 1664525u + 1013904223u;
        return static_cast<f32>(state >> 8) / static_cast<f32>(1u << 24) * 4.0f - 2.0f;
    }
};

Mat4 randomMat4(Lcg& rng) {
    Mat4 m;
    for (usize row = 0; row < 4; ++row) {
        for (usize col = 0; col < 4; ++col) {
            m(row, col) = rng.next();
        }
    }
    return m;
}

// Straightforward reference implementation, independent of the SIMD code path.
Mat4 referenceMultiply(const Mat4& a, const Mat4& b) {
    Mat4 result;
    for (usize row = 0; row < 4; ++row) {
        for (usize col = 0; col < 4; ++col) {
            f32 sum = 0.0f;
            for (usize k = 0; k < 4; ++k) {
                sum += a(row, k) * b(k, col);
            }
            result(row, col) = sum;
        }
    }
    return result;
}

}  // namespace

TEST_CASE("default matrices are the identity") {
    const Mat4 m;
    for (usize row = 0; row < 4; ++row) {
        for (usize col = 0; col < 4; ++col) {
            CHECK(m(row, col) == (row == col ? 1.0f : 0.0f));
        }
    }
    CHECK(Mat3() * Vec3(1.0f, 2.0f, 3.0f) == Vec3(1.0f, 2.0f, 3.0f));
}

TEST_CASE("storage is column-major") {
    Mat4 m;
    m(1, 3) = 7.0f;  // row 1, column 3
    CHECK(m.cols[3].y == 7.0f);
}

TEST_CASE("Mat4 multiplication matches the reference implementation") {
    Lcg rng;
    for (int i = 0; i < 100; ++i) {
        const Mat4 a = randomMat4(rng);
        const Mat4 b = randomMat4(rng);
        CHECK(nearlyEqual(a * b, referenceMultiply(a, b), 1e-4f));
    }
}

TEST_CASE("Mat4 times the identity leaves values unchanged") {
    Lcg rng;
    const Mat4 a = randomMat4(rng);
    CHECK(nearlyEqual(a * Mat4(), a));
    CHECK(nearlyEqual(Mat4() * a, a));
}

TEST_CASE("translation moves points but not directions") {
    const Mat4 t = translation(Vec3(1.0f, 2.0f, 3.0f));
    CHECK(transformPoint(t, Vec3(1.0f, 1.0f, 1.0f)) == Vec3(2.0f, 3.0f, 4.0f));
    CHECK(transformDirection(t, Vec3(1.0f, 0.0f, 0.0f)) == Vec3(1.0f, 0.0f, 0.0f));
}

TEST_CASE("scaling and composition order") {
    const Mat4 s = scaling(Vec3(2.0f, 3.0f, 4.0f));
    CHECK(transformPoint(s, Vec3(1.0f, 1.0f, 1.0f)) == Vec3(2.0f, 3.0f, 4.0f));

    // translation * scale applies the scale first, then the translation.
    const Mat4 combined = translation(Vec3(10.0f, 0.0f, 0.0f)) * s;
    CHECK(transformPoint(combined, Vec3(1.0f, 1.0f, 1.0f)) == Vec3(12.0f, 3.0f, 4.0f));
}

TEST_CASE("transpose swaps rows and columns and is its own inverse") {
    Lcg rng;
    const Mat4 a = randomMat4(rng);
    const Mat4 t = transpose(a);
    CHECK(t(0, 3) == a(3, 0));
    CHECK(t(2, 1) == a(1, 2));
    CHECK(transpose(t) == a);
}

TEST_CASE("Mat4 inverse times the matrix is the identity") {
    Lcg rng;
    int checked = 0;
    for (int i = 0; i < 100; ++i) {
        const Mat4 a = randomMat4(rng);
        bool ok = false;
        const Mat4 inv = inverse(a, &ok);
        if (!ok) {
            continue;
        }
        ++checked;
        CHECK(nearlyEqual(a * inv, Mat4(), 2e-3f));
        CHECK(nearlyEqual(inv * a, Mat4(), 2e-3f));
    }
    CHECK(checked > 90);
}

TEST_CASE("inverting a singular matrix reports failure and returns the identity") {
    Mat4 singular;
    singular.cols[1] = singular.cols[0];  // two equal columns
    bool ok = true;
    CHECK(inverse(singular, &ok) == Mat4());
    CHECK_FALSE(ok);

    Mat3 singular3;
    singular3.cols[2] = Vec3(0.0f);
    ok = true;
    CHECK(inverse(singular3, &ok) == Mat3());
    CHECK_FALSE(ok);
}

TEST_CASE("Mat3 determinant, transpose and inverse") {
    const Mat3 m(Vec3(2.0f, 0.0f, 0.0f), Vec3(1.0f, 3.0f, 0.0f), Vec3(4.0f, 5.0f, 6.0f));
    CHECK(nearlyEqual(determinant(m), 36.0f));
    CHECK(transpose(m)(0, 1) == m(1, 0));

    bool ok = false;
    const Mat3 inv = inverse(m, &ok);
    CHECK(ok);
    CHECK(nearlyEqual(m * inv, Mat3(), 1e-4f));
}

TEST_CASE("lookAt maps the eye to the origin and the target onto -Z") {
    const Vec3 eye(3.0f, 2.0f, 5.0f);
    const Vec3 target(1.0f, 0.0f, -2.0f);
    const Mat4 view = lookAt(eye, target, Vec3(0.0f, 1.0f, 0.0f));

    CHECK(nearlyEqual(transformPoint(view, eye), Vec3(0.0f), 1e-5f));

    const Vec3 targetInView = transformPoint(view, target);
    CHECK(nearlyEqual(targetInView.x, 0.0f, 1e-5f));
    CHECK(nearlyEqual(targetInView.y, 0.0f, 1e-5f));
    CHECK(targetInView.z < 0.0f);
    CHECK(nearlyEqual(-targetInView.z, distance(eye, target), 1e-5f));
}

TEST_CASE("lookAt from the origin along -Z is the identity") {
    const Mat4 view = lookAt(Vec3(0.0f), Vec3(0.0f, 0.0f, -1.0f), Vec3(0.0f, 1.0f, 0.0f));
    CHECK(nearlyEqual(view, Mat4()));
}

TEST_CASE("reverse-Z projection maps near to depth 1 and far away to depth 0") {
    const f32 nearPlane = 0.1f;
    const Mat4 projection = perspectiveReverseZ(radians(60.0f), 16.0f / 9.0f, nearPlane);

    const auto depthAt = [&](f32 distanceInFront) {
        const Vec4 clip = projection * Vec4(0.0f, 0.0f, -distanceInFront, 1.0f);
        return clip.z / clip.w;
    };
    CHECK(nearlyEqual(depthAt(nearPlane), 1.0f));
    CHECK(depthAt(10.0f) < depthAt(1.0f));
    CHECK(depthAt(1.0e6f) < 1.0e-6f);
    CHECK(depthAt(1.0e6f) > 0.0f);
}

TEST_CASE("projection uses Vulkan clip space: +Y up in view space is negative in clip space") {
    const Mat4 projection = perspectiveReverseZ(radians(90.0f), 1.0f, 0.1f);
    const Vec4 clip = projection * Vec4(0.0f, 1.0f, -1.0f, 1.0f);
    CHECK(clip.y / clip.w < 0.0f);
    // With a 90 degree field of view, a point at y = z is exactly at the edge of the screen.
    CHECK(nearlyEqual(clip.y / clip.w, -1.0f));
}
