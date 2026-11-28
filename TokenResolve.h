// W3C design tokens, resolved to the flat map a host's "tokens" takes (styles-tokens.md, Resolving tokens; the spec's
// conformance cases and tests/tokens.cases.json hold it to that). A set is a tree whose leaves have "$value"; a group's
// $type is its tokens' unless they name their own. A token's value:
//   an alias "{a.b}"            the other token's value, through any number of aliases; a cycle resolves to nothing
//   a formula (Values.h)        its number or colour, over the tokens it reads; as written when it has none
//   $type dimension             { value, unit } or "4px": a number in design units (px as it is, rem at 16)
//   $type duration              { value, unit } or "90ms": a number of milliseconds
//   $type gradient              [{ color, position }...] as a fill's stops, [[position, color]...]
//   $type shadow                { color, offsetX, offsetY, blur, spread, inset? }, or a list of them, as effects:
//                               { type: dropShadow | innerShadow, x, y, blur, spread, color, opacity }
//   anything else               as it is: text is never arithmetic, and a reference inside it is not replaced
#pragma once
#include "Values.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace ooidget_ui {

struct ResolvedTokens {
    nlohmann::json values = nlohmann::json::object();   // ("a.b": its value)
    nlohmann::json types = nlohmann::json::object();   // ("a.b": its $type)
    nlohmann::json errors = nlohmann::json::array();   // ({ token, message }, one for each that would not resolve)
};

// "{name}": a whole reference - braces round one or more characters, none a brace or white space (styles-tokens.md)
inline bool isWholeReference(const std::string& s)
{
    if (s.size() < 3 || s.front() != '{' || s.back() != '}') return false;
    for (size_t i = 1; i + 1 < s.size(); ++i)
        if (s[i] == '{' || s[i] == '}' || std::isspace((unsigned char)s[i])) return false;
    return true;
}

namespace token_detail {
using nlohmann::json;

// every token by its dotted name, its $type the nearest one on the way to it
inline void flatten(const json& n, const std::string& prefix, const std::string& type, std::map<std::string, json>& out)
{
    if (!n.is_object()) return;
    const std::string here = n.contains("$type") && n["$type"].is_string() ? n["$type"].get<std::string>() : type;
    for (const auto& [k, v] : n.items()) {
        if (!k.empty() && k[0] == '$') continue;
        if (!v.is_object()) continue;
        if (v.contains("$value")) {
            json t = v;
            if (!t.contains("$type") && !here.empty()) t["$type"] = here;
            out[prefix + k] = std::move(t);
        } else flatten(v, prefix + k + ".", here, out);
    }
}

inline json number(double d) { return d == std::floor(d) && std::abs(d) < 1e9 ? json((int64_t)d) : json(d); }

// a unit's size: in design units for a dimension (px as it is, rem at 16), in ms for a duration; none for another unit
inline std::optional<double> unitScale(const std::string& unit, bool duration)
{
    if (duration) {
        if (unit == "ms") return 1.0;
        if (unit == "s") return 1000.0;
        return std::nullopt;
    }
    if (unit == "px") return 1.0;
    if (unit == "rem") return 16.0;
    return std::nullopt;
}

// the length of the decimal number s starts with (a sign, digits, a fraction); 0 when it starts with none
inline size_t decimalPrefix(const std::string& s)
{
    size_t i = 0;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    const size_t digits = i;
    while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
    if (i < s.size() && s[i] == '.') {
        ++i;
        while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
    }
    if (i == digits || (i == digits + 1 && s[digits] == '.')) return 0;
    return i;
}

// a dimension in design units, or a duration in ms: { value, unit } or a decimal number directly followed by its unit
inline std::optional<double> measure(const json& v, bool duration)
{
    if (v.is_object() && v.contains("value") && v["value"].is_number() && v.contains("unit") && v["unit"].is_string()) {
        const auto k = unitScale(v["unit"].get<std::string>(), duration);
        if (k) return v["value"].get<double>() * *k;
        return std::nullopt;
    }
    if (!v.is_string()) return std::nullopt;
    const std::string s = v.get<std::string>();
    const size_t i = decimalPrefix(s);
    if (i == 0) return std::nullopt;
    const auto k = unitScale(s.substr(i), duration);
    if (!k) return std::nullopt;
    return std::strtod(s.substr(0, i).c_str(), nullptr) * *k;
}

inline json shadowEffect(const json& v)
{
    const std::string c = v.value("color", std::string("#000000"));
    const double a = c.size() >= 9 ? std::round(std::stoi(c.substr(7, 2), nullptr, 16) / 255.0 * 1000) / 1000 : 1;
    const auto len = [&](const char* k) { return number(measure(v.value(k, json(0)), false).value_or(v.value(k, json(0)).is_number() ? v[k].get<double>() : 0)); };
    return { { "type", v.value("inset", false) ? "innerShadow" : "dropShadow" },
             { "x", len("offsetX") },
             { "y", len("offsetY") },
             { "blur", len("blur") },
             { "spread", len("spread") },
             { "color", c.substr(0, 7) },
             { "opacity", number(a) } };
}

// a composite's value in the form a host takes it, by its $type: a dimension's or duration's number, a gradient's
// stops, a shadow's effects; any other value as it is
inline json typedValue(json v, const std::string& type)
{
    if (type == "dimension" || type == "duration") {
        if (const auto m = measure(v, type == "duration")) v = number(*m);
    } else if (type == "gradient" && v.is_array()) {
        json stops = json::array();
        for (const auto& g : v) stops.push_back(g.is_object() ? json::array({ g.value("position", json(0)), g.value("color", json("")) }) : g);
        v = stops;
    } else if (type == "shadow" && v.is_object()) v = shadowEffect(v);
    else if (type == "shadow" && v.is_array()) {
        json fx = json::array();
        for (const auto& s : v) fx.push_back(s.is_object() ? shadowEffect(s) : s);
        v = fx;
    }
    return v;
}

// resolveTokens' state: the tokens of the sets, and each one resolved so far. A token resolves through `stack`, the
// names being resolved on the way to it, which finds a cycle.
struct TokenResolver {
    const std::map<std::string, json>& raw;   // (every token by its dotted name, from flatten)
    ResolvedTokens& out;

    json resolve(const std::string& n, std::vector<std::string>& stack)
    {
        if (out.values.contains(n)) return out.values[n];
        if (std::find(stack.begin(), stack.end(), n) != stack.end()) throw std::runtime_error("a cycle: " + n);
        const auto it = raw.find(n);
        if (it == raw.end()) throw std::runtime_error("no token " + n);
        stack.push_back(n);
        const json tok = it->second;
        const std::string type = tok.value("$type", std::string());
        json v = tok["$value"];
        v = values::isFormula(v) ? formula(v, stack) : typedValue(deep(v, stack), type);
        stack.pop_back();
        out.values[n] = v;
        out.types[n] = type;
        return v;
    }

    // a formula's value: each token it reads resolved first - one that does not makes this one unresolved - then the
    // formula over them; as written when it does not evaluate
    json formula(const json& v, std::vector<std::string>& stack)
    {
        for (const auto& r : values::references(v)) resolve(r, stack);
        const auto got = values::evaluate(v, [&](const std::string& r) -> std::optional<json> { return resolve(r, stack); });
        return got ? *got : v;
    }

    // (references anywhere in a composite: its stops' colours, a shadow's)
    json deep(const json& v, std::vector<std::string>& stack)
    {
        if (v.is_string()) return isWholeReference(v.get_ref<const std::string&>()) ? resolve(v.get<std::string>().substr(1, v.get_ref<const std::string&>().size() - 2), stack) : v;
        if (v.is_object()) {
            json o = json::object();
            for (const auto& [k, x] : v.items()) o[k] = deep(x, stack);
            return o;
        }
        if (v.is_array()) {
            json a = json::array();
            for (const auto& x : v) a.push_back(deep(x, stack));
            return a;
        }
        return v;
    }
};
}   // namespace token_detail

// The sets named, in order, a later one winning a name both have.
inline ResolvedTokens resolveTokens(const nlohmann::json& file, const std::vector<std::string>& sets)
{
    using nlohmann::json;
    using namespace token_detail;
    std::map<std::string, json> raw;
    for (const auto& s : sets)
        if (file.contains(s)) flatten(file[s], "", "", raw);
    ResolvedTokens out;
    TokenResolver resolver{ raw, out };
    for (const auto& [n, tok] : raw) {
        std::vector<std::string> stack;
        try {
            resolver.resolve(n, stack);
        } catch (const std::exception& e) {
            out.errors.push_back({ { "token", n }, { "message", e.what() } });
        }
    }
    return out;
}

// The members of the object at text's top-level member `key`, in the order they are written ("tokens": a token file's sets).
// nlohmann::json keeps an object's members sorted by name, so the order is read from the text itself.
inline std::vector<std::string> writtenKeys(const std::string& text, const std::string& key)
{
    struct Keys : nlohmann::json_sax<nlohmann::json> {
        const std::string& want;
        std::vector<std::string> out;
        int depth = 0;
        bool in = false;
        std::string top;
        explicit Keys(const std::string& w) : want(w) {}
        bool null() override { return true; }
        bool boolean(bool) override { return true; }
        bool number_integer(number_integer_t) override { return true; }
        bool number_unsigned(number_unsigned_t) override { return true; }
        bool number_float(number_float_t, const string_t&) override { return true; }
        bool string(string_t&) override { return true; }
        bool binary(binary_t&) override { return true; }
        bool start_object(std::size_t) override
        {
            ++depth;
            if (depth == 2) in = top == want;
            return true;
        }
        bool end_object() override
        {
            if (depth == 2) in = false;
            --depth;
            return true;
        }
        bool start_array(std::size_t) override
        {
            ++depth;
            return true;
        }
        bool end_array() override
        {
            --depth;
            return true;
        }
        bool key(string_t& k) override
        {
            if (depth == 1) top = k;
            else if (depth == 2 && in) out.push_back(k);
            return true;
        }
        bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) override { return false; }
    } keys(key);
    nlohmann::json::sax_parse(text, &keys);
    return keys.out;
}

namespace token_detail {

// whether a top-level member of a token file is a set (not $themes, $metadata or another $ member)
inline bool isSetName(const std::string& k) { return !k.empty() && k[0] != '$'; }

// the order of a file's sets: its $metadata.tokenSetOrder, else as written, else by name
inline std::vector<std::string> setOrder(const json& file, const json& meta, const std::vector<std::string>& written)
{
    std::vector<std::string> order;
    if (meta.contains("tokenSetOrder") && meta["tokenSetOrder"].is_array())
        for (const auto& s : meta["tokenSetOrder"]) {
            if (s.is_string()) order.push_back(s.get<std::string>());
        }
    else if (!written.empty()) {
        for (const auto& k : written)
            if (isSetName(k)) order.push_back(k);
    } else
        for (const auto& [k, v] : file.items())
            if (isSetName(k)) order.push_back(k);   // (no text to read the order from: by name)
    return order;
}

// the themes asked for: `active`, else $metadata.activeThemes
inline std::vector<std::string> wantedThemes(const json& meta, const std::vector<std::string>& active)
{
    std::vector<std::string> want = active;
    if (want.empty() && meta.contains("activeThemes") && meta["activeThemes"].is_array())
        for (const auto& a : meta["activeThemes"])
            if (a.is_string()) want.push_back(a.get<std::string>());
    return want;
}

// the sets that a wanted theme (named "group/name" or "name") marks "enabled" or "source"
inline std::set<std::string> enabledSets(const json& themes, const std::vector<std::string>& want)
{
    std::set<std::string> on;
    for (const auto& th : themes) {
        if (!th.is_object()) continue;
        const std::string name = th.value("name", std::string()), group = th.value("group", std::string());
        if (std::find(want.begin(), want.end(), name) == want.end() && std::find(want.begin(), want.end(), group.empty() ? name : group + "/" + name) == want.end()) continue;
        const json picks = th.value("selectedTokenSets", json::object());   // (held: items() of a temporary would dangle)
        for (const auto& [set, how] : picks.items())
            if (how == "enabled" || how == "source") on.insert(set);
    }
    return on;
}
}   // namespace token_detail

// The token sets the active themes select (styles-tokens.md, Themes): active names themes as "group/name" or "name" - none,
// $metadata.activeThemes - each set any of them marks "enabled" or "source", in $metadata.tokenSetOrder's order, else in
// `written`'s (the file's own order, from writtenKeys). A file without $themes is every set, in written order.
inline std::vector<std::string> themeSets(const nlohmann::json& file, const std::vector<std::string>& active, const std::vector<std::string>& written)
{
    using namespace token_detail;
    std::vector<std::string> sets;
    const nlohmann::json meta = file.value("$metadata", nlohmann::json::object());
    const std::vector<std::string> order = setOrder(file, meta, written);
    if (!file.contains("$themes") || !file["$themes"].is_array()) {
        for (const auto& s : order)
            if (file.contains(s)) sets.push_back(s);
        return sets;
    }
    const std::set<std::string> on = enabledSets(file["$themes"], wantedThemes(meta, active));
    for (const auto& s : order)
        if (on.count(s) && file.contains(s)) sets.push_back(s);
    return sets;
}

}   // namespace ooidget_ui
