#pragma once

#include "spes/core/platform.h"
#include "spes/core/types.h"

namespace spes {

enum class LogLevel : u8 {
    Trace,
    Debug,
    Info,
    Warn,
    Error,
};

const char* logLevelName(LogLevel level);

// Receives every message that passes the level filter. Calls are serialized, so a sink does not
// need its own locking, but it must not log (that would deadlock).
using LogSink = void (*)(LogLevel level, const char* category, const char* message, void* userData);

// Installs a sink. Passing nullptr restores the default sink, which writes to stderr.
void setLogSink(LogSink sink, void* userData);

// Messages below this level are dropped. The default is LogLevel::Info.
void setLogLevel(LogLevel minimumLevel);
LogLevel getLogLevel();

// Formats and emits a message. Messages longer than the internal buffer are truncated.
void logMessage(LogLevel level, const char* category, const char* format, ...) SPES_PRINTF_FORMAT(3, 4);

}  // namespace spes

#define SPES_LOG_TRACE(category, ...) ::spes::logMessage(::spes::LogLevel::Trace, category, __VA_ARGS__)
#define SPES_LOG_DEBUG(category, ...) ::spes::logMessage(::spes::LogLevel::Debug, category, __VA_ARGS__)
#define SPES_LOG_INFO(category, ...) ::spes::logMessage(::spes::LogLevel::Info, category, __VA_ARGS__)
#define SPES_LOG_WARN(category, ...) ::spes::logMessage(::spes::LogLevel::Warn, category, __VA_ARGS__)
#define SPES_LOG_ERROR(category, ...) ::spes::logMessage(::spes::LogLevel::Error, category, __VA_ARGS__)
