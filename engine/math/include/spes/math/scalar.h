#pragma once

#include <cmath>

#include "spes/core/types.h"

namespace spes {

inline constexpr f32 kPi = 3.14159265358979323846f;
inline constexpr f32 kTwoPi = 2.0f * kPi;
inline constexpr f32 kHalfPi = 0.5f * kPi;
inline constexpr f32 kEpsilon = 1e-6f;

constexpr f32 radians(f32 degreesValue) {
    return degreesValue * (kPi / 180.0f);
}

constexpr f32 degrees(f32 radiansValue) {
    return radiansValue * (180.0f / kPi);
}

template <typename T> constexpr T clamp(T value, T low, T high) {
    return value < low ? low : (value > high ? high : value);
}

constexpr f32 lerp(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

constexpr f32 absolute(f32 value) {
    return value < 0.0f ? -value : value;
}

// Relative comparison with an absolute floor, so it behaves for values near zero and for large ones.
constexpr bool nearlyEqual(f32 a, f32 b, f32 tolerance = 1e-5f) {
    const f32 difference = absolute(a - b);
    const f32 scale = absolute(a) > absolute(b) ? absolute(a) : absolute(b);
    return difference <= tolerance * (scale > 1.0f ? scale : 1.0f);
}

}  // namespace spes
