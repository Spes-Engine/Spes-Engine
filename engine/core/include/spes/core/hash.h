#pragma once

#include <compare>
#include <functional>
#include <string_view>

#include "spes/core/types.h"

namespace spes {

// FNV-1a: a simple, fast, non-cryptographic hash that works at compile time. Good for identifiers
// and small keys. NOT suitable for content addressing or anything adversarial: use a strong hash
// for asset-cache keys (planned for the asset database).
inline constexpr u64 kFnvOffsetBasis64 = 14695981039346656037ull;
inline constexpr u64 kFnvPrime64 = 1099511628211ull;
inline constexpr u32 kFnvOffsetBasis32 = 2166136261u;
inline constexpr u32 kFnvPrime32 = 16777619u;

constexpr u64 hashFnv1a64(std::string_view text) {
    u64 hash = kFnvOffsetBasis64;
    for (const char character : text) {
        hash ^= static_cast<u8>(character);
        hash *= kFnvPrime64;
    }
    return hash;
}

constexpr u32 hashFnv1a32(std::string_view text) {
    u32 hash = kFnvOffsetBasis32;
    for (const char character : text) {
        hash ^= static_cast<u8>(character);
        hash *= kFnvPrime32;
    }
    return hash;
}

// Combines a running hash with another value (the 64-bit analogue of boost::hash_combine).
constexpr u64 hashCombine(u64 seed, u64 value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
}

// Bit mixer (the splitmix64 finalizer). Spreads entropy across all bits, which makes it a good
// pre-step for hashing integers and pointers before using them in a hash table.
constexpr u64 mix64(u64 value) {
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ull;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebull;
    value ^= value >> 31;
    return value;
}

// A name reduced to a 64-bit hash, for cheap comparisons and lookups. The text itself is not kept,
// and distinct names can in principle collide (the probability is negligible for typical use).
struct StringId {
    u64 value = 0;

    constexpr StringId() = default;
    constexpr explicit StringId(std::string_view text) : value(hashFnv1a64(text)) {}

    constexpr bool operator==(const StringId&) const = default;
    constexpr auto operator<=>(const StringId&) const = default;
};

namespace literals {
constexpr StringId operator""_sid(const char* text, usize length) {
    return StringId(std::string_view(text, length));
}
}  // namespace literals

}  // namespace spes

template <> struct std::hash<spes::StringId> {
    std::size_t operator()(const spes::StringId& id) const noexcept {
        return static_cast<std::size_t>(id.value);
    }
};
