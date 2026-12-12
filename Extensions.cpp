#include "Extensions.h"
#include "ExtensionSpelling.h"
#include <algorithm>
#include <charconv>
#include <deque>
#include <set>

namespace ooidget::ext {
using json = nlohmann::json;

namespace {
// a member that is a string, else "" (absent, null or another type)
std::string text(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::vector<Dependency> dependencies(const json& j)
{
    std::vector<Dependency> out;
    if (j.is_array())
        for (const auto& d : j)
            if (d.is_object() && d.contains("name")) out.push_back({ text(d, "name"), text(d, "version") });
    return out;
}
bool parse(std::string_view v, int& major, int& minor)
{
    const auto dot = v.find('.');
    if (dot == std::string_view::npos) return false;
    const auto a = std::from_chars(v.data(), v.data() + dot, major), b = std::from_chars(v.data() + dot + 1, v.data() + v.size(), minor);
    return a.ec == std::errc() && a.ptr == v.data() + dot && b.ec == std::errc() && b.ptr == v.data() + v.size();
}
struct Entry {
    std::string name, version;
    std::vector<std::string> features;
};
Entry entryOf(const Definitions& defs, const json& e)
{
    if (e.is_string()) return { spelling(defs, e.get<std::string>()), {}, {} };
    Entry out{ spelling(defs, text(e, "name")), text(e, "version"), {} };
    if (e.contains("features") && e["features"].is_array())
        for (const auto& f : e["features"])
            if (f.is_string()) out.features.push_back(f.get<std::string>());
    return out;
}
}

Definitions definitionsFromJson(const json& j)
{
    Definitions out;
    if (!j.is_object()) return out;
    for (const auto& [name, d] : j.items()) {
        Definition def;
        if (d.contains("legacy") && d["legacy"].is_array())
            for (const auto& l : d["legacy"])
                if (l.is_string()) def.legacy.push_back(l.get<std::string>());
        def.needs = dependencies(d.value("requires", json::array()));
        def.enhances = dependencies(d.value("enhances", json::array()));
        if (d.contains("features") && d["features"].is_object())
            for (const auto& [f, deps] : d["features"].items())
                for (const auto& n : deps)
                    if (n.is_string()) def.features[f].push_back(n.get<std::string>());
        out[name] = std::move(def);
    }
    return out;
}

bool satisfies(std::string_view provided, std::string_view minimum)
{
    if (minimum.empty()) return true;
    int pm, pn, mm, mn;
    return parse(provided, pm, pn) && parse(minimum, mm, mn) && pm == mm && pn >= mn;
}

std::string spelling(const Definitions& defs, const std::string& name)
{
    if (defs.count(name)) return name;
    for (const auto& [n, d] : defs)
        if (std::find(d.legacy.begin(), d.legacy.end(), name) != d.legacy.end()) return n;
    return spelt(openSpellings(), name);
}

json Resolution::toJson() const
{
    json exts = json::object();
    for (const auto& [n, s] : extensions) exts[n] = { { "supported", s.supported }, { "required", s.required }, { "features", s.features } };
    return { { "refused", refused }, { "missing", missing }, { "extensions", exts } };
}

namespace {
// resolve's state: the document's extensions, used and required, closed over their requirements, and what the runtime supports
struct Resolver {
    const Definitions& defs;
    const Provided& runtime;
    using Constraints = std::map<std::string, std::set<std::string>>;
    Constraints minima, used, required;
    std::map<std::string, bool> memo;   // (supported, by name@minimum)

    // an extension's definition, or an empty one for an extension not defined
    const Definition& def(const std::string& n) const
    {
        static const Definition none;
        const auto it = defs.find(n);
        return it == defs.end() ? none : it->second;
    }
    // All explicit declarations constrain the same version, including aliases.
    void read(const json& document)
    {
        for (const std::string_view key : { "extensionsUsed", "extensionsRequired" }) {
            const auto list = document.find(key);
            if (list == document.end() || !list->is_array()) continue;
            for (const auto& item : *list) {
                const auto e = entryOf(defs, item);
                minima[e.name].insert(e.version);
                used[e.name].insert("");
                if (key == "extensionsRequired") required[e.name].insert(e.features.begin(), e.features.end());
            }
        }
    }
    // closure: an extension's requirements are used, and required when it is
    void close(Constraints& map, bool collectVersions) const
    {
        std::deque<std::string> queue;
        for (const auto& [n, e] : map) queue.push_back(n);
        while (!queue.empty()) {
            const std::string n = queue.front();
            queue.pop_front();
            for (const auto& r : def(n).needs) {
                auto [it, added] = map.try_emplace(r.name);
                if (added) queue.push_back(r.name);
                if (collectVersions) it->second.insert(r.version);
            }
        }
    }
    // support: provided at the minimum, and every requirement supported at the definition's minimum (seen: those being
    // checked, a cycle among them unsupported)
    bool supported(const std::string& n, const std::string& minimum, std::set<std::string>& seen)
    {
        const std::string key = n + "@" + minimum;
        if (const auto it = memo.find(key); it != memo.end()) return it->second;
        if (!seen.insert(n).second) return false;
        const auto p = runtime.find(n);
        bool ok = p != runtime.end() && satisfies(p->second, minimum);
        if (const auto it = minima.find(n); ok && it != minima.end()) ok = std::all_of(it->second.begin(), it->second.end(), [&](const auto& v) { return satisfies(p->second, v); });
        for (const auto& r : def(n).needs)
            if (ok) ok = supported(r.name, r.version, seen);
        seen.erase(n);
        memo[key] = ok;
        return ok;
    }
    bool supportedAt(const std::string& n, const std::string& minimum)
    {
        std::set<std::string> seen;
        return supported(n, minimum, seen);
    }
    // the minimum version of n that owner's definition requires or enhances, "" when it names none
    std::string minimumIn(const std::string& owner, const std::string& n) const
    {
        for (const auto* list : { &def(owner).needs, &def(owner).enhances })
            for (const auto& d : *list)
                if (d.name == n) return d.version;
        return std::string();
    }
    // a used extension's status: supported, required, and its features whose dependencies are all supported (sorted)
    Status status(const std::string& n, const std::set<std::string>& versions)
    {
        Status s;
        // A stricter optional consumer cannot disable another consumer's compatible link.
        s.supported = std::any_of(versions.begin(), versions.end(), [&](const auto& v) { return supportedAt(n, v); });
        s.required = required.count(n) > 0;
        if (s.supported)
            for (const auto& [f, deps] : def(n).features)
                if (std::all_of(deps.begin(), deps.end(), [&](const std::string& d) { return supportedAt(d, minimumIn(n, d)); })) s.features.push_back(f);
        std::sort(s.features.begin(), s.features.end());
        return s;
    }
};
// what out leaves missing: each required extension not supported, and each required feature of a supported one not
// supported (sorted)
void missingOf(const Resolver::Constraints& required, Resolution& out)
{
    for (const auto& [n, features] : required) {
        const Status& s = out.extensions[n];
        if (!s.supported) out.missing.push_back(n);
        else
            for (const auto& f : features)
                if (std::find(s.features.begin(), s.features.end(), f) == s.features.end()) out.missing.push_back(f);
    }
    std::sort(out.missing.begin(), out.missing.end());
}
}

Resolution resolve(const Definitions& defs, const Provided& runtime, const json& document)
{
    Resolver r{ defs, runtime, {}, {}, {}, {} };
    r.read(document);
    r.close(r.used, true);
    r.close(r.required, false);
    Resolution out;
    for (const auto& [n, e] : r.used) out.extensions[n] = r.status(n, e);
    missingOf(r.required, out);
    out.refused = !out.missing.empty();
    return out;
}

json respell(const Definitions& defs, json document)
{
    Spellings s = openSpellings();
    for (const auto& [n, d] : defs)
        for (const auto& old : d.legacy) s[old] = n;
    return respelt(s, std::move(document));
}

}
