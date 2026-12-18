#pragma once

// SIMD feature selection for the math library. Define SPES_MATH_FORCE_SCALAR to disable all SIMD
// paths (useful for testing the scalar fallbacks).
#if !defined(SPES_MATH_FORCE_SCALAR) &&                                                                      \
    (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define SPES_MATH_SSE2 1
#include <emmintrin.h>
#else
#define SPES_MATH_SSE2 0
#endif
