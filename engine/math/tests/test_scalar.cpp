#include <doctest.h>

#include "spes/math/scalar.h"

using namespace spes;

TEST_CASE("degrees and radians convert in both directions") {
    CHECK(nearlyEqual(radians(180.0f), kPi));
    CHECK(nearlyEqual(radians(90.0f), kHalfPi));
    CHECK(nearlyEqual(degrees(kPi), 180.0f));
    CHECK(nearlyEqual(degrees(radians(37.5f)), 37.5f));
}

TEST_CASE("clamp and lerp") {
    CHECK(clamp(5, 0, 3) == 3);
    CHECK(clamp(-1, 0, 3) == 0);
    CHECK(clamp(2, 0, 3) == 2);
    CHECK(lerp(10.0f, 20.0f, 0.0f) == 10.0f);
    CHECK(lerp(10.0f, 20.0f, 1.0f) == 20.0f);
    CHECK(lerp(10.0f, 20.0f, 0.25f) == 12.5f);
}

TEST_CASE("nearlyEqual works near zero and for large values") {
    CHECK(nearlyEqual(0.0f, 1e-7f));
    CHECK_FALSE(nearlyEqual(0.0f, 1e-3f));
    CHECK(nearlyEqual(1.0e6f, 1.0e6f + 1.0f));
    CHECK_FALSE(nearlyEqual(1.0e6f, 1.1e6f));
}

TEST_CASE("scalar helpers are usable in constant expressions") {
    static_assert(absolute(-2.0f) == 2.0f);
    static_assert(clamp(10, 0, 5) == 5);
    static_assert(nearlyEqual(radians(180.0f), kPi));
}

TEST_CASE("halfToFloat decodes normal, subnormal, signed zero and infinity values") {
    CHECK(halfToFloat(0x0000u) == 0.0f);
    CHECK(halfToFloat(0x8000u) == 0.0f);
    CHECK(halfToFloat(0x3c00u) == 1.0f);
    CHECK(halfToFloat(0xbc00u) == -1.0f);
    CHECK(halfToFloat(0x4000u) == 2.0f);
    CHECK(halfToFloat(0x3555u) == doctest::Approx(0.33325195f));
    CHECK(halfToFloat(0x0001u) == doctest::Approx(5.96046448e-8f));
    CHECK(halfToFloat(0x7c00u) > 1.0e30f);
    CHECK(halfToFloat(0xfc00u) < -1.0e30f);
}
