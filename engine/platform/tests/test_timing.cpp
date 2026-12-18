#include <doctest.h>

#include "spes/platform/timing.h"

using namespace spes;

TEST_CASE("the monotonic clock never goes backwards") {
    const u64 first = nowMonotonicNanoseconds();
    const u64 second = nowMonotonicNanoseconds();
    CHECK(second >= first);
    CHECK(nowMonotonicSeconds() >= 0.0);
}

TEST_CASE("sleeping advances the monotonic clock") {
    const u64 start = nowMonotonicNanoseconds();
    sleepMilliseconds(30);
    const u64 elapsed = nowMonotonicNanoseconds() - start;
    // Deliberately loose: scheduling delays can only make the sleep longer, never shorter
    // than requested, but timer granularity varies between platforms.
    CHECK(elapsed >= 5'000'000);
    sleepMilliseconds(0);
}

TEST_CASE("ScopedTimer reports a positive elapsed time after work") {
    ScopedTimer timer("test");
    sleepMilliseconds(10);
    CHECK(timer.elapsedSeconds() >= 0.005);
    CHECK(timer.elapsedMilliseconds() >= 5.0);
    CHECK(timer.elapsedMilliseconds() < 10000.0);
}

TEST_CASE("FrameTimer measures deltas and elapsed time") {
    FrameTimer timer;
    CHECK(timer.tick() == 0.0);
    CHECK(timer.elapsedSeconds() >= 0.0);

    sleepMilliseconds(20);
    const f64 delta = timer.tick();
    CHECK(delta >= 0.005);
    CHECK(timer.deltaSeconds() == delta);
    CHECK(timer.fps() > 0.0);
    CHECK(timer.elapsedSeconds() >= delta);
}
