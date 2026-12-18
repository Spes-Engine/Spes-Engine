#pragma once

#include <charconv>
#include <string_view>
#include <system_error>
#include <type_traits>

#include "spes/core/platform.h"
#include "spes/core/types.h"

namespace spes {

// String helpers operate on std::string_view and never allocate. Text is assumed to be UTF-8; the
// "Ascii" functions only touch the ASCII range and leave other bytes unchanged.

constexpr char toLowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

constexpr char toUpperAscii(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

constexpr bool isWhitespaceAscii(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// Trimming returns a view into the same text.
constexpr std::string_view trimLeft(std::string_view text) {
    usize start = 0;
    while (start < text.size() && isWhitespaceAscii(text[start])) {
        ++start;
    }
    return text.substr(start);
}

constexpr std::string_view trimRight(std::string_view text) {
    usize end = text.size();
    while (end > 0 && isWhitespaceAscii(text[end - 1])) {
        --end;
    }
    return text.substr(0, end);
}

constexpr std::string_view trim(std::string_view text) {
    return trimRight(trimLeft(text));
}

constexpr bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (usize i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) {
            return false;
        }
    }
    return true;
}

// Walks the pieces of a string separated by a single-character delimiter, without allocating.
// Empty pieces are kept: "a,,b" yields "a", "", "b", and an empty input yields one empty piece.
class StringSplitter {
public:
    constexpr StringSplitter(std::string_view text, char delimiter)
        : m_remaining(text), m_delimiter(delimiter) {}

    // Stores the next piece in `piece` and returns true, or returns false when finished.
    constexpr bool next(std::string_view& piece) {
        if (m_done) {
            return false;
        }
        const usize position = m_remaining.find(m_delimiter);
        if (position == std::string_view::npos) {
            piece = m_remaining;
            m_done = true;
        } else {
            piece = m_remaining.substr(0, position);
            m_remaining = m_remaining.substr(position + 1);
        }
        return true;
    }

private:
    std::string_view m_remaining;
    char m_delimiter;
    bool m_done = false;
};

// Parses a whole string as a base-10 integer. Fails (returning false and leaving `out` unchanged)
// on empty input, stray characters, a leading '+', or overflow.
template <typename Integer> bool tryParseInt(std::string_view text, Integer& out) {
    static_assert(std::is_integral_v<Integer> && !std::is_same_v<Integer, bool>, "integer type required");
    Integer parsed{};
    const char* const begin = text.data();
    const char* const end = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(begin, end, parsed);
    if (result.ec != std::errc() || result.ptr != end) {
        return false;
    }
    out = parsed;
    return true;
}

// Checks that the text is well-formed UTF-8: no truncated sequences, overlong encodings,
// surrogate code points, or values above U+10FFFF.
bool isValidUtf8(std::string_view text);

// snprintf into a fixed buffer. The buffer is always null-terminated when `capacity` > 0. Returns the
// length the complete result needs (excluding the terminator), so the output was truncated if the
// return value is >= capacity. Returns 0 and writes an empty string on a formatting error.
usize formatInto(char* buffer, usize capacity, const char* format, ...) SPES_PRINTF_FORMAT(3, 4);

}  // namespace spes
