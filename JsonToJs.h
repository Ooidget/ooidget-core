#pragma once
#include <quickjs.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ooidget_ui::json_values {
// JS_NewAtomLen's raw-byte fast lookup can confuse a UTF-8 key with an
// existing Latin-1 atom in the pinned QuickJS. Decode non-ASCII bytes first;
// ValueToAtom interns the decoded JS string without that raw-byte shortcut.
inline JSAtom propertyAtom(JSContext* ctx, std::string_view key)
{
    bool ascii = true;
    for (unsigned char c : key)
        if (c >= 0x80) {
            ascii = false;
            break;
        }
    if (ascii) return JS_NewAtomLen(ctx, key.data(), key.size());
    JSValue str = JS_NewStringLen(ctx, key.data(), key.size());
    if (JS_IsException(str)) return JS_ATOM_NULL;
    JSAtom atom = JS_ValueToAtom(ctx, str);
    JS_FreeValue(ctx, str);
    return atom;
}
// A UTF-8 lead byte decoded: its continuation-byte count, its payload bits and
// the smallest code point that length may encode (anything less is overlong).
struct Utf8Lead { unsigned n = 0, value = 0, min = 0; };
// Decodes a non-ASCII lead byte; false for a continuation or invalid byte.
inline bool utf8Lead(unsigned char c, Utf8Lead& lead)
{
    if (c >= 0xc2 && c <= 0xdf) {
        lead.n = 1;
        lead.value = c & 31;
        lead.min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
        lead.n = 2;
        lead.value = c & 15;
        lead.min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
        lead.n = 3;
        lead.value = c & 7;
        lead.min = 0x10000;
    } else return false;
    return true;
}
inline bool utf8(std::string_view s)
{
    for (size_t i = 0; i < s.size();) {
        const auto c = (unsigned char)s[i++];
        if (c < 0x80) continue;
        Utf8Lead lead;
        if (!utf8Lead(c, lead)) return false;
        auto& [n, value, min] = lead;
        if (i + n > s.size()) return false;
        while (n--) {
            const auto d = (unsigned char)s[i++];
            if ((d & 0xc0) != 0x80) return false;
            value = (value << 6) | (d & 63);
        }
        if (value < min || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    }
    return true;
}
// The long strings a script was handed lately, as it holds them. A JavaScript string cannot be changed, so every call
// may be handed the same one: an authoring tool's text goes to a score of calls at each key, and decoding it for each costs more
// than the rest of them. The owner clears it before its context goes.
class LongStrings {
public:
    static constexpr size_t kLong = 4096;   // (bytes: a shorter one is decoded in less than it takes to look for it)
    static constexpr size_t kLongest = 512u << 10;   // (a longer one is not held: kMost of them stay far inside a script's memory)
    static bool kept(const std::string& text) { return text.size() >= kLong && text.size() <= kLongest; }
    static constexpr size_t kMost = 4;   // (a text before and after a key, and two more)
    bool holds(const std::string& text) const { return find(text) != held_.size(); }
    // text as a value of ctx's, the caller's to free
    JSValue value(JSContext* ctx, const std::string& text)
    {
        if (const size_t at = find(text); at != held_.size()) return JS_DupValue(ctx, held_[at].value);
        const JSValue made = JS_NewStringLen(ctx, text.data(), text.size());
        if (JS_IsException(made)) return made;
        if (held_.size() == kMost) {
            JS_FreeValue(ctx, held_.front().value);
            held_.erase(held_.begin());
        }
        held_.push_back({ text, JS_DupValue(ctx, made) });
        return made;
    }
    void clear(JSContext* ctx)
    {
        for (const auto& h : held_) JS_FreeValue(ctx, h.value);
        held_.clear();
    }

private:
    struct Held {
        std::string text;
        JSValue value;
    };
    size_t find(const std::string& text) const
    {
        size_t at = 0;
        while (at < held_.size() && held_[at].text != text) ++at;
        return at;
    }
    std::vector<Held> held_;   // (the oldest first)
};
// A string of valid UTF-8; a long one held was checked when it was first converted.
inline bool supportedString(const std::string& s, const LongStrings* strings) { return (strings && LongStrings::kept(s) && strings->holds(s)) || utf8(s); }
// Exotic JSON kinds, invalid UTF-8, excessive depth and unrepresentable array
// lengths use the existing dump/parse path, preserving its errors and semantics.
inline bool supported(const nlohmann::json& v, const LongStrings* strings = nullptr, unsigned depth = 0)
{
    if (depth > 128) return false;
    if (v.is_string()) return supportedString(v.get_ref<const std::string&>(), strings);
    if (v.is_object()) {
        for (const auto& [k, x] : v.items())
            if (!utf8(k) || !supported(x, strings, depth + 1)) return false;
        return true;
    }
    if (v.is_array()) {
        if (v.size() > std::numeric_limits<uint32_t>::max()) return false;
        for (const auto& x : v)
            if (!supported(x, strings, depth + 1)) return false;
        return true;
    }
    return v.is_null() || v.is_boolean() || v.is_number();
}
inline JSValue convert(JSContext* ctx, const nlohmann::json& v, LongStrings* strings = nullptr);
// Converts every element first, then builds the array in one JS_NewArrayFrom
// call (a stack buffer for up to 32 elements, js_malloc beyond).
inline JSValue convertDenseArray(JSContext* ctx, const nlohmann::json& v, LongStrings* strings)
{
    JSValue local[32];
    const size_t count = v.size();
    JSValue* values = count <= 32 ? local : static_cast<JSValue*>(js_malloc(ctx, count * sizeof(JSValue)));
    if (!values) return JS_EXCEPTION;
    size_t at = 0;
    for (const auto& x : v) {
        JSValue value = convert(ctx, x, strings);
        if (JS_IsException(value)) {
            for (size_t i = 0; i < at; ++i) JS_FreeValue(ctx, values[i]);
            if (values != local) js_free(ctx, values);
            return value;
        }
        values[at++] = value;
    }
    JSValue result = JS_NewArrayFrom(ctx, int(count), values);
    if (values != local) js_free(ctx, values);
    return result;
}
// Defines v's elements on the empty array result one by one; frees result on failure.
inline JSValue fillArray(JSContext* ctx, JSValue result, const nlohmann::json& v, LongStrings* strings)
{
    uint32_t i = 0;
    for (const auto& x : v) {
        JSValue value = convert(ctx, x, strings);
        if (JS_IsException(value)) {
            JS_FreeValue(ctx, result);
            return value;
        }
        if (JS_DefinePropertyValueUint32(ctx, result, i++, value, JS_PROP_C_W_E) < 0) {
            JS_FreeValue(ctx, result);
            return JS_EXCEPTION;
        }
    }
    return result;
}
// Defines v's members on the empty object result; frees result on failure.
inline JSValue fillObject(JSContext* ctx, JSValue result, const nlohmann::json& v, LongStrings* strings)
{
    for (const auto& [key, x] : v.items()) {
        JSAtom atom = propertyAtom(ctx, key);
        if (atom == JS_ATOM_NULL) {
            JS_FreeValue(ctx, result);
            return JS_EXCEPTION;
        }
        JSValue value = convert(ctx, x, strings);
        if (JS_IsException(value)) {
            JS_FreeAtom(ctx, atom);
            JS_FreeValue(ctx, result);
            return value;
        }
        const int ok = JS_DefinePropertyValue(ctx, result, atom, value, JS_PROP_C_W_E);
        JS_FreeAtom(ctx, atom);
        if (ok < 0) {
            JS_FreeValue(ctx, result);
            return JS_EXCEPTION;
        }
    }
    return result;
}
inline JSValue convert(JSContext* ctx, const nlohmann::json& v, LongStrings* strings)
{
    if (v.is_null()) return JS_NULL;
    if (v.is_boolean()) return JS_NewBool(ctx, v.get<bool>());
    if (v.is_number()) {
        const double d = v.get<double>();
        return std::isfinite(d) ? JS_NewFloat64(ctx, d) : JS_NULL;
    }
    if (v.is_string()) {
        const auto& s = v.get_ref<const std::string&>();
        if (strings && LongStrings::kept(s)) return strings->value(ctx, s);
        return JS_NewStringLen(ctx, s.data(), s.size());
    }
    if (v.is_array() && v.size() <= size_t(std::numeric_limits<int>::max()) && v.size() <= std::numeric_limits<size_t>::max() / sizeof(JSValue)) return convertDenseArray(ctx, v, strings);
    JSValue result = v.is_array() ? JS_NewArray(ctx) : JS_NewObject(ctx);
    if (JS_IsException(result)) return result;
    return v.is_array() ? fillArray(ctx, result, v, strings) : fillObject(ctx, result, v, strings);
}
}
