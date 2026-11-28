#pragma once
// A layer's values as a renderer reads them: flags as JS reads them, UTF-8 text as UTF-16, colours and their
// alpha, flat fills, and a JSON value's hash.
// Shared by the core and every renderer of its draw list (the native canvas's host, the page's SVG), so that each reads
// these as the others do.
#include "Hash.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace ooidget::render {
using json = nlohmann::json;
// a flag as JS reads it: absent, null, false, 0 or "" are false
inline bool flag(const nlohmann::json& o, const char* k)
{
    if (!o.is_object()) return false;
    const auto it = o.find(k);
    if (it == o.end()) return false;
    const auto& v = *it;
    return v.is_boolean() ? v.get<bool>() : v.is_number() ? v.get<double>() != 0 : v.is_string() ? !v.get<std::string>().empty() : !v.is_null();
}
// a UTF-8 lead byte's count of continuation bytes (0 for a byte that leads none)
inline int utf8Continuations(unsigned char c) { return c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; }
// the UTF-8 sequence at s[i]: its code point into cp, and its count of continuation bytes; -1 when it is not well formed
inline int utf8Sequence(const std::string& s, size_t i, uint32_t& cp)
{
    const unsigned char c = (unsigned char)s[i];
    const int n = utf8Continuations(c);
    cp = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
    bool ok = n == 0 || (c >= 0xC2 && i + n < s.size() + 0);
    for (int k = 1; ok && k <= n; ++k) {
        if (i + k >= s.size() || ((unsigned char)s[i + k] & 0xC0) != 0x80) ok = false;
        else cp = cp << 6 | ((unsigned char)s[i + k] & 0x3F);
    }
    return ok ? n : -1;
}
// a code point appended in UTF-16: a surrogate pair past the basic plane
inline void appendUtf16(std::wstring& w, uint32_t cp)
{
    if (cp >= 0x10000) {
        cp -= 0x10000;
        w += (wchar_t)(0xD800 + (cp >> 10));
        w += (wchar_t)(0xDC00 + (cp & 0x3FF));
    } else w += (wchar_t)cp;
}
inline std::wstring wide(const std::string& s)   // (UTF-8 to UTF-16: a byte that does not fit taken as Latin-1)
{
    std::wstring w;
    w.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        const int n = utf8Sequence(s, i, cp);
        if (n < 0) {
            w += (wchar_t)(unsigned char)s[i];
            ++i;
            continue;
        }
        appendUtf16(w, cp);
        i += (size_t)n + 1;
    }
    return w;
}
// a colour's hex as CSS reads it - "#rgb", "#rgba", "#rrggbb", "#rrggbbaa": its rgb, and its alpha (0..1) apart
inline std::string hexOf(const json& j)
{
    if (!j.is_string()) return {};
    std::string s = j;
    if ((s.size() == 4 || s.size() == 5) && s[0] == '#') {
        std::string w = "#";
        for (size_t i = 1; i < s.size(); ++i) {
            w += s[i];
            w += s[i];
        }
        s = w;
    }
    if ((s.size() != 7 && s.size() != 9) || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return {};
    return s;
}
inline uint32_t colourOf(const json& j, uint32_t fallback)
{
    const std::string s = hexOf(j);
    if (s.empty()) return fallback;
    return (uint32_t)std::stoul(s.substr(1, 6), nullptr, 16);
}
inline float alphaOf(const json& j)
{
    const std::string s = hexOf(j);
    return s.size() == 9 ? std::stoul(s.substr(7), nullptr, 16) / 255.f : 1.f;
}
// a shape's effects all flat colours filling it - most shapes': written colours, no "$key", no gradient - nothing in them
// to resolve or prepare
inline bool flatFills(const json& effects)
{
    return std::all_of(effects.begin(), effects.end(), [](const json& e) {
        const auto ty = e.find("type"), co = e.find("color");
        return ty != e.end() && *ty == "fill" && co != e.end() && co->is_string() && !co->get_ref<const std::string&>().empty() && co->get_ref<const std::string&>()[0] != '$' &&
               !e.contains("linear") && !e.contains("radial") && !e.contains("conic");
    });
}
// a JSON value's hash, read where it is (no text made): its type, its numbers' bits, its strings, keys and order
inline uint64_t hashJson(const json& j, uint64_t hsh = kHashSeed)
{
    auto mix = [&](uint64_t v) { hsh = hashMix(hsh, v); };
    mix((uint64_t)j.type());
    switch (j.type()) {
    case json::value_t::object:
        for (const auto& [k, v] : j.items()) {
            mix(hashText(k));
            hsh = hashJson(v, hsh);
        }
        break;
    case json::value_t::array:
        for (const auto& v : j) hsh = hashJson(v, hsh);
        mix(j.size());
        break;
    case json::value_t::string: mix(hashText(j.get_ref<const std::string&>())); break;
    case json::value_t::boolean: mix(j.get<bool>() ? 1 : 2); break;
    case json::value_t::number_float:
    case json::value_t::number_integer:
    case json::value_t::number_unsigned: {
        const double d = j.get<double>();
        uint64_t b = 0;
        std::memcpy(&b, &d, sizeof d);
        mix(b);
        break;
    }
    default: break;
    }
    return hsh;
}
}
