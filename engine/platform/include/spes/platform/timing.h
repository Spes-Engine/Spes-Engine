#pragma once

#include "spes/core/types.h"

namespace spes {

// Monotonic clock readings. These never go backwards and are unaffected by system clock
// adjustments, so they are the right source for frame timing and profiling durations.
//
// The timing functions work without initializePlatform(): SDL3 timers need no initialization.
u64 nowMonotonicNanoseconds();
f64 nowMonotonicSeconds();

// Blocks the calling thread for approximately the given duration. sleepMilliseconds(0) is a no-op.
void sleepMilliseconds(u32 milliseconds);

// Measures the time from construction to destruction and logs it at Trace level (filtered out
// unless the log level is set to Trace in spes/core/log.h).
class ScopedTimer {
public:
    explicit ScopedTimer(const char* name);
    ~ScopedTimer();

    ScopedTimer(const ScopedTimer&) = delete;
    ScopedTimer& operator=(const ScopedTimer&) = delete;

    f64 elapsedSeconds() const;
    f64 elapsedMilliseconds() const;

private:
    const char* m_name;
    u64 m_startNanoseconds;
};

// Tracks frame times. Call tick() once per frame; it returns the seconds since the previous
// tick (0 on the first call). fps() is an exponentially smoothed average.
class FrameTimer {
public:
    f64 tick();

    f64 deltaSeconds() const { return m_deltaSeconds; }
    f64 fps() const { return m_fps; }
    f64 elapsedSeconds() const;

private:
    u64 m_lastNanoseconds = 0;
    u64 m_startNanoseconds = 0;
    f64 m_deltaSeconds = 0.0;
    f64 m_fps = 0.0;
    bool m_started = false;
};

}  // namespace spes
