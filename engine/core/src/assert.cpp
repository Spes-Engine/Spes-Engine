#include "spes/core/assert.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace spes {

namespace {

void defaultAssertHandler(const AssertInfo& info) {
    std::fprintf(stderr, "Assertion failed: %s\n  message: %s\n  at %s:%d\n", info.expression, info.message,
                 info.file, info.line);
    std::fflush(stderr);
    SPES_DEBUG_BREAK();
    std::abort();
}

std::atomic<AssertHandler> g_assertHandler{defaultAssertHandler};

}  // namespace

AssertHandler setAssertHandler(AssertHandler handler) {
    return g_assertHandler.exchange(handler != nullptr ? handler : defaultAssertHandler);
}

void reportAssertFailure(const AssertInfo& info) {
    g_assertHandler.load()(info);
}

}  // namespace spes
