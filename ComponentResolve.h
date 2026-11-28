// Inheritance between components, resolved ahead of running: a pure step on the data, so every runtime draws the same plain
// component (ooidget.org's components proposal). In a component's "widget":
//   "extends": "parent"       one parent, a component's name; a cycle or a missing parent is an error
//   "state", "settings"       merged key by key, the child winning
//   "layers"                  a layer named as a parent's replaces it in the parent's place; the others are added on top
//   "behaviours"              the parent's, then the child's; one with the same "use" replaces it in its place
//   anything else             the child's, or else the parent's
//   "with": { name: value }   the parent as a template: its ${name} placeholders filled in before the merge, in every string
//                             and every key. A string that is only "${name}" becomes the value itself (a number stays a
//                             number); inside a longer string the value is spelled out. A name "with" doesn't give stays as
//                             written. One template so serves each slot of a repeated part (a part A, B and C) at no
//                             cost while running.
// A widget without "extends" comes through as it is, and no resolved widget has the key (nor "with").
//
// Then "behaviours": [{ "use": unit, ...settings }]: a list, resolved into one "interaction", the plain source every runtime
// already runs, so none has to know the list. A unit is a component with no drawing:
//   "interaction"             a factory, (settings) => ({ press, click, key, ... }), written once ("behaviour" read too)
//   "provides"                what it needs of the widget ({ "focusable": true }), merged under it, the widget winning
// The units run in the list's order, then the component's own "interaction" or "behaviour". On an event each one's handler runs,
// their patches merged, a later one winning a key both set. `this` in a handler is the composed behaviour: a unit raises an
// event of its own (this.activate?.(s, ui)) and every unit and the component hear it. A unit missing is an error.
#pragma once
#include "ExtensionSpelling.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace ooidget_ui {

struct ResolvedComponents {
    nlohmann::json components;   // (as given, each with its parents merged in; one in error left as written)
    std::vector<std::string> errors;   // (one line for each component in error)
};

namespace resolve_detail {
using nlohmann::json;

// Replaces the entry of `into` whose `key` equals that of `add`, or else adds `add` on top. An entry without the key is added.
inline void mergeByKey(json& into, const json& add, const char* key)
{
    const auto same = [&](const json& x) { return x.is_object() && add.is_object() && add.contains(key) && x.value(key, json()) == add[key]; };
    const auto at = std::find_if(into.begin(), into.end(), same);
    if (at != into.end()) *at = add;
    else into.push_back(add);
}

// A template's text with its ${name} placeholders filled from `with`
inline std::string fillText(std::string text, const json& with)
{
    for (std::size_t at = text.find("${"); at != std::string::npos; at = text.find("${", at)) {
        const std::size_t end = text.find('}', at + 2);
        if (end == std::string::npos) break;
        const auto value = with.find(text.substr(at + 2, end - at - 2));
        if (value == with.end()) {
            at = end + 1;
            continue;
        }
        const std::string spelled = value->is_string() ? value->get<std::string>() : value->dump();
        text.replace(at, end - at + 1, spelled);
        at += spelled.size();
    }
    return text;
}
inline json fill(const json& v, const json& with)
{
    if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        if (s.size() > 3 && s.rfind("${", 0) == 0 && s.back() == '}' && s.find('}') == s.size() - 1)
            if (const auto value = with.find(s.substr(2, s.size() - 3)); value != with.end()) return *value;
        return s.find("${") == std::string::npos ? v : json(fillText(s, with));
    }
    if (v.is_array()) {
        json out = json::array();
        for (const auto& e : v) out.push_back(fill(e, with));
        return out;
    }
    if (v.is_object()) {
        json out = json::object();
        for (const auto& [k, e] : v.items()) out[k.find("${") == std::string::npos ? k : fillText(k, with)] = fill(e, with);
        return out;
    }
    return v;
}

inline json mergeWidget(const json& parent, const json& child)
{
    json out = parent;
    for (const auto& [k, v] : child.items()) {
        const bool list = k == "layers" || k == "behaviours", map = k == "state" || k == "settings";
        if (list && v.is_array() && out.value(k, json()).is_array()) {
            for (const auto& e : v) mergeByKey(out[k], e, k == "layers" ? "name" : "use");
        } else if (map && v.is_object() && out.value(k, json()).is_object()) out[k].update(v);
        else out[k] = v;
    }
    out.erase("extends");
    return out;
}

struct Resolver {
    const json& all;
    std::map<std::string, json> done;   // (each component's widget, resolved)
    std::vector<std::string> path;   // (the components being resolved: a cycle returns to one of them)

    // The widget of `name` with its parents merged in; throws on the first error on the way up.
    const json& widget(const std::string& name)
    {
        if (const auto it = done.find(name); it != done.end()) return it->second;
        if (std::find(path.begin(), path.end(), name) != path.end()) throw std::runtime_error("extends cycle at \"" + name + "\"");
        const auto c = all.find(name);
        if (c == all.end() || !c->is_object() || !c->contains("widget")) throw std::runtime_error("extends \"" + name + "\", which is not a widget here");
        const json& own = (*c)["widget"];
        const auto parent = own.find("extends");
        if (parent == own.end()) return done[name] = own;
        if (!parent->is_string()) throw std::runtime_error("\"extends\" is not a name");
        const auto with = own.find("with");
        if (with != own.end() && !with->is_object()) throw std::runtime_error("\"with\" is not an object of names");
        path.push_back(name);
        json merged;
        try {
            const json& base = widget(parent->get<std::string>());
            merged = with == own.end() ? mergeWidget(base, own) : mergeWidget(fill(base, *with), own);
        } catch (...) {
            path.pop_back();
            throw;
        }
        path.pop_back();
        merged.erase("with");
        return done[name] = std::move(merged);
    }
};

// The unit `e` names: thrown if there is none; its factory called with the settings, as source.
inline const json& unitOf(const json& all, const json& e)
{
    if (!e.is_object() || !e.contains("use") || !e["use"].is_string()) throw std::runtime_error("a behaviour without \"use\"");
    const std::string name = e["use"].get<std::string>();
    const auto c = all.find(name);
    if (c == all.end() || !c->is_object() || c->contains("widget") || !(c->contains("interaction") || c->contains("behaviour")))
        throw std::runtime_error("uses behaviour \"" + name + "\", which is not a unit here");
    return *c;
}
inline std::string unitSource(const json& unit, const json& use)
{
    json settings = use;
    settings.erase("use");
    return "((" + unit.value("interaction", unit.value("behaviour", std::string())) + "\n)(" + settings.dump() + "))";
}

// The widget's list and its own behaviour as one source; what the units provide under it.
inline json composeBehaviours(const json& all, json w)
{
    const json list = w["behaviours"];
    if (!list.is_array()) throw std::runtime_error("\"behaviours\" is not a list");
    std::string objs;
    json provided = json::object();
    for (const auto& e : list) {
        const json& unit = unitOf(all, e);
        objs += unitSource(unit, e) + ",";
        if (unit.contains("provides")) provided = mergeWidget(provided, unit["provides"]);
    }
    const char* ownKey = w.contains("interaction") ? "interaction" : "behaviour";
    if (w.contains(ownKey)) {
        const json& own = w[ownKey];
        objs += own.is_string() ? "(" + own.get<std::string>() + "\n)," : unitSource(unitOf(all, own), own) + ",";
    }
    w.erase("behaviours");
    w.erase("behaviour");
    w["interaction"] = "((objs) => { const out = {};"
                       " for (const name of new Set(objs.flatMap(o => Object.keys(o)))) {"
                       "   const hs = objs.map(o => o[name]).filter(h => typeof h === 'function');"
                       "   out[name] = (...args) => { let r; for (const h of hs) { const p = h.apply(out, args); if (p && typeof p === 'object') r = Object.assign(r || {}, p) } return r } }"
                       " return out })([" +
                       objs + "])";
    return mergeWidget(provided, w);
}
}   // namespace resolve_detail

// (each file read with its extensions in their current spelling: a legacy one read as the new)
inline ResolvedComponents resolveComponents(const nlohmann::json& read)
{
    const nlohmann::json components = ooidget::ext::respelt(ooidget::ext::openSpellings(), read);
    ResolvedComponents out{ components, {} };
    resolve_detail::Resolver r{ components, {}, {} };
    for (const auto& [name, c] : components.items()) {
        if (!c.is_object() || !c.contains("widget") || !c["widget"].is_object() || !(c["widget"].contains("extends") || c["widget"].contains("behaviours"))) continue;
        try {
            nlohmann::json w = r.widget(name);
            if (w.contains("behaviours")) w = resolve_detail::composeBehaviours(components, std::move(w));
            out.components[name]["widget"] = std::move(w);
        } catch (const std::exception& e) {
            out.errors.push_back(name + ": " + e.what());
        }
    }
    return out;
}

}   // namespace ooidget_ui
