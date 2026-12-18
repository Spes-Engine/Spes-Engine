#include <doctest.h>

#include <unordered_map>

#include "spes/core/hash.h"

using namespace spes;
using namespace spes::literals;

TEST_CASE("FNV-1a matches the published test vectors") {
    CHECK(hashFnv1a64("") == 0xcbf29ce484222325ull);
    CHECK(hashFnv1a64("a") == 0xaf63dc4c8601ec8cull);
    CHECK(hashFnv1a64("foobar") == 0x85944171f73967e8ull);

    CHECK(hashFnv1a32("") == 0x811c9dc5u);
    CHECK(hashFnv1a32("a") == 0xe40c292cu);
    CHECK(hashFnv1a32("foobar") == 0xbf9cf968u);
}

TEST_CASE("hashing works at compile time") {
    constexpr u64 compileTime = hashFnv1a64("spes");
    static_assert(compileTime == hashFnv1a64("spes"));
    static_assert(hashFnv1a64("spes") != hashFnv1a64("Spes"));
    CHECK(compileTime == hashFnv1a64(std::string_view("spes")));
}

TEST_CASE("hashCombine depends on order and on both inputs") {
    const u64 ab = hashCombine(hashCombine(0, 1), 2);
    const u64 ba = hashCombine(hashCombine(0, 2), 1);
    CHECK(ab != ba);
    CHECK(hashCombine(0, 1) != hashCombine(0, 2));
    CHECK(hashCombine(1, 5) != hashCombine(2, 5));
}

TEST_CASE("mix64 gives distinct outputs for consecutive inputs") {
    constexpr u64 count = 2000;
    u64 collisions = 0;
    std::unordered_map<u64, u64> seen;
    for (u64 i = 1; i <= count; ++i) {
        if (!seen.emplace(mix64(i), i).second) {
            ++collisions;
        }
    }
    CHECK(collisions == 0);
    CHECK(mix64(1) != 1);
}

TEST_CASE("StringId compares by name and works as a map key") {
    constexpr StringId a("player");
    constexpr StringId b = "player"_sid;
    constexpr StringId c = "enemy"_sid;
    static_assert(a == b);
    static_assert(a != c);
    CHECK(StringId() == StringId());
    CHECK((a < c) != (c < a));

    std::unordered_map<StringId, int> map;
    map[a] = 1;
    map[c] = 2;
    CHECK(map.at("player"_sid) == 1);
    CHECK(map.at(StringId("enemy")) == 2);
    CHECK(map.size() == 2);
}
