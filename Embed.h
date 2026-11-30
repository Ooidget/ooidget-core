#pragma once
// A widget embedded by a host through the C API (include/ooidget.h natively, wasm/Wasm.cpp on the page): a document read
// once (Bundle), its root component, the host's tokens and themes, and interface.md's methods - the part both hosts share.
// What a frame becomes is the host's: the draw list natively (CApi.cpp), the page's SVG changes on the web.
#include "Bundle.h"
#include "Core.h"
#include "WidgetScript.h"
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ooidget {

struct Embed : Core {
    using json = nlohmann::json;
    std::shared_ptr<Bundle> bundle;
    std::string root;
    json hostTokens;
    std::vector<std::string> activeThemes;
    std::string pasted;   // (a paste's text, while editCommand("paste") reads the clipboard)
    std::string copied;   // (a copy's text - an edit's, a selection's -, until the host takes it for its clipboard)

    Embed()
    {
        clipboardGet = [this] { return pasted; };
        clipboardSet = [this](const std::string& text) { copied = text; };
    }

    void adopt(std::shared_ptr<Bundle> b, std::string rootName)
    {
        forget();   // release old handlers while their bundle and callbacks still exist
        bundle = std::move(b);
        root = std::move(rootName);
        styles = bundle->styles;
        applyTokenSets();
        behaviourOf = bundle->behaviourOf();
    }
    const json* widget(const std::string& n) const { return bundle ? bundle->widget(n) : nullptr; }
    Resolve resolver() const
    {
        return [this](const std::string& n) { return widget(n); };
    }
    void applyTokenSets()
    {
        if (bundle) tokens = bundle->tokensFor(activeThemes, hostTokens);
    }

    // ({ tokens?, themes? }: what it changes, the rest kept)
    void setTokens(const json& in)
    {
        if (!in.is_object()) return;
        tokensChanging();
        if (in.contains("tokens")) hostTokens = in["tokens"];
        if (in.contains("themes")) activeThemes = in["themes"].get<std::vector<std::string>>();
        applyTokenSets();
    }

    bool paste(const std::string& text, double t)
    {
        pasted = text;
        const bool r = editCommand("paste", t);
        pasted.clear();
        return r;
    }

    // interface.md's method on the root: { fn } or { source } as its component has it, else the handler of that name
    bool method(const std::string& name, const json& args, double t)
    {
        const json comp = bundle->components.value(root, json::object()), m = comp.value("interface", json::object()).value("methods", json::object()).value(name, json::object());
        if (m.contains("fn")) {
            json form = comp;
            form["widget"] = { { "interaction", { { "fn", m["fn"] } } } };
            const json w = runtimeWidget(form, root, bundle->moduleOf(), bundle->moduleNames());
            std::string pre;
            for (const auto& l : w.value("__modules", json::array())) pre += l.get<std::string>() + "\n";
            return callMethod(pre, w["interaction"].get<std::string>(), {}, args, t);
        }
        return callMethod({}, m.value("source", std::string()), name, args, t);
    }

    // findAll as both hosts give it: [{ view, box: [x, y, w, h] }]
    json found(const std::string& key) const
    {
        json out = json::array();
        for (const auto& [view, box] : findViews(key)) out.push_back({ { "view", view }, { "box", { box.x, box.y, box.w, box.h } } });
        return out;
    }

    // the root's draw list for a frame, in the spec's form (draw-list.md)
    json list(float w, float h, float zoom, float scale, double now)
    {
        const json* def = widget(root);
        if (!def) return json::object();
        return toJson(frame(*def, { 0, 0, w, h }, resolver(), zoom, scale, now));
    }
};

// the faces a document names, with their files: its "fonts" (document.md) and any layer's or run's "fontFile" - [{ family, src, weight? }]
inline nlohmann::json facesOf(const nlohmann::json& doc)
{
    using json = nlohmann::json;
    json out = json::array();
    std::set<std::string> seen;
    const auto put = [&](const std::string& family, const std::string& src, const json& weight) {
        if (family.empty() || src.empty() || !seen.insert(family + "|" + src).second) return;
        json f = { { "family", family }, { "src", src } };
        if (!weight.is_null()) f["weight"] = weight;
        out.push_back(f);
    };
    for (const auto& f : doc.value("fonts", json::array()))
        if (f.is_object()) put(f.value("family", std::string()), f.value("src", std::string()), f.value("weight", json()));
    std::function<void(const json&)> walk = [&](const json& j) {
        if (j.is_object()) {
            if (j.contains("fontFile") && j["fontFile"].is_string() && j.contains("font") && j["font"].is_string())
                put(FontOutlines::firstFamily(j["font"].get<std::string>()), j["fontFile"].get<std::string>(), json());
            for (const auto& [k, v] : j.items()) walk(v);
        } else if (j.is_array())
            for (const auto& v : j) walk(v);
    };
    walk(doc.value("components", json::object()));
    return out;
}

}
