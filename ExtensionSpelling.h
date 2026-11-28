#pragma once
// Extension names in their current spelling (the spec's Extensions page, "Legacy spellings"): a document's lists and every
// `extensions` object's keys, at any depth - the old spelling read as the new, written as the new. Header-only, so that
// whatever reads documents (ComponentResolve.h, Extensions.h) uses the same rule.
#include <nlohmann/json.hpp>
#include <map>
#include <string>

namespace ooidget::ext {

using Spellings = std::map<std::string, std::string>;   // (a legacy spelling: the current name)

// the open extensions' first spellings, as the registry lists them (the specification's own: OOIDGET)
inline const Spellings& openSpellings()
{
    static const Spellings s{ { "OOIDGET_app", "OOIDGET_APP" }, { "OOIDGET_variants", "OOIDGET_VARIANTS" }, { "OOIDGET_embedded", "OOIDGET_EMBEDDED" } };
    return s;
}

inline std::string spelt(const Spellings& s, const std::string& name)
{
    const auto it = s.find(name);
    return it == s.end() ? name : it->second;
}

// an extensionsUsed or extensionsRequired list respelt in place: its names, and its entries' name members
inline void respeltList(const Spellings& s, nlohmann::json& l)
{
    if (!l.is_array()) return;
    for (auto& e : l) {
        if (e.is_string()) e = spelt(s, e.get<std::string>());
        else if (e.is_object() && e.contains("name") && e["name"].is_string()) e["name"] = spelt(s, e["name"].get<std::string>());
    }
}

// an extensions object's keys respelt; data under both spellings: the current one's
inline nlohmann::json respeltKeys(const Spellings& s, const nlohmann::json& old)
{
    nlohmann::json renamed = nlohmann::json::object();
    for (const auto& [k, v] : old.items()) {
        const std::string now = spelt(s, k);
        if (now == k || !old.contains(now)) renamed[now] = v;
    }
    return renamed;
}

// j respelt in place, at any depth
inline void respeltWalk(const Spellings& s, nlohmann::json& j)
{
    if (j.is_array()) {
        for (auto& v : j) respeltWalk(s, v);
        return;
    }
    if (!j.is_object()) return;
    if (j.contains("extensionsUsed")) respeltList(s, j["extensionsUsed"]);
    if (j.contains("extensionsRequired")) respeltList(s, j["extensionsRequired"]);
    if (j.contains("extensions") && j["extensions"].is_object()) j["extensions"] = respeltKeys(s, j["extensions"]);
    for (auto& [k, v] : j.items())
        if (k != "extensionsUsed" && k != "extensionsRequired") respeltWalk(s, v);
}

// the document respelt; data under both spellings: the current one's
inline nlohmann::json respelt(const Spellings& s, nlohmann::json document)
{
    if (s.empty()) return document;
    respeltWalk(s, document);
    return document;
}

}
