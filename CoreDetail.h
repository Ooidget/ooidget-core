#pragma once
#include "Corners.h"
#include "DrawList.h"
#include "Layout.h"
// The core's own: a definition's expressions compiled. What a renderer shares with it - values
// read as JS reads them, hashes, an SVG fragment's texts, an outline's geometry - is public (namespace ooidget::render, seen
// here as the core's own): RenderValues.h, SvgTexts.h, SvgUses.h, Outline.h. Internal: no part of the core's interface.
#include "Motion.h"
#include "OoidgetExpr.h"
#include "Outline.h"
#include "Rect.h"
#include "RenderValues.h"
#include "SvgTexts.h"
#include "SvgUses.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <numbers>

namespace ooidget::detail {
using json = nlohmann::json;
namespace wexpr = ooidget_ui::wexpr;
namespace motion = ooidget_ui::motion;
using namespace render;
// each <defs> of the fragments but the i-th: on the web a widget's layers are one document, an id defined by one
// layer seen by another (a pattern one layer defines, the next fills with)
inline std::string otherDefs(const json& frags, size_t i)
{
    std::string o;
    for (size_t j = 0; j < frags.size(); ++j)
        if (j != i && frags[j].is_string()) {
            const std::string& f = frags[j].get_ref<const std::string&>();
            for (size_t a = f.find("<defs"); a != std::string::npos; a = f.find("<defs", a)) {
                const size_t e = f.find("</defs>", a);
                if (e == std::string::npos) break;
                o += f.substr(a, e + 7 - a);
                a = e + 7;
            }
        }
    return o;
}

// a definition's layer expressions compiled (OoidgetExpr): when, text (or each run's), boxExpr, opacityExpr, pathExpr,
// svgExpr - ok when every one of them compiled, so a node's view needs no script call
// (what the compiler left to the script - to see what it lacks). One set for the process, shared by every Core on every thread,
// so each access holds the lock; a copy is returned, never the set.
class UncompiledSources {
public:
    void add(const std::string& src)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        sources_.insert(src);
    }
    std::vector<std::string> list() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return { sources_.begin(), sources_.end() };
    }

private:
    mutable std::mutex mutex_;
    std::set<std::string> sources_;
};
inline UncompiledSources& uncompiledSources()
{
    static UncompiledSources s;
    return s;
}
struct LayerExprs {
    std::shared_ptr<const wexpr::Fn> when, text, box, opacity, path, svg;
    std::vector<std::shared_ptr<const wexpr::Fn>> runs;
    std::vector<std::pair<json::json_pointer, std::shared_ptr<const wexpr::Fn>>> props;   // (props: any other property computed - nameExpr)
    const wexpr::Reads* pathReads = nullptr;
    mutable uint64_t pathKey = 0;
    mutable json pathMade;
};   // (an outline of the state alone: made again only when a key it reads changes)
// Any property may be an expression (the spec's nameExpr): wherever a layer - or anything in it, an effect, a gradient - has a key
// "nameExpr", its value is computed and stands for "name". The layer's own pathExpr, opacityExpr, boxExpr and svgExpr keep their
// handling. Each such key's place (a JSON pointer to "name") and its source - as the web runtime's exprProps finds them
// whether a key is one of the expressions a layer handles itself
inline bool ownLayerExpr(const std::string& k) { return k == "pathExpr" || k == "opacityExpr" || k == "boxExpr" || k == "svgExpr"; }
// exprProps' walk through o, at its pointer `at` (top: o the layer itself), each such key found into out
inline void exprPropsIn(const json& o, const std::string& at, bool top, std::vector<std::pair<std::string, std::string>>& out)
{
    if (o.is_array()) {
        for (size_t i = 0; i < o.size(); ++i) exprPropsIn(o[i], at + "/" + std::to_string(i), false, out);
        return;
    }
    if (!o.is_object()) return;
    for (const auto& [k, v] : o.items()) {
        const bool own = top && ownLayerExpr(k);
        if (k.size() > 4 && k.compare(k.size() - 4, 4, "Expr") == 0 && v.is_string() && !own) out.push_back({ at + "/" + k.substr(0, k.size() - 4), v.get<std::string>() });
        else if ((v.is_object() || v.is_array()) && k != "runs" && k != "input") exprPropsIn(v, at + "/" + k, false, out);
    }
}
inline std::vector<std::pair<std::string, std::string>> exprProps(const json& layer)
{
    std::vector<std::pair<std::string, std::string>> out;
    exprPropsIn(layer, "", true, out);
    return out;
}
// which of ui a piece of a definition reads, found in its sources: ui.name as words; ui whole, or by a computed name, is all of it
enum UiReads : uint32_t {
    UiHover = 1,
    UiDown = 2,
    UiFocus = 4,
    UiFocused = 8,
    UiFocusVisible = 16,
    UiRegion = 32,
    UiShift = 64,
    UiCtrl = 128,
    UiAlt = 256,
    UiButton = 512,
    UiPointer = 1024,
    UiSize = 2048,
    UiItem = 4096,
    UiRootPointer = 8192,
    UiRootBox = 16384,
    UiAll = 0xffffffffu
};
inline uint32_t uiReadsOfSource(const std::string& src)
{
    static const std::map<std::string, uint32_t, std::less<>> names{
        { "hover", UiHover },      { "down", UiDown },   { "focus", UiFocus }, { "editing", UiFocus },     { "focused", UiFocused },   { "focusVisible", UiFocusVisible },
        { "region", UiRegion },    { "shift", UiShift }, { "ctrl", UiCtrl },   { "alt", UiAlt },           { "button", UiButton },     { "px", UiPointer },
        { "py", UiPointer },       { "x", UiPointer },   { "y", UiPointer },   { "rootX", UiRootPointer }, { "rootY", UiRootPointer }, { "rootBox", UiRootBox },
        { "rootSize", UiRootBox }, { "w", UiSize },      { "h", UiSize },      { "contentW", UiSize },     { "contentH", UiSize },     { "item", UiItem }
    };
    const auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '$'; };
    uint32_t out = 0;
    for (size_t at = src.find("ui"); at != std::string::npos; at = src.find("ui", at + 2)) {
        if ((at && (word(src[at - 1]) || src[at - 1] == '.')) || (at + 2 < src.size() && word(src[at + 2]))) continue;
        size_t k = at + 2;
        if (src.compare(k, 2, "?.") == 0) k += 2;
        else if (k < src.size() && src[k] == '.') ++k;
        else return UiAll;
        size_t e = k;
        while (e < src.size() && word(src[e])) ++e;
        const auto it = names.find(std::string_view(src).substr(k, e - k));
        if (it == names.end()) return UiAll;
        out |= it->second;
    }
    return out;
}
inline uint32_t uiReadsOf(const json& j)
{
    if (j.is_string()) return uiReadsOfSource(j.get_ref<const std::string&>());
    uint32_t out = 0;
    if (j.is_object() || j.is_array())
        for (const auto& v : j) out |= uiReadsOf(v);
    return out;
}
struct DefExprs {
    bool ok = true;
    std::vector<LayerExprs> layers;
    float margin = 8;
    bool keepable = true, dynamicEffectReach = false;
    std::set<std::string> reads;
    bool readsAll = false;   // (the state keys its layers read - all: unknown, every one)
    uint32_t uiLayers = 0, uiAside = 0;   // (what its layers read of ui; what its motions and light do)
    bool placeWatched = false;   // (all its layers read of ui, its script's __view reads: that says whether where it is was read)
};
struct DefExprsHolder { DefExprs d; };
// how far a layer's fixed box reaches past its component's size, in its units, on any side (0 inside it, or with no fixed box)
inline float boxPast(const json& layer, const json& def)
{
    const auto b = layer.find("box");
    const auto s = def.find("size");
    if (b == layer.end() || !b->is_array() || b->size() != 4 || s == def.end() || !s->is_array() || s->size() != 2) return 0;
    for (const auto& v : *b)
        if (!v.is_number()) return 0;
    if (!(*s)[0].is_number() || !(*s)[1].is_number()) return 0;
    const float x = (*b)[0].get<float>(), y = (*b)[1].get<float>(), w = (*b)[2].get<float>(), h = (*b)[3].get<float>();
    return std::max({ 0.f, -x, -y, x + w - (*s)[0].get<float>(), y + h - (*s)[1].get<float>() });
}
// compileDef's stages, over what the definition has compiled to and read so far
struct DefCompiler {
    DefExprs d;

    // a source the compiler left to the script: the definition not compiled, reading all of the state
    void uncompiled(const std::string& src)
    {
        d.ok = false;
        d.readsAll = true;
        uncompiledSources().add(src);
    }
    // the state keys a compiled source reads
    void addReads(const std::string& src)
    {
        if (const auto* r = wexpr::readsOf(src)) {
            if (r->all) d.readsAll = true;
            d.reads.insert(r->keys.begin(), r->keys.end());
        }
    }
    // the state keys a formula reads - all of it when they are not known
    void addReadsOrAll(const std::string& src)
    {
        const auto* r = wexpr::readsOf(src);
        if (!r || r->all) d.readsAll = true;
        else d.reads.insert(r->keys.begin(), r->keys.end());
    }
    // the expression at l's key k (when it has one) compiled into out
    void one(const json& l, const char* k, std::shared_ptr<const wexpr::Fn>& out)
    {
        if (!l.contains(k)) return;
        if (!l[k].is_string()) {
            d.ok = false;
            return;
        }
        out = wexpr::cached(l[k].get<std::string>());
        if (!out) {
            uncompiled(l[k].get<std::string>());
            return;
        }
        addReads(l[k].get<std::string>());
    }
    // (what else a layer reads: "$key" colours and props, an edge formula's or a gradient fn's state - the script's, so all)
    void refs(const json& j)
    {
        if (j.is_string()) {
            const auto& v = j.get_ref<const std::string&>();
            if (v.size() > 1 && v[0] == '$') d.reads.insert(v.substr(1));
        } else if (j.is_array() || j.is_object())
            for (const auto& x : j) refs(x);
    }
    // what a layer's formulas read: its rotation's, its anchored box's computed edges', an edge's or a gradient fn's (all)
    void formulaReads(const json& l)
    {
        if (const auto turn = l.find("rotate"); turn != l.end() && turn->is_string()) addReadsOrAll(turn->get_ref<const std::string&>());
        if (const auto f = l.find("frame"); f != l.end() && f->is_object())   // (an anchored box's computed edges: what they read)
            for (const auto& v : *f)
                if (v.is_string()) addReadsOrAll(v.get_ref<const std::string&>());
        if (l.contains("edge") || l.contains("pathExpr")) d.readsAll = true;
        for (const auto& ef : l.value("effects", json::array()))
            for (const char* g : { "conic", "radial", "linear" })
                if (ef.contains(g) && ef[g].contains("fn")) d.readsAll = true;
    }
    // what a layer the host or the state draws reads, and whether it can be kept
    void drawnReads(const json& l)
    {
        if (l.contains("slot")) d.keepable = false;   // (the host's drawing: live)
        if (l.contains("paint")) {
            d.readsAll = true;
            d.keepable = false;
        }   // (a painter reads what state it will; its pixels its own, kept by it - not in a kept picture)
        if (l.contains("primitive")) {
            d.readsAll = true;
            d.keepable = false;
        }   // (the host's too, reading what state it will: live, drawn straight - not into a kept picture at another sub-pixel origin)
        if (l.contains("image") && l["image"].is_string() && l["image"].get_ref<const std::string&>().rfind("$", 0) == 0) d.readsAll = true;   // (its picture the state's)
        if (l.contains("image") && l.contains("frameBy") && l["frameBy"].is_string()) d.reads.insert(l["frameBy"].get<std::string>());   // (a filmstrip's frame: its key's)
    }
    // the state members an input reads by name, none of them in an expression: its view's scroll and height, a place given
    // and told - and, a place given, whether it is disabled -, and what its decorate function is given
    void inputReads(const json& l)
    {
        const auto in = l.find("input");
        if (in == l.end() || !in->is_object()) return;
        for (const char* k : { "scroll", "contentHeight", "goTo", "place", "decorateData" })
            if (const auto name = in->find(k); name != in->end() && name->is_string()) d.reads.insert(name->get<std::string>());
        if (in->contains("goTo")) d.reads.insert("disabled");
    }
    // (how far the layer's own box goes past the component's - a pill a button shares with the next: its kept picture holds it)
    void margin(const json& l, const json& def)
    {
        const float past = boxPast(l, def);
        d.margin = std::max(d.margin, 4 + past);
        for (const auto& ef : l.value("effects", json::array())) {   // (bound numeric effects have their reach resolved with the draw ops)
            const auto amount = [&](const char* key) {
                const auto value = ef.find(key);
                if (value == ef.end()) return 0.f;
                if (value->is_number()) return value->get<float>();
                d.dynamicEffectReach = true;
                return 0.f;
            };
            d.margin =
                std::max(d.margin, 4 + past + amount("blur") * 1.5f + std::abs(amount("spread")) + std::abs(amount("x")) + std::abs(amount("y")) + std::abs(amount("distance")) + amount("width"));
        }
    }
    // a layer's own expressions compiled, its other computed properties, its text's (or each run's)
    LayerExprs layerExprs(const json& l)
    {
        LayerExprs e;
        one(l, "when", e.when);
        one(l, "boxExpr", e.box);
        one(l, "opacityExpr", e.opacity);
        one(l, "pathExpr", e.path);
        one(l, "svgExpr", e.svg);
        if (e.path)
            if (const auto* r = wexpr::readsOf(l["pathExpr"].get<std::string>()); r && !r->all && !r->others) e.pathReads = r;
        for (const auto& [at, src] : exprProps(l)) {   // (any other property computed)
            auto f = wexpr::cached(src);
            if (!f) {
                uncompiled(src);
                continue;
            }
            addReads(src);
            e.props.push_back({ json::json_pointer(at), f });
        }
        if (l.contains("runs"))
            for (const auto& r : l["runs"]) {
                std::shared_ptr<const wexpr::Fn> f;
                if (r.contains("text")) { one(r, "text", f); }
                e.runs.push_back(f);
            }
        else one(l, "text", e.text);
        return e;
    }
};
// (a layer something other than its view evaluates with ui: the host's, a painter's, another component's, an input's)
inline bool readsUiAside(const json& layer)
{
    static constexpr std::array keys{ "paint", "primitive", "slot", "use", "kind", "input", "edge", "frame", "rotate" };
    return std::any_of(keys.begin(), keys.end(), [&](const char* k) { return layer.contains(k); });
}
inline DefExprs compileDef(const json& def)
{
    DefCompiler c;
    const json& ls = def.contains("layers") ? def["layers"] : json::array();
    c.d.uiLayers = uiReadsOf(ls);
    c.d.placeWatched = std::none_of(ls.begin(), ls.end(), readsUiAside);
    for (const char* k : { "motions", "motion", "light" })
        if (const auto it = def.find(k); it != def.end()) c.d.uiAside |= uiReadsOf(*it);
    for (const auto& l : ls) {
        c.refs(l);
        c.formulaReads(l);
        c.drawnReads(l);
        c.inputReads(l);
        c.margin(l, def);
        c.d.layers.push_back(c.layerExprs(l));
    }
    return std::move(c.d);
}
// an expression's value as a view's text: null and undefined none
inline std::string viewString(const wexpr::Val& v) { return v.k == wexpr::Val::Null || v.k == wexpr::Val::Undef ? std::string() : v.toString(); }
// a layer's text in the view: each run's, or its own, or none
inline json viewText(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (!e.runs.empty()) {
        json rs = json::array();
        for (const auto& f : e.runs) {
            if (!f) {
                rs.push_back("");
                continue;
            }
            rs.push_back(viewString((*f)(sc)));
        }
        return rs;
    }
    if (e.text) return viewString((*e.text)(sc));
    return "";
}
// a layer's outline in the view - one of the state alone made again only when a key it reads changes
inline json viewPath(const LayerExprs& e, const json& s, const wexpr::Scope& sc)
{
    if (!e.pathReads) return e.path ? json((*e.path)(sc).toString()) : json();
    uint64_t key = kHashSeed;
    for (const auto& k : e.pathReads->keys) {
        const auto it = s.find(k);
        key = it != s.end() ? hashJson(*it, key) : hashMix(key, 7);
    }
    if (!key) key = 1;
    if (e.pathKey != key) {
        e.pathMade = (*e.path)(sc).toString();
        e.pathKey = key;
    }
    return e.pathMade;
}
// a layer's computed box in the view: [x, y, w, h], else none
inline json viewBox(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (!e.box) return json();
    const auto v = (*e.box)(sc);
    json b = v.toJson();
    return b.is_array() && b.size() == 4 ? b : json();
}
// a layer's other computed properties in the view: [pointer, value] for each that has a value; none when it has none
inline json viewProps(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (e.props.empty()) return json();
    json ps = json::array();
    for (const auto& [at, f] : e.props) {
        const auto v = (*f)(sc);
        if (v.k != wexpr::Val::Undef) ps.push_back(json::array({ at.to_string(), v.toJson() }));
    }
    return ps;
}
// the view __view makes in the script - { show, text, path, svg, box, opacity } - made here from the compiled expressions
inline json nativeView(const DefExprs& d, const json& s, const json& u, const json& m)
{
    const wexpr::Scope sc{ &s, &u, &m };
    json show = json::array(), text = json::array(), path = json::array(), svg = json::array(), box = json::array(), opac = json::array(), props = json::array();
    for (const auto& e : d.layers) {
        show.push_back(e.when ? (*e.when)(sc).truthy() : true);
        text.push_back(viewText(e, sc));
        path.push_back(viewPath(e, s, sc));
        svg.push_back(e.svg ? json((*e.svg)(sc).toString()) : json());
        box.push_back(viewBox(e, sc));
        opac.push_back(e.opacity ? json(std::clamp((*e.opacity)(sc).toNumber(), 0.0, 1.0)) : json());
        props.push_back(viewProps(e, sc));
    }
    // Transfer the completed arrays instead of copying each through a temporary
    // initializer-list pair. Views may contain long generated paths and text.
    json::object_t result;
    result.emplace("show", std::move(show));
    result.emplace("text", std::move(text));
    result.emplace("path", std::move(path));
    result.emplace("svg", std::move(svg));
    result.emplace("box", std::move(box));
    result.emplace("opacity", std::move(opac));
    result.emplace("props", std::move(props));
    return json(std::move(result));
}
inline std::string parentOf(const std::string& path)
{
    const size_t k = path.rfind('/');
    return k == std::string::npos ? std::string() : path.substr(0, k);
}

// Layout's expressions - "s.showAuto ? 104 : 44", "(s.start - s.scrollX) * s.px", "s.editor === 0" - compiled once
// (OoidgetExpr) and run natively, as JS reads them (numbers; booleans 1 / 0; NaN 0). What does not compile: ok false -
// the caller asks the script instead.
inline bool evalNum(const std::string& src, const json& s, const json& u, double& out, const json* m = nullptr)
{
    const auto f = wexpr::cached(src);
    if (!f) return false;
    const double v = (*f)(wexpr::Scope{ &s, &u, m }).toNumber();
    out = std::isfinite(v) ? v : 0;
    return true;
}
using layout::frameBox;
}
