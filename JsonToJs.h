#pragma once
#include <quickjs.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <limits>
#include <string_view>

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
// Exotic JSON kinds, invalid UTF-8, excessive depth and unrepresentable array
// lengths use the existing dump/parse path, preserving its errors and semantics.
inline bool supported(const nlohmann::json& v, unsigned depth = 0)
{
    if (depth > 128) return false;
    if (v.is_string()) return utf8(v.get_ref<const std::string&>());
    if (v.is_object()) {
        for (const auto& [k, x] : v.items())
            if (!utf8(k) || !supported(x, depth + 1)) return false;
        return true;
    }
    if (v.is_array()) {
        if (v.size() > std::numeric_limits<uint32_t>::max()) return false;
        for (const auto& x : v)
            if (!supported(x, depth + 1)) return false;
        return true;
    }
    return v.is_null() || v.is_boolean() || v.is_number();
}
inline JSValue convert(JSContext* ctx, const nlohmann::json& v);
// Converts every element first, then builds the array in one JS_NewArrayFrom
// call (a stack buffer for up to 32 elements, js_malloc beyond).
inline JSValue convertDenseArray(JSContext* ctx, const nlohmann::json& v)
{
    JSValue local[32];
    const size_t count = v.size();
    JSValue* values = count <= 32 ? local : static_cast<JSValue*>(js_malloc(ctx, count * sizeof(JSValue)));
    if (!values) return JS_EXCEPTION;
    size_t at = 0;
    for (const auto& x : v) {
        JSValue value = convert(ctx, x);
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
inline JSValue fillArray(JSContext* ctx, JSValue result, const nlohmann::json& v)
{
    uint32_t i = 0;
    for (const auto& x : v) {
        JSValue value = convert(ctx, x);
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
inline JSValue fillObject(JSContext* ctx, JSValue result, const nlohmann::json& v)
{
    for (const auto& [key, x] : v.items()) {
        JSAtom atom = propertyAtom(ctx, key);
        if (atom == JS_ATOM_NULL) {
            JS_FreeValue(ctx, result);
            return JS_EXCEPTION;
        }
        JSValue value = convert(ctx, x);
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
inline JSValue convert(JSContext* ctx, const nlohmann::json& v)
{
    if (v.is_null()) return JS_NULL;
    if (v.is_boolean()) return JS_NewBool(ctx, v.get<bool>());
    if (v.is_number()) {
        const double d = v.get<double>();
        return std::isfinite(d) ? JS_NewFloat64(ctx, d) : JS_NULL;
    }
    if (v.is_string()) {
        const auto& s = v.get_ref<const std::string&>();
        return JS_NewStringLen(ctx, s.data(), s.size());
    }
    if (v.is_array() && v.size() <= size_t(std::numeric_limits<int>::max()) && v.size() <= std::numeric_limits<size_t>::max() / sizeof(JSValue)) return convertDenseArray(ctx, v);
    JSValue result = v.is_array() ? JS_NewArray(ctx) : JS_NewObject(ctx);
    if (JS_IsException(result)) return result;
    return v.is_array() ? fillArray(ctx, result, v) : fillObject(ctx, result, v);
}
}
