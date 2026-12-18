#pragma once

#include "spes/core/platform.h"

namespace spes {

struct AssertInfo {
    const char* expression;
    const char* message;
    const char* file;
    int line;
};

// Called when an assertion fails. The default handler prints the failure to stderr and aborts.
// A custom handler may return, in which case execution continues after the failed assertion
// (useful in tests). Handlers must be thread-safe.
using AssertHandler = void (*)(const AssertInfo& info);

// Installs a handler and returns the previous one. Passing nullptr restores the default.
AssertHandler setAssertHandler(AssertHandler handler);

// Used by the macros below. Not meant to be called directly.
void reportAssertFailure(const AssertInfo& info);

}  // namespace spes

// SPES_ASSERT(condition, "message")
// Checked only when SPES_ENABLE_ASSERTS is defined (Debug builds by default). When disabled, the
// condition is not evaluated, so it must not have side effects.
#if defined(SPES_ENABLE_ASSERTS) && SPES_ENABLE_ASSERTS
#define SPES_ASSERT(condition, message)                                                                      \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            ::spes::reportAssertFailure(::spes::AssertInfo{#condition, message, __FILE__, __LINE__});        \
        }                                                                                                    \
    } while (false)
#else
#define SPES_ASSERT(condition, message)                                                                      \
    do {                                                                                                     \
        (void)sizeof(condition);                                                                             \
    } while (false)
#endif

// Marks code that must never run. Asserts when assertions are on, otherwise lets the compiler
// assume the path is unreachable.
#define SPES_UNREACHABLE(message)                                                                            \
    do {                                                                                                     \
        SPES_ASSERT(false, message);                                                                         \
        SPES_ASSUME_UNREACHABLE();                                                                           \
    } while (false)
