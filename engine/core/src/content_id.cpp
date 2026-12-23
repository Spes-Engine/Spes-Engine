#include "spes/core/content_id.h"

#include <cstddef>
#include <cstring>
#include <functional>
#include <string>

namespace spes {
namespace {

constexpr std::array<u32, 8> kInit = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

constexpr std::array<u32, 64> kK = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

constexpr u32 rotr(u32 value, u32 bits) {
    return (value >> bits) | (value << (32u - bits));
}

constexpr u32 readU32Be(const u8* bytes) {
    return (static_cast<u32>(bytes[0]) << 24u) | (static_cast<u32>(bytes[1]) << 16u) |
           (static_cast<u32>(bytes[2]) << 8u) | static_cast<u32>(bytes[3]);
}

constexpr void writeU32Be(u8* bytes, u32 value) {
    bytes[0] = static_cast<u8>((value >> 24u) & 0xffu);
    bytes[1] = static_cast<u8>((value >> 16u) & 0xffu);
    bytes[2] = static_cast<u8>((value >> 8u) & 0xffu);
    bytes[3] = static_cast<u8>(value & 0xffu);
}

constexpr void writeU64Be(u8* bytes, u64 value) {
    for (int i = 7; i >= 0; --i) {
        bytes[7 - i] = static_cast<u8>((value >> (static_cast<u32>(i) * 8u)) & 0xffu);
    }
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

}  // namespace

bool ContentId::isNull() const {
    for (const u8 b : bytes) {
        if (b != 0) {
            return false;
        }
    }
    return true;
}

Sha256::Sha256() {
    reset();
}

void Sha256::reset() {
    m_state = kInit;
    m_buffer.fill(0);
    m_totalBytes = 0;
    m_bufferSize = 0;
    m_finished = false;
}

void Sha256::compress(const u8* block) {
    std::array<u32, 64> w{};
    for (u32 i = 0; i < 16; ++i) {
        w[i] = readU32Be(block + static_cast<usize>(i) * 4u);
    }
    for (u32 i = 16; i < 64; ++i) {
        const u32 s0 = rotr(w[i - 15], 7u) ^ rotr(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
        const u32 s1 = rotr(w[i - 2], 17u) ^ rotr(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    u32 a = m_state[0];
    u32 b = m_state[1];
    u32 c = m_state[2];
    u32 d = m_state[3];
    u32 e = m_state[4];
    u32 f = m_state[5];
    u32 g = m_state[6];
    u32 h = m_state[7];

    for (u32 i = 0; i < 64; ++i) {
        const u32 s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const u32 ch = (e & f) ^ ((~e) & g);
        const u32 temp1 = h + s1 + ch + kK[i] + w[i];
        const u32 s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const u32 maj = (a & b) ^ (a & c) ^ (b & c);
        const u32 temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

void Sha256::update(std::span<const u8> data) {
    if (m_finished || data.empty()) {
        return;
    }
    m_totalBytes += static_cast<u64>(data.size());
    usize offset = 0;
    if (m_bufferSize > 0) {
        const usize toCopy = std::min<usize>(64u - m_bufferSize, data.size());
        std::memcpy(m_buffer.data() + m_bufferSize, data.data(), toCopy);
        m_bufferSize += static_cast<u32>(toCopy);
        offset += toCopy;
        if (m_bufferSize == 64) {
            compress(m_buffer.data());
            m_bufferSize = 0;
        }
    }
    while (offset + 64 <= data.size()) {
        compress(data.data() + offset);
        offset += 64;
    }
    const usize remaining = data.size() - offset;
    if (remaining > 0) {
        std::memcpy(m_buffer.data(), data.data() + offset, remaining);
        m_bufferSize = static_cast<u32>(remaining);
    }
}

void Sha256::finalizeBlock() {
    if (m_finished) {
        return;
    }
    const u64 bitCount = m_totalBytes * 8u;
    m_buffer[m_bufferSize++] = 0x80u;
    if (m_bufferSize > 56) {
        while (m_bufferSize < 64) {
            m_buffer[m_bufferSize++] = 0;
        }
        compress(m_buffer.data());
        m_bufferSize = 0;
    }
    while (m_bufferSize < 56) {
        m_buffer[m_bufferSize++] = 0;
    }
    writeU64Be(m_buffer.data() + 56, bitCount);
    compress(m_buffer.data());
    m_finished = true;
}

ContentId Sha256::finish() {
    finalizeBlock();
    ContentId id;
    for (usize i = 0; i < m_state.size(); ++i) {
        writeU32Be(id.bytes.data() + i * 4, m_state[i]);
    }
    return id;
}

ContentId computeSha256(std::span<const u8> data) {
    Sha256 sha;
    sha.update(data);
    return sha.finish();
}

std::string toHex(const ContentId& id) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(kContentIdSize * 2);
    for (usize i = 0; i < kContentIdSize; ++i) {
        out[i * 2] = kHex[(static_cast<u32>(id.bytes[i]) >> 4u) & 0x0fu];
        out[i * 2 + 1] = kHex[static_cast<u32>(id.bytes[i]) & 0x0fu];
    }
    return out;
}

Result<ContentId> contentIdFromHex(std::string_view hex) {
    if (hex.size() != kContentIdSize * 2) {
        return makeError(ErrorCode::InvalidArgument, "content id hex must be 64 characters");
    }
    ContentId id;
    for (usize i = 0; i < kContentIdSize; ++i) {
        const int hi = hexValue(hex[i * 2]);
        const int lo = hexValue(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return makeError(ErrorCode::InvalidArgument, "content id hex contains invalid characters");
        }
        id.bytes[i] = static_cast<u8>((static_cast<u32>(hi) << 4u) | static_cast<u32>(lo));
    }
    return id;
}

}  // namespace spes

std::size_t std::hash<spes::ContentId>::operator()(const spes::ContentId& id) const noexcept {
    // FNV-1a mix of the bytes for unordered containers.
    std::size_t h = static_cast<std::size_t>(14695981039346656037ull);
    for (const spes::u8 b : id.bytes) {
        h ^= static_cast<std::size_t>(b);
        h *= static_cast<std::size_t>(1099511628211ull);
    }
    return h;
}
