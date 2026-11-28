#pragma once
#include <nlohmann/json.hpp>
#include <set>
#include <map>
#include <string>

namespace ooidget::layout {
namespace detail {
// a profile's own shape: an object of layout (an object) and items (an object); why not, or "" when it is
inline std::string profileShapeError(const nlohmann::json& profile)
{
    if (!profile.is_object()) return "expected an object";
    for (const auto& [key, value] : profile.items())
        if (key != "layout" && key != "items") return "cannot override " + key;
    if (profile.contains("layout") && !profile["layout"].is_object()) return "layout must be an object";
    if (profile.contains("items") && !profile["items"].is_object()) return "items must be an object keyed by child id";
    return {};
}
// the source's children by id, in ids; why not, or "" when every id is once
inline std::string profileChildIds(const nlohmann::json& source, std::map<std::string, size_t>& ids)
{
    if (source.contains("children") && source["children"].is_array())
        for (size_t i = 0; i < source["children"].size(); ++i) {
            const auto& child = source["children"][i];
            if (!child.contains("id") || !child["id"].is_string()) continue;
            const std::string id = child["id"].get<std::string>();
            if (!ids.emplace(id, i).second) return "duplicate child id " + id;
        }
    return {};
}
// a profile's item patches: each a child's (by id), an object of geometry members only; why not, or "" when they are
inline std::string profileItemsError(const nlohmann::json& profile, const std::map<std::string, size_t>& ids)
{
    static const std::set<std::string> allowed{ "frame",  "frameItem", "x",          "y",     "basis",    "flex",   "min",   "max",        "align",     "margin",
                                                "aspect", "cell",      "importance", "yield", "minScale", "prefer", "place", "placements", "placement", "region" };
    if (profile.contains("items"))
        for (const auto& [id, patch] : profile["items"].items()) {
            if (!ids.contains(id)) return "unknown child id " + id;
            if (!patch.is_object()) return "item " + id + " must be an object";
            for (const auto& [key, value] : patch.items())
                if (!allowed.contains(key)) return "item " + id + " cannot override " + key;
        }
    return {};
}
// a checked profile merged into result: its layout over the layout, each item patch over its child
inline void mergeProfile(const nlohmann::json& profile, std::map<std::string, size_t>& ids, nlohmann::json& result)
{
    if (profile.contains("layout")) {
        if (!result.contains("layout") || !result["layout"].is_object()) result["layout"] = nlohmann::json::object();
        result["layout"].merge_patch(profile["layout"]);
    }
    if (profile.contains("items"))
        for (const auto& [id, patch] : profile["items"].items()) result["children"][ids[id]].merge_patch(patch);
}
}

// Profiles alter geometry only. Child order and identity, state, bindings and interaction remain authoritative.
inline bool applyProfile(const nlohmann::json& source, const std::string& name, nlohmann::json& result, std::string& error)
{
    using json = nlohmann::json;
    result = source;
    if (name.empty()) return true;
    const auto profiles = source.find("layoutProfiles");
    if (profiles == source.end() || !profiles->is_object() || !profiles->contains(name)) return true;
    const json& profile = (*profiles)[name];
    const auto fail = [&](const std::string& why) {
        error = "layout profile '" + name + "': " + why;
        result = source;
        return false;
    };
    if (const std::string why = detail::profileShapeError(profile); !why.empty()) return fail(why);
    std::map<std::string, size_t> ids;
    if (const std::string why = detail::profileChildIds(source, ids); !why.empty()) return fail(why);
    if (const std::string why = detail::profileItemsError(profile, ids); !why.empty()) return fail(why);
    detail::mergeProfile(profile, ids, result);
    result["__layoutProfile"] = name;
    return true;
}
}
