#pragma once
// The core's hashes: 64 bits on every platform, each bit of the input reaching each bit of the result. What a picture is kept
// under, what a subtree was built from: a collision draws something stale, and shows nowhere but there.
#include <cstdint>
#include <cstring>
#include <string_view>

namespace ooidget {

inline constexpr uint64_t kHashSeed = 0x9E3779B97F4A7C15ull;

inline constexpr uint64_t hashFinish(uint64_t x)   // (a full-avalanche mixer: Pelle Evensen's moremur)
{
    x ^= x >> 27;
    x *= 0x3C79AC492BA7B653ull;
    x ^= x >> 33;
    x *= 0x1C69B3F74AC4AE35ull;
    return x ^ (x >> 27);
}
// one value more into a running hash: its order counts
inline constexpr uint64_t hashMix(uint64_t h, uint64_t v) { return hashFinish(h * kHashSeed ^ v); }

inline uint64_t hashBytes(const void* data, size_t size, uint64_t h = kHashSeed)
{
    const auto* p = static_cast<const unsigned char*>(data);
    h = hashMix(h, size);
    for (; size >= 8; p += 8, size -= 8) {
        uint64_t w;
        std::memcpy(&w, p, 8);
        h = hashMix(h, w);
    }
    if (size) {
        uint64_t w = 0;
        std::memcpy(&w, p, size);
        h = hashMix(h, w);
    }
    return h;
}
inline uint64_t hashText(std::string_view s) { return hashBytes(s.data(), s.size()); }
inline uint64_t hashText(std::wstring_view s) { return hashBytes(s.data(), s.size() * sizeof(wchar_t)); }
inline uint64_t hashFloat(float v)
{
    uint32_t b = 0;
    std::memcpy(&b, &v, 4);
    return b;
}

}
