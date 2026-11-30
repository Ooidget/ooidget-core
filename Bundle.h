#pragma once
// A document as read - { components, modules, styles, tokens | tokenFile } - shared by the widgets drawn from it: what the web's
// core (wasm/Wasm.cpp) reads, and the perf benches read natively, so both draw the same page. A component's runtime form is
// made when first drawn: most of a big bundle never is.
#include "ComponentResolve.h"
#include "Core.h"
#include "TokenResolve.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace ooidget {

struct Bundle {
    using json = nlohmann::json;
    json components = json::object(), modules = json::object(), styles = json::object(), plainTokens = json::object(), tokenFile;
    json assets = json::object();   // (document.md: asset contents by name, as data: URLs)
    std::vector<std::string> tokenSetsWritten;   // (the token file's sets in the order its text has them: json sorts members by name)
    std::map<std::string, json> runtime;

    // text: the document as written, for the order of its token sets (none: by name)
    explicit Bundle(json in, const std::string& text = {})
    {
        if (const auto c = in.find("components"); c != in.end()) components = ooidget_ui::resolveComponents(*c).components;
        const auto take = [&](const char* key, json& to) {
            if (const auto v = in.find(key); v != in.end()) to = std::move(*v);
        };
        take("modules", modules);
        take("assets", assets);
        take("styles", styles);
        take("tokens", plainTokens);
        take("tokenFile", tokenFile);
        if (!modules.is_object()) modules = json::object();
        // (a component's own module - its "module", as a project's name.js is packed beside its name.json - found by its name too, as
        // another's import reaches it: controls/zones; one the bundle's modules name as well is theirs)
        for (const auto& [n, c] : components.items())
            if (c.is_object() && c.contains("module") && c["module"].is_string() && !modules.contains(n)) modules[n] = c["module"];
        const bool given = !tokenFile.is_null();
        if (plainTokens.contains("$themes")) {
            tokenFile = std::move(plainTokens);
            plainTokens = json::object();
            tokenSetsWritten = ooidget_ui::writtenKeys(text, "tokens");
        }   // (a file with themes given as its tokens)
        else if (w3c(plainTokens)) {   // (one W3C file - groups, $value - as one set, resolved; a flat map's composite value, a shadow's members, is no file)
            tokenFile = json{ { "tokens", std::move(plainTokens) } };
            plainTokens = json::object();
        } else if (given && !text.empty()) tokenSetsWritten = ooidget_ui::writtenKeys(text, "tokenFile");
    }
    // a W3C token file's tree: a token - an object with $value - in it, at any depth
    static bool w3c(const json& v)
    {
        return v.is_object() && (v.contains("$value") || std::any_of(v.begin(), v.end(), [](const json& x) { return w3c(x); }));
    }
    std::vector<std::string> moduleNames() const
    {
        std::vector<std::string> names;
        for (const auto& [n, m] : modules.items()) names.push_back(n);
        return names;
    }
    Core::ModuleOf moduleOf() const
    {
        return [this](const std::string& asked) {   // (by the name the runtime gives it: its folder's prefix and any extension off)
            std::string n = asked;
            if (n.rfind("components/", 0) == 0) n = n.substr(11);
            if (const size_t q = n.find('?'); q != std::string::npos) n.resize(q);
            if (n.size() > 3 && n.compare(n.size() - 3, 3, ".js") == 0) n.resize(n.size() - 3);
            if (modules.contains(n)) return modules[n].get<std::string>();
            for (const auto& [k, v] : modules.items())   // (a relative import out of its folder, ../../lib/controls/scale: the module whose name ends it)
                if (n.size() > k.size() && n[n.size() - k.size() - 1] == '/' && n.compare(n.size() - k.size(), k.size(), k) == 0) return v.get<std::string>();
            return std::string();
        };
    }
    const json* widget(const std::string& n)   // (one baked, flat or raster: the page's to draw)
    {
        if (const auto it = runtime.find(n); it != runtime.end()) return &it->second;
        const auto c = components.find(n);
        if (c == components.end() || !c->contains("widget")) return nullptr;
        return &runtime.emplace(n, Core::runtimeWidget(*c, n, moduleOf(), moduleNames())).first->second;
    }
    // a component's shared interaction by its name, as Core::behaviourOf asks
    std::function<std::string(const std::string&)> behaviourOf() const
    {
        return [this](const std::string& n) {
            const auto c = components.find(n);
            return c != components.end() ? Core::sharedInteraction(*c) : std::string();
        };
    }
    // the tokens the active themes pick (the file's $themes; none given: its own active ones, else every set; in $metadata.tokenSetOrder's
    // order, else the file's), the host's over them, all resolved
    json tokensFor(const std::vector<std::string>& activeThemes, const json& hostTokens) const
    {
        json tokens = plainTokens;
        if (tokenFile.is_null() && hostTokens.is_null()) return tokens;
        json file = tokenFile.is_null() ? json::object() : tokenFile;
        std::vector<std::string> sets = ooidget_ui::themeSets(file, activeThemes, tokenSetsWritten);
        if (!hostTokens.is_null()) {
            file["host tokens"] = hostTokens;
            sets.push_back("host tokens");
        }
        tokens.merge_patch(ooidget_ui::resolveTokens(file, sets).values);
        return tokens;
    }
};

}
