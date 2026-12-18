#include "spes/platform/timing.h"

#include <SDL3/SDL.h>

#include "spes/core/log.h"

namespace spes {

namespace {

constexpr f64 kNanosecondsToSeconds = 1e-9;

}  // namespace

u64 nowMonotonicNanoseconds() {
    // SDL3 timers are always available; no subsystem initialization is needed.
    return static_cast<u64>(SDL_GetTicksNS());
}

f64 nowMonotonicSeconds() {
    return static_cast<f64>(nowMonotonicNanoseconds()) * kNanosecondsToSeconds;
}

void sleepMilliseconds(u32 milliseconds) {
    if (milliseconds == 0) {
        return;
    }
    SDL_Delay(milliseconds);
}

ScopedTimer::ScopedTimer(const char* name) : m_name(name), m_startNanoseconds(nowMonotonicNanoseconds()) {}

ScopedTimer::~ScopedTimer() {
    if (m_name != nullptr) {
        SPES_LOG_TRACE("timing", "%s took %.3f ms", m_name, elapsedMilliseconds());
    }
}

f64 ScopedTimer::elapsedSeconds() const {
    return static_cast<f64>(nowMonotonicNanoseconds() - m_startNanoseconds) * kNanosecondsToSeconds;
}

f64 ScopedTimer::elapsedMilliseconds() const {
    return elapsedSeconds() * 1000.0;
}

f64 FrameTimer::tick() {
    const u64 now = nowMonotonicNanoseconds();
    if (!m_started) {
        m_started = true;
        m_startNanoseconds = now;
        m_lastNanoseconds = now;
        m_deltaSeconds = 0.0;
        return 0.0;
    }

    const f64 delta = static_cast<f64>(now - m_lastNanoseconds) * kNanosecondsToSeconds;
    m_lastNanoseconds = now;
    m_deltaSeconds = delta;

    if (delta > 0.0) {
        const f64 instantFps = 1.0 / delta;
        m_fps = m_fps == 0.0 ? instantFps : m_fps * 0.9 + instantFps * 0.1;
    }
    return delta;
}

f64 FrameTimer::elapsedSeconds() const {
    if (!m_started) {
        return 0.0;
    }
    return static_cast<f64>(nowMonotonicNanoseconds() - m_startNanoseconds) * kNanosecondsToSeconds;
}

}  // namespace spes
