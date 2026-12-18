#include "spes/core/log.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace spes {

namespace {

constexpr usize kMaxMessageLength = 1024;

void defaultLogSink(LogLevel level, const char* category, const char* message, void* /*userData*/) {
    std::fprintf(stderr, "[%s] [%s] %s\n", logLevelName(level), category, message);
}

std::mutex g_sinkMutex;
LogSink g_sink = defaultLogSink;
void* g_sinkUserData = nullptr;
std::atomic<LogLevel> g_minimumLevel{LogLevel::Info};

}  // namespace

const char* logLevelName(LogLevel level) {
    switch (level) {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    }
    return "UNKNOWN";
}

void setLogSink(LogSink sink, void* userData) {
    const std::lock_guard<std::mutex> lock(g_sinkMutex);
    g_sink = sink != nullptr ? sink : defaultLogSink;
    g_sinkUserData = sink != nullptr ? userData : nullptr;
}

void setLogLevel(LogLevel minimumLevel) {
    g_minimumLevel.store(minimumLevel);
}

LogLevel getLogLevel() {
    return g_minimumLevel.load();
}

void logMessage(LogLevel level, const char* category, const char* format, ...) {
    if (level < g_minimumLevel.load()) {
        return;
    }

    char buffer[kMaxMessageLength];
    va_list args;
    va_start(args, format);
    // vsnprintf truncates and always null-terminates when the buffer size is non-zero.
    const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (written < 0) {
        buffer[0] = '\0';
    }

    const std::lock_guard<std::mutex> lock(g_sinkMutex);
    g_sink(level, category, buffer, g_sinkUserData);
}

}  // namespace spes
