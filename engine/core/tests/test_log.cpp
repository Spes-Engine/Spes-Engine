#include <doctest.h>

#include <cstring>
#include <string>
#include <vector>

#include "spes/core/log.h"

namespace {

struct Captured {
    spes::LogLevel level;
    std::string category;
    std::string message;
};

void capturingSink(spes::LogLevel level, const char* category, const char* message, void* userData) {
    static_cast<std::vector<Captured>*>(userData)->push_back({level, category, message});
}

// Installs a capturing sink and a level for the duration of a test, then restores defaults.
struct LogGuard {
    explicit LogGuard(spes::LogLevel level) : savedLevel(spes::getLogLevel()) {
        spes::setLogSink(capturingSink, &captured);
        spes::setLogLevel(level);
    }
    ~LogGuard() {
        spes::setLogSink(nullptr, nullptr);
        spes::setLogLevel(savedLevel);
    }
    std::vector<Captured> captured;
    spes::LogLevel savedLevel;
};

}  // namespace

TEST_CASE("messages are formatted and delivered to the sink") {
    LogGuard guard(spes::LogLevel::Trace);
    SPES_LOG_INFO("test", "value=%d name=%s", 42, "spes");
    REQUIRE(guard.captured.size() == 1);
    CHECK(guard.captured[0].level == spes::LogLevel::Info);
    CHECK(guard.captured[0].category == "test");
    CHECK(guard.captured[0].message == "value=42 name=spes");
}

TEST_CASE("messages below the minimum level are dropped") {
    LogGuard guard(spes::LogLevel::Warn);
    SPES_LOG_TRACE("test", "trace");
    SPES_LOG_DEBUG("test", "debug");
    SPES_LOG_INFO("test", "info");
    SPES_LOG_WARN("test", "warn");
    SPES_LOG_ERROR("test", "error");
    REQUIRE(guard.captured.size() == 2);
    CHECK(guard.captured[0].message == "warn");
    CHECK(guard.captured[1].message == "error");
}

TEST_CASE("overlong messages are truncated, not overflowed") {
    LogGuard guard(spes::LogLevel::Trace);
    const std::string longText(5000, 'x');
    SPES_LOG_INFO("test", "%s", longText.c_str());
    REQUIRE(guard.captured.size() == 1);
    CHECK(guard.captured[0].message.size() > 0);
    CHECK(guard.captured[0].message.size() < longText.size());
}

TEST_CASE("level names and level getter/setter") {
    CHECK(std::strcmp(spes::logLevelName(spes::LogLevel::Trace), "TRACE") == 0);
    CHECK(std::strcmp(spes::logLevelName(spes::LogLevel::Error), "ERROR") == 0);

    const spes::LogLevel saved = spes::getLogLevel();
    spes::setLogLevel(spes::LogLevel::Error);
    CHECK(spes::getLogLevel() == spes::LogLevel::Error);
    spes::setLogLevel(saved);
}
