#pragma once

#include <type_traits>
#include <utility>
#include <variant>

#include "spes/core/assert.h"
#include "spes/core/types.h"

namespace spes {

enum class ErrorCode : u8 {
    Unknown,
    InvalidArgument,
    OutOfRange,
    OutOfMemory,
    NotFound,
    AlreadyExists,
    IoError,
    Unsupported,
    InvalidData,
    OutOfDate,  // a target (such as a swapchain) changed and must be recreated before use
};

const char* errorCodeName(ErrorCode code);

// A lightweight error: a category plus a message. The message must be a string with static storage
// duration (typically a literal), so errors are trivially copyable and never allocate.
struct Error {
    ErrorCode code = ErrorCode::Unknown;
    const char* message = "";
};

constexpr Error makeError(ErrorCode code, const char* message) {
    return Error{code, message};
}

// Holds either a value or an Error. This is the engine's way of reporting recoverable failures
// without exceptions.
//
//     Result<int> parse(std::string_view text);
//     if (const auto result = parse("42"); result) { use(result.value()); }
//     else { log(result.error().message); }
//
// Calling value() on a failed result or error() on a successful one is a programming error: it
// asserts in builds with assertions enabled and is undefined behavior otherwise.
template <typename T> class Result {
    static_assert(!std::is_same_v<T, Error>, "Result<Error> is ambiguous");
    static_assert(!std::is_reference_v<T>, "Result cannot hold references");

public:
    Result(T value) : m_storage(std::in_place_index<0>, std::move(value)) {}
    Result(Error error) : m_storage(std::in_place_index<1>, error) {}

    bool hasValue() const { return m_storage.index() == 0; }
    explicit operator bool() const { return hasValue(); }

    T& value() {
        SPES_ASSERT(hasValue(), "value() called on a failed Result");
        return *std::get_if<0>(&m_storage);
    }
    const T& value() const {
        SPES_ASSERT(hasValue(), "value() called on a failed Result");
        return *std::get_if<0>(&m_storage);
    }

    const Error& error() const {
        SPES_ASSERT(!hasValue(), "error() called on a successful Result");
        return *std::get_if<1>(&m_storage);
    }

    T valueOr(T fallback) const { return hasValue() ? *std::get_if<0>(&m_storage) : std::move(fallback); }

private:
    std::variant<T, Error> m_storage;
};

// Result<void>: success carries no value.
template <> class Result<void> {
public:
    Result() = default;
    Result(Error error) : m_error(error), m_failed(true) {}

    bool hasValue() const { return !m_failed; }
    explicit operator bool() const { return hasValue(); }

    const Error& error() const {
        SPES_ASSERT(m_failed, "error() called on a successful Result");
        return m_error;
    }

private:
    Error m_error;
    bool m_failed = false;
};

}  // namespace spes
