#include <doctest.h>

#include <type_traits>

#include "spes/core/types.h"

TEST_CASE("fixed-width types have the expected sizes") {
    static_assert(sizeof(spes::u8) == 1);
    static_assert(sizeof(spes::u16) == 2);
    static_assert(sizeof(spes::u32) == 4);
    static_assert(sizeof(spes::u64) == 8);
    static_assert(sizeof(spes::i8) == 1);
    static_assert(sizeof(spes::i16) == 2);
    static_assert(sizeof(spes::i32) == 4);
    static_assert(sizeof(spes::i64) == 8);
    CHECK(sizeof(spes::f32) == 4);
    CHECK(sizeof(spes::f64) == 8);
}

TEST_CASE("signedness is correct") {
    CHECK(std::is_unsigned_v<spes::u32>);
    CHECK(std::is_signed_v<spes::i32>);
    CHECK(std::is_unsigned_v<spes::usize>);
}
