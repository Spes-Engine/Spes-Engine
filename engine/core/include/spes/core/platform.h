#pragma once

// Compiler detection.
#if defined(__clang__)
#define SPES_COMPILER_CLANG 1
#elif defined(__GNUC__)
#define SPES_COMPILER_GCC 1
#elif defined(_MSC_VER)
#define SPES_COMPILER_MSVC 1
#else
#error "Unsupported compiler"
#endif

// Platform detection. Android must be checked before Linux.
#if defined(_WIN32)
#define SPES_PLATFORM_WINDOWS 1
#elif defined(__ANDROID__)
#define SPES_PLATFORM_ANDROID 1
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#define SPES_PLATFORM_IOS 1
#else
#define SPES_PLATFORM_MACOS 1
#endif
#elif defined(__linux__)
#define SPES_PLATFORM_LINUX 1
#else
#error "Unsupported platform"
#endif

// Compiler-specific helpers.
#if defined(SPES_COMPILER_MSVC)
#define SPES_FORCE_INLINE __forceinline
#define SPES_NOINLINE __declspec(noinline)
#define SPES_DEBUG_BREAK() __debugbreak()
#define SPES_ASSUME_UNREACHABLE() __assume(0)
#define SPES_PRINTF_FORMAT(formatIndex, firstArgIndex)
#else
#define SPES_FORCE_INLINE inline __attribute__((always_inline))
#define SPES_NOINLINE __attribute__((noinline))
#define SPES_DEBUG_BREAK() __builtin_trap()
#define SPES_ASSUME_UNREACHABLE() __builtin_unreachable()
#define SPES_PRINTF_FORMAT(formatIndex, firstArgIndex)                                                       \
    __attribute__((format(printf, formatIndex, firstArgIndex)))
#endif
