#include <doctest.h>

#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "spes/core/string_util.h"

using namespace spes;
using std::string_view;

TEST_CASE("ASCII case helpers") {
    CHECK(toLowerAscii('A') == 'a');
    CHECK(toLowerAscii('z') == 'z');
    CHECK(toLowerAscii('1') == '1');
    CHECK(toUpperAscii('q') == 'Q');
    CHECK(equalsIgnoreCaseAscii("Spes Engine", "sPES eNGINE"));
    CHECK_FALSE(equalsIgnoreCaseAscii("spes", "spess"));
    CHECK_FALSE(equalsIgnoreCaseAscii("abc", "abd"));
}

TEST_CASE("trimming removes ASCII whitespace from the requested side") {
    CHECK(trim("  \t hello world \r\n") == "hello world");
    CHECK(trimLeft("  x ") == "x ");
    CHECK(trimRight("  x ") == "  x");
    CHECK(trim("   ") == "");
    CHECK(trim("") == "");
    CHECK(trim("no-trim") == "no-trim");
}

TEST_CASE("trimming works in constant expressions") {
    static_assert(trim("  a  ") == "a");
    static_assert(equalsIgnoreCaseAscii("ABC", "abc"));
}

TEST_CASE("StringSplitter keeps empty pieces") {
    const auto collect = [](string_view text, char delimiter) {
        std::vector<std::string> pieces;
        StringSplitter splitter(text, delimiter);
        string_view piece;
        while (splitter.next(piece)) {
            pieces.emplace_back(piece);
        }
        return pieces;
    };

    CHECK(collect("a,b,c", ',') == std::vector<std::string>{"a", "b", "c"});
    CHECK(collect("a,,b", ',') == std::vector<std::string>{"a", "", "b"});
    CHECK(collect(",a,", ',') == std::vector<std::string>{"", "a", ""});
    CHECK(collect("", ',') == std::vector<std::string>{""});
    CHECK(collect("single", ',') == std::vector<std::string>{"single"});
}

TEST_CASE("tryParseInt accepts only complete, in-range integers") {
    int value = 99;
    CHECK(tryParseInt("123", value));
    CHECK(value == 123);
    CHECK(tryParseInt("-45", value));
    CHECK(value == -45);

    value = 99;
    CHECK_FALSE(tryParseInt("", value));
    CHECK_FALSE(tryParseInt("12x", value));
    CHECK_FALSE(tryParseInt(" 12", value));
    CHECK_FALSE(tryParseInt("+12", value));
    CHECK_FALSE(tryParseInt("99999999999999999999", value));
    CHECK(value == 99);  // unchanged on failure

    std::uint8_t small = 0;
    CHECK(tryParseInt("255", small));
    CHECK(small == 255);
    CHECK_FALSE(tryParseInt("256", small));
    CHECK_FALSE(tryParseInt("-1", small));
}

TEST_CASE("UTF-8 validation accepts well-formed text") {
    CHECK(isValidUtf8(""));
    CHECK(isValidUtf8("plain ASCII"));
    CHECK(isValidUtf8(string_view("h\xC3\xA9"
                                  "llo")));               // e with acute accent
    CHECK(isValidUtf8(string_view("\xE2\x82\xAC")));      // euro sign
    CHECK(isValidUtf8(string_view("\xF0\x9F\x98\x80")));  // emoji, 4 bytes
    CHECK(isValidUtf8(string_view("\xF4\x8F\xBF\xBF")));  // U+10FFFF, the last code point
}

TEST_CASE("UTF-8 validation rejects malformed text") {
    CHECK_FALSE(isValidUtf8(string_view("\x80")));                  // stray continuation byte
    CHECK_FALSE(isValidUtf8(string_view("\xC3")));                  // truncated sequence
    CHECK_FALSE(isValidUtf8(string_view("\xE2\x82")));              // truncated 3-byte sequence
    CHECK_FALSE(isValidUtf8(string_view("\xC0\x80")));              // overlong encoding of NUL
    CHECK_FALSE(isValidUtf8(string_view("\xE0\x80\x80")));          // overlong 3-byte encoding
    CHECK_FALSE(isValidUtf8(string_view("\xED\xA0\x80")));          // UTF-16 surrogate U+D800
    CHECK_FALSE(isValidUtf8(string_view("\xF4\x90\x80\x80")));      // above U+10FFFF
    CHECK_FALSE(isValidUtf8(string_view("\xF8\x88\x80\x80\x80")));  // 5-byte form is not valid
    CHECK_FALSE(isValidUtf8(string_view("\xC3\x28")));              // bad continuation byte
}

TEST_CASE("formatInto formats and reports truncation") {
    char buffer[16];
    CHECK(formatInto(buffer, sizeof(buffer), "%d-%s", 42, "ok") == 5);
    CHECK(string_view(buffer) == "42-ok");

    const usize needed = formatInto(buffer, sizeof(buffer), "%s", "this text is far too long");
    CHECK(needed == 25);
    CHECK(needed >= sizeof(buffer));                  // truncated
    CHECK(string_view(buffer) == "this text is fa");  // 15 characters plus the terminator
}
