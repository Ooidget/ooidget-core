#pragma once

// Free-text carets are UTF-8 byte offsets. Rendering uses wchar_t units, so its
// glyph offsets must be converted explicitly (UTF-16 pairs on Windows).
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ooidget::utf8input {
inline bool continuation(unsigned char ch) { return (ch & 0xc0) == 0x80; }
inline int previous(std::string_view text, int offset)
{
    int p = std::clamp(offset, 0, int(text.size()));
    if (p > 0) --p;
    while (p > 0 && continuation(static_cast<unsigned char>(text[size_t(p)]))) --p;
    return p;
}
inline int next(std::string_view text, int offset)
{
    int p = std::clamp(offset, 0, int(text.size()));
    if (p < int(text.size())) ++p;
    while (p < int(text.size()) && continuation(static_cast<unsigned char>(text[size_t(p)]))) ++p;
    return p;
}
// the length of the multi-byte sequence a lead byte starts (2..4), 0 for a byte that cannot lead one
inline int sequenceLength(unsigned char first) { return first >= 0xc2 && first <= 0xdf ? 2 : first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 0; }
// a code point decoded from a sequence of length bytes is a scalar value encoded in its shortest form
inline bool shortestScalar(uint32_t cp, int length) { return !(cp < (length == 2 ? 0x80u : length == 3 ? 0x800u : 0x10000u) || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)); }
inline bool valid(std::string_view text)
{
    size_t p = 0;
    while (p < text.size()) {
        const unsigned char first = static_cast<unsigned char>(text[p++]);
        if (first < 0x80) continue;
        const int length = sequenceLength(first);
        if (!length || p + size_t(length - 1) > text.size()) return false;
        uint32_t cp = first & ((1u << (7 - length)) - 1);
        for (int i = 1; i < length; ++i) {
            const auto ch = static_cast<unsigned char>(text[p++]);
            if (!continuation(ch)) return false;
            cp = (cp << 6) | (ch & 63);
        }
        if (!shortestScalar(cp, length)) return false;
    }
    return true;
}
inline std::string encode(uint32_t cp)
{
    if (cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) return {};
    std::string out;
    if (cp < 0x80u) out += char(cp);
    else if (cp < 0x800u) {
        out += char(0xc0 | (cp >> 6));
        out += char(0x80 | (cp & 63));
    } else if (cp < 0x10000u) {
        out += char(0xe0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    } else {
        out += char(0xf0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 63));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    }
    return out;
}
inline int glyphUnits(std::string_view text, int offset)
{
    // CoreDetail::wide emits UTF-16 surrogate units even when wchar_t is 32-bit.
    return static_cast<unsigned char>(text[size_t(offset)]) >= 0xf0 ? 2 : 1;
}
inline int byteToGlyph(std::string_view text, int byte)
{
    const int end = std::clamp(byte, 0, int(text.size()));
    int units = 0;
    for (int p = 0; p < end; p = next(text, p)) units += glyphUnits(text, p);
    return units;
}
inline int glyphToByte(std::string_view text, int glyph)
{
    int units = 0, p = 0;
    while (p < int(text.size()) && units < glyph) {
        units += glyphUnits(text, p);
        p = next(text, p);
    }
    return p;
}
struct PendingCharacter {
    const void* owner = nullptr;
    std::string path;
    double since = 0;
    int caret = 0, anchor = 0;
    uint32_t high = 0;
};
inline thread_local PendingCharacter pendingCharacter;
inline void reset(const void* owner)
{
    if (pendingCharacter.owner == owner) pendingCharacter = {};
}
inline std::string character(wchar_t ch, const void* owner, const std::string& path, double since, int caret, int anchor)
{
    const auto cp = static_cast<uint32_t>(ch);
    if (cp >= 0xd800u && cp <= 0xdbffu) {
        pendingCharacter = { owner, path, since, caret, anchor, cp };
        return {};
    }
    if (cp >= 0xdc00u && cp <= 0xdfffu) {
        const auto p = pendingCharacter;
        pendingCharacter = {};
        if (p.owner != owner || p.path != path || p.since != since || p.caret != caret || p.anchor != anchor || !p.high) return {};
        return encode(0x10000u + ((p.high - 0xd800u) << 10) + cp - 0xdc00u);
    }
    pendingCharacter = {};
    return cp < 32 ? std::string() : encode(cp);
}
}
