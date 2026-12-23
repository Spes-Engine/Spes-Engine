#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

#include "spes/core/result.h"
#include "spes/core/types.h"

namespace spes {

inline constexpr usize kContentIdSize = 32;

struct ContentId {
    std::array<u8, kContentIdSize> bytes{};

    bool operator==(const ContentId&) const = default;
    auto operator<=>(const ContentId&) const = default;

    bool isNull() const;
};

class Sha256 {
public:
    Sha256();

    void reset();
    void update(std::span<const u8> data);
    ContentId finish();

private:
    void compress(const u8* block);
    void finalizeBlock();

    std::array<u32, 8> m_state{};
    std::array<u8, 64> m_buffer{};
    u64 m_totalBytes = 0;
    u32 m_bufferSize = 0;
    bool m_finished = false;
};

ContentId computeSha256(std::span<const u8> data);
std::string toHex(const ContentId& id);
Result<ContentId> contentIdFromHex(std::string_view hex);

}  // namespace spes

template <> struct std::hash<spes::ContentId> {
    std::size_t operator()(const spes::ContentId& id) const noexcept;
};
