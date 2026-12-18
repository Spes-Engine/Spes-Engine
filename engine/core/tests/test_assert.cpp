#include <doctest.h>

#include <cstring>

#include "spes/core/assert.h"

namespace {

int g_failureCount = 0;
int g_lastLine = 0;
const char* g_lastExpression = nullptr;
const char* g_lastMessage = nullptr;

void recordingHandler(const spes::AssertInfo& info) {
    ++g_failureCount;
    g_lastLine = info.line;
    g_lastExpression = info.expression;
    g_lastMessage = info.message;
}

struct HandlerGuard {
    HandlerGuard() {
        g_failureCount = 0;
        previous = spes::setAssertHandler(recordingHandler);
    }
    ~HandlerGuard() { spes::setAssertHandler(previous); }
    spes::AssertHandler previous;
};

}  // namespace

#if defined(SPES_ENABLE_ASSERTS) && SPES_ENABLE_ASSERTS

TEST_CASE("a passing assertion does not call the handler") {
    HandlerGuard guard;
    SPES_ASSERT(1 + 1 == 2, "math works");
    CHECK(g_failureCount == 0);
}

TEST_CASE("a failing assertion reports expression, message and location") {
    HandlerGuard guard;
    SPES_ASSERT(1 + 1 == 3, "math is broken");
    CHECK(g_failureCount == 1);
    CHECK(std::strcmp(g_lastExpression, "1 + 1 == 3") == 0);
    CHECK(std::strcmp(g_lastMessage, "math is broken") == 0);
    CHECK(g_lastLine > 0);
}

#else

TEST_CASE("assertions do not evaluate their condition when disabled") {
    HandlerGuard guard;
    int evaluations = 0;
    SPES_ASSERT(++evaluations > 100, "never evaluated");
    CHECK(evaluations == 0);
    CHECK(g_failureCount == 0);
}

#endif

TEST_CASE("setAssertHandler returns the previous handler and nullptr restores the default") {
    const spes::AssertHandler original = spes::setAssertHandler(recordingHandler);
    CHECK(spes::setAssertHandler(nullptr) == recordingHandler);
    CHECK(spes::setAssertHandler(original) != nullptr);
}
