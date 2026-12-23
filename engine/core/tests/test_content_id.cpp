#include <doctest.h>

#include <string>
#include <vector>

#include "spes/core/content_id.h"

using namespace spes;

namespace {

ContentId sha(const char* text) {
    const auto* bytes = reinterpret_cast<const u8*>(text);
    return computeSha256(std::span<const u8>(bytes, std::char_traits<char>::length(text)));
}

}  // namespace

TEST_CASE("sha256 matches NIST vectors") {
    CHECK(toHex(sha("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(toHex(sha("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(toHex(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    std::string millionA(1000000, 'a');
    const auto* bytes = reinterpret_cast<const u8*>(millionA.data());
    CHECK(toHex(computeSha256(std::span<const u8>(bytes, millionA.size()))) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("sha256 streaming matches one-shot") {
    const std::string message = "The quick brown fox jumps over the lazy dog";
    const auto* bytes = reinterpret_cast<const u8*>(message.data());
    const ContentId oneShot = computeSha256(std::span<const u8>(bytes, message.size()));

    Sha256 sha256;
    sha256.update(std::span<const u8>(bytes, 10));
    sha256.update(std::span<const u8>(bytes + 10, 15));
    sha256.update(std::span<const u8>(bytes + 25, message.size() - 25));
    CHECK(sha256.finish() == oneShot);

    // Extra updates after finish are ignored and the digest stays stable.
    sha256.update(std::span<const u8>(bytes, 1));
    CHECK(sha256.finish() == oneShot);
}

TEST_CASE("content id hex round trip and rejection") {
    const ContentId id = sha("spes");
    const std::string hex = toHex(id);
    CHECK(hex.size() == 64);

    const Result<ContentId> parsed = contentIdFromHex(hex);
    REQUIRE(parsed);
    CHECK(parsed.value() == id);

    const Result<ContentId> upper =
        contentIdFromHex("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD");
    REQUIRE(upper);
    CHECK(toHex(upper.value()) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    CHECK_FALSE(contentIdFromHex("abc"));
    CHECK_FALSE(contentIdFromHex("zz7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}
