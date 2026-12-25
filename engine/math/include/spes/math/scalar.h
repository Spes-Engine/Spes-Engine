#pragma once

#include <bit>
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

// Decodes an IEEE 754 binary16 half to binary32. Used by GPU tests to read back RGBA16F/RG16F textures
// without bit-casting through host float endianness assumptions.
constexpr f32 halfToFloat(u16 bits) {
    const u32 sign = static_cast<u32>(bits & 0x8000u) << 16;
    const u32 exponent = (bits >> 10) & 0x1fu;
    const u32 mantissa = bits & 0x03ffu;
    if (exponent == 0) {
        if (mantissa == 0) {
            return sign == 0 ? 0.0f : -0.0f;
        }
        // Subnormal: (mantissa / 1024) * 2^-14 == mantissa * 2^-24.
        f32 value = static_cast<f32>(mantissa) * (1.0f / 16777216.0f);
        return sign == 0 ? value : -value;
    }
    if (exponent == 31) {
        // Inf / NaN: keep the payload bits.
        return std::bit_cast<f32>(sign | 0x7f800000u | (static_cast<u32>(mantissa) << 13));
    }
    return std::bit_cast<f32>(sign | ((exponent + 112u) << 23) | (mantissa << 13));
}

}  // namespace spes
