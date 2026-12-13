#include "Trace.h"
#include "CorePhaseTrace.h"
#include "Core.h"
#include "SvgSubset.h"
#include "SvgWrite.h"
#include "Utf8Input.h"
#include "CoreDetail.h"
#include "WidgetScript.h"
#include "Blend.h"
#include "BlackMultiply.h"
#include "Bevel.h"
#include "ExprTokens.h"
#include "Values.h"
#include "LayoutProfiles.h"
#include "TokenResolve.h"
#include <atomic>
#include <cstdio>
#include <limits>
#include <regex>
#include <stdexcept>
#include <numbers>
#include <tuple>

namespace ooidget {
using namespace detail;
using json = nlohmann::json;
using ooidget_ui::Script;

namespace {
// no port: text as an even estimate, the same one a script's measure gets
struct FallbackMeasure final : TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float size, bool) override { return { size * .8f, size * 1.2f, size * .7f, size * .3f }; }
    Ink ink(std::wstring_view, float size, bool) override { return { 0, size * .5f, size * .5f }; }
};
}

std::vector<float> TextMeasure::stops(std::wstring_view text, float size, bool bold)
{
    std::vector<float> at(text.size() + 1, 0.f);
    for (size_t k = 0; k < text.size(); ++k) {
        // (a surrogate pair measured as its one character, its advance on its second unit: the offset between its halves
        //  is no caret place, and stands where the pair starts)
        const bool pair = k + 1 < text.size() && text[k] >= 0xD800 && text[k] <= 0xDBFF && text[k + 1] >= 0xDC00 && text[k + 1] <= 0xDFFF;
        if (pair) {
            at[k + 1] = at[k];
            at[k + 2] = at[k] + ink(text.substr(k, 2), size, bold).advance;
            ++k;
            continue;
        }
        at[k + 1] = at[k] + ink(text.substr(k, 1), size, bold).advance;
    }
    return at;
}

namespace {
// a glyph's ink from its face's outlines when they are here (Core::outlines), the port's otherwise: its family the layer's first
// ("Inter" when it names none - the runtimes' default face), its weight the layer's
struct OutlineMeasure final : TextMeasure {
    TextMeasure& in;
    const FontOutlines* o;
    std::string face = "Inter";
    int weight = 0;
    bool italic = false;   // (the outlines name a face by family and weight alone: an italic is the port's to measure)
    OutlineMeasure(TextMeasure& m, const FontOutlines* outlines) : in(m), o(outlines) {}
    void style(const json* l) override
    {
        in.style(l);
        face = l && l->contains("font") && (*l)["font"].is_string() ? FontOutlines::firstFamily((*l)["font"].get<std::string>()) : "Inter";
        weight = l && l->contains("weight") && (*l)["weight"].is_number() ? (*l)["weight"].get<int>() : 0;
        italic = l && flag(*l, "italic");
    }
    void family(const std::string& n) override { in.family(n); }
    Line line(float size, bool bold) override { return in.line(size, bold); }
    Ink ink(std::wstring_view g, float size, bool bold) override
    {
        if (o && !italic && !g.empty() && o->has(face))
            if (const auto i = o->ink(face, (char32_t)g[0], size, weight ? weight : bold ? boldWeight : normalWeight)) return { i->left, i->right, i->advance };
        return in.ink(g, size, bold);
    }
};
}

Core::Core() : script_(std::make_unique<Script>())
{
    // (a script's measure(text, size, family, weight): its advances, as a text or runs layer lays it out - a weight styled
    // as a run's "weight" is, so a page's script measures a bold word as its runs layer draws it; no port: an estimate)
    script_->measure = [this](const std::string& text, double size, const std::string& family, int weight) -> double {
        if (!measure) return text.size() * size * 0.5;
        json style = json::object();
        if (!family.empty()) style["font"] = family;
        if (weight > 0) style["weight"] = weight;
        OutlineMeasure M(*measure, outlines.get());   // (as runStyles and prepareParagraph measure a run)
        M.style(&style);
        float w = 0;
        for (wchar_t ch : wide(text)) w += M.ink(std::wstring_view(&ch, 1), (float)size, false).advance;
        M.style(nullptr);
        return w;
    };
    // (and its capHeight(size, family): the face's outlines when they are here - the same number on every runtime - else the port's)
    script_->capHeight = [this](double size, const std::string& family) -> double {
        const std::string face = FontOutlines::firstFamily(family.empty() ? std::string("Inter") : family);
        if (outlines)
            if (const auto cap = outlines->capHeight(face, (float)size, 400)) return *cap;
        if (!measure) return size * 0.7;
        if (!family.empty()) measure->family(family);
        const float cap = measure->line((float)size, false).cap;
        if (!family.empty()) measure->family({});
        return cap;
    };
}
Core::~Core() = default;

void Core::applyPatch(const json& patch)
{
    if (patch.is_object())
        for (const auto& [k, v] : patch.items())
            if (k == "#boxes") setBoxes(v);
            else setState(k, v);
}

void Core::setBoxes(const json& patch)
{
    const uint64_t before = boxes_.version();
    if (!boxes_.merge(patch)) error = "boxes: more than " + std::to_string(decor::kMostBoxes) + " are given";
    if (boxes_.version() == before) return;
    // (each decorated input's part drawn live at the next frame, its lines laid out again: nothing else shows a box)
    for (const auto& [key, w] : wrapped_)
        if (w.decorations) decorating_.insert({ w.path, w.layer });
}

bool Core::setState(const std::string& key, json value)
{
    if (!state.is_object()) state = json::object();
    const auto at = state.find(key);
    if (at != state.end() && at->type() == value.type() && *at == value) return false;
    if (at != state.end()) *at = std::move(value);
    else state[key] = std::move(value);
    noteChange(key);
    return true;
}

bool Core::eraseState(const std::string& key)
{
    if (!state.is_object() || !state.erase(key)) return false;
    defaultsHeld_ = false;
    noteChange(key);
    return true;
}

// (process-wide: no two cores' states ever share a version)
uint64_t Core::nextStateVersion()
{
    static std::atomic<uint64_t> next{ 0 };
    return ++next;
}

void Core::stampKey(const std::string& key)
{
    stateVersion_ = nextStateVersion();
    if (const auto at = keyVersions_.find(key); at != keyVersions_.end()) at->second = stateVersion_;
    else keyVersions_.emplace(key, stateVersion_);
}

void Core::stateReplaced()
{
    walkWhole_ = true;
    defaultsHeld_ = false;
    stateVersion_ = replacedVersion_ = nextStateVersion();
    keyVersions_.clear();   // (each older than the replacement now)
}

uint64_t Core::stateVersion(std::string_view prefix) const
{
    uint64_t latest = replacedVersion_;
    for (auto at = keyVersions_.lower_bound(prefix); at != keyVersions_.end() && at->first.starts_with(prefix); ++at) latest = std::max(latest, at->second);
    return latest;
}

// (a key changed in place - or taken out, whose default the next frame puts back)
void Core::stateChanged(const std::string& key)
{
    if (defaultsHeld_ && state.is_object() && !state.contains(key)) defaultsHeld_ = false;
    noteChange(key);
}

// (its version raised whatever the host; nothing kept while the next frame walks the whole state anyway; a host that writes
// for long without a frame drawn - headless - falls back to that walk rather than keep a list longer than the state)
void Core::noteChange(const std::string& key)
{
    stampKey(key);
    if (!reportsChanges || walkWhole_) return;
    if (reported_.size() > 4 * state.size() + 64) {
        reported_.clear();
        walkWhole_ = true;
        return;
    }
    reported_.push_back(key);
}

void Core::emitCommand(json cmd)
{
    if (onCommand) {
        onCommand(cmd);
        return;
    }
    commands_.push_back(std::move(cmd));
    if (commands_.size() > 256) commands_.erase(commands_.begin());   // (a host that never asks: the newest kept)
}

bool Core::hit(float x, float y, std::string& path) const
{
    const Node* n = at(x, y, false);
    if (!n) return false;
    path = n->path;
    return true;
}

bool Core::takesInput(float x, float y) const
{
    const Node* n = pressTarget(at(x, y));
    return n && n != &root_;
}

bool Core::ownsInput(const Node& n) const
{
    for (const char* handler : { "press", "drag", "release", "click", "dblclick" })
        if (script_->has(n.scriptKey, handler)) return true;
    return flag(*n.def, "focusable") || flag(*n.entry, "focusable") || inputOf(n).n;
}

bool Core::inputTargetAt(float x, float y, std::string& path) const
{
    const Node* n = pressTarget(at(x, y));
    if (!n || !ownsInput(*n)) return false;
    path = n->path;
    return true;
}

json Core::inputTargets() const
{
    json result = json::array();
    if (!root_.def) return result;
    const Rect origin = root_.r;
    const float z = root_.z > 0 ? root_.z : 1;
    const auto walk = [&](auto&& self, const Node& n) -> void {
        if (n.hidden || pointerExcluded(n)) return;
        if (ownsInput(n)) {
            json handlers = json::array(), identity = json::object();
            for (const char* handler : { "press", "drag", "release", "click", "dblclick" })
                if (script_->has(n.scriptKey, handler)) handlers.push_back(handler);
            const json& view = n.path.empty() ? state : n.view();
            for (const char* key : { "param", "parameterId", "part", "power", "label", "disabled" })
                if (view.contains(key)) identity[key] = view[key];
            result.push_back({ { "path", n.path }, { "rect", { (n.r.x - origin.x) / z, (n.r.y - origin.y) / z, n.r.w / z, n.r.h / z } }, { "handlers", handlers }, { "identity", identity } });
        }
        for (const auto& child : n.kids) self(self, child);
    };
    walk(walk, root_);
    return result;
}

// a region: [x, y, w, h], or a frame anchored to the node's edges
static std::optional<std::array<double, 4>> regionBox(const json& r0, double W, double H)
{
    if (r0.is_array() && r0.size() == 4) return std::array<double, 4>{ r0[0].get<double>(), r0[1].get<double>(), r0[2].get<double>(), r0[3].get<double>() };
    if (r0.is_object()) return frameBox(r0, W, H, [](const json& v) { return v.is_number() ? v.get<double>() : 0.0; });
    return std::nullopt;
}

// (an expression's value as a number, of this node: a number written as one; NaN when it gives none)
double Core::numberOf(const Node& n, const json& source) const
{
    if (source.is_number()) return source.get<double>();
    if (!source.is_string()) return std::nan("");
    if (const auto f = wexpr::cached(source.get<std::string>())) {
        const json u = ui(n);
        const auto v = (*f)(wexpr::Scope{ &n.view(), &u, nullptr });
        return v.k == wexpr::Val::Num ? v.n : std::nan("");
    }
    const json v = valueOf(n, source.get<std::string>());
    return v.is_number() ? v.get<double>() : std::nan("");
}

std::string Core::textOf(const Node& n, const json& source) const
{
    if (!source.is_string()) return {};
    const auto f = wexpr::cached(source.get<std::string>());
    if (!f) {
        const json v = valueOf(n, source.get<std::string>());
        return v.is_string() ? v.get<std::string>() : v.is_null() ? std::string() : v.dump();
    }
    const json u = ui(n);
    const auto v = (*f)(wexpr::Scope{ &n.view(), &u, nullptr });
    return v.k == wexpr::Val::Undef || v.k == wexpr::Val::Null ? std::string() : v.toString();
}

json Core::valueOf(const Node& n, const std::string& source) const
{
    if (!script_->has(n.scriptKey, "__val")) return json();
    const std::string r = script_->callWith(n.scriptKey, "__val", "s, ui", source, json::array({ n.path.empty() ? state : n.view(), ui(n) }).dump());
    return r.empty() ? json() : json::parse(r, nullptr, false);
}

Rect Core::tipBox(const Node& n) const
{
    const auto& regions = n.def->find("regions");
    if (hoverRegion_.empty() || regions == n.def->end() || !regions->contains(hoverRegion_)) return n.r;
    const auto r = regionBox((*regions)[hoverRegion_], n.r.w / n.z, n.r.h / n.z);
    return r ? Rect{ n.r.x + (float)(*r)[0] * n.z, n.r.y + (float)(*r)[1] * n.z, (float)(*r)[2] * n.z, (float)(*r)[3] * n.z } : n.r;
}

bool Core::tooltip(std::string& text, Rect& under, float* beside) const
{
    if (menu_.isOpen()) {   // (over the menu: a swatch's name - it shows no words of its own)
        const auto cell = menu_.activeSwatch();
        if (!cell) return false;
        text = menu_.active()->label;
        under = *cell;
        if (beside) *beside = -1;
        return true;
    }
    if (!hoverSet_ || downSet_) return false;
    const Node* n = find(hover_);
    if (!n || !n->def->contains("tooltip")) return false;
    std::string tip = textOf(*n, (*n->def)["tooltip"]);
    if (tip.empty()) return false;
    if (beside) {
        *beside = -1;
        if (const auto b = n->def->find("tooltipBeside"); b != n->def->end() && b->is_string())
            if (const auto f = wexpr::cached(b->get<std::string>())) {
                const json u = ui(*n);
                if (const auto v = (*f)(wexpr::Scope{ &n->view(), &u, nullptr }); v.k == wexpr::Val::Num) *beside = (float)v.n;
            }
    }
    text = std::move(tip);
    under = tipBox(*n);
    return true;
}

bool Core::tooltipLive(std::string& text, Rect& under) const
{
    const Node* n = downSet_ ? find(down_) : hoverSet_ ? find(hover_) : nullptr;
    if (!n || !flag(*n->def, "tooltipLive") || !n->def->contains("tooltip")) return false;
    std::string tip = textOf(*n, (*n->def)["tooltip"]);
    if (tip.empty()) return false;
    text = std::move(tip);
    under = n->r;
    return true;
}

std::string Core::cursor() const
{
    if (menu_.isOpen() && menu_.box().contains(pointerX_, pointerY_)) return "default";
    if (select_.dragging) return "text";
    const std::string& at = downSet_ ? down_ : hover_;
    for (const Node* n = downSet_ || hoverSet_ ? find(at) : nullptr; n; n = n->path.empty() ? nullptr : find(parentOf(n->path)) ? find(parentOf(n->path)) : &root_)
        if (const auto c = n->def->find("cursor"); c != n->def->end())
            if (std::string v = textOf(*n, *c); !v.empty()) return v;
    return textUnder(pointerX_, pointerY_) ? "text" : std::string();
}

json Core::boxes() const
{
    json out = json::object();
    const Rect o = root_.r;
    const float z = root_.z > 0 ? root_.z : 1;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden) return;
        out[n.path] = { (n.r.x - o.x) / z, (n.r.y - o.y) / z, n.r.w / z, n.r.h / z };
        for (const auto& k : n.kids) walk(k);
    };
    if (root_.def) walk(root_);
    return out;
}

json Core::nodes() const
{
    json out = json::object();
    const Rect o = root_.r;
    const float z = root_.z > 0 ? root_.z : 1;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden) return;
        out[n.path] = { { "r", { (n.r.x - o.x) / z, (n.r.y - o.y) / z, n.r.w / z, n.r.h / z } }, { "use", n.entry ? n.entry->value("use", std::string()) : std::string() } };
        for (const auto& k : n.kids) walk(k);
    };
    if (root_.def) walk(root_);
    return out;
}

json Core::slots() const
{
    json out = json::object();
    const Rect o = root_.r;
    const float z = root_.z > 0 ? root_.z : 1;
    for (const auto& d : drawn_)
        if (d.kind.rfind("slot ", 0) == 0) out[d.kind.substr(5)] = { (d.r.x - o.x) / z, (d.r.y - o.y) / z, d.r.w / z, d.r.h / z };
    return out;
}

// (an accessibility property: its entry's, else its definition's; null: neither has it)
static const json* entryOrDef(const json& entry, const json& def, const char* k)
{
    if (const auto e = entry.find(k); e != entry.end()) return &*e;
    if (const auto d = def.find(k); d != def.end()) return &*d;
    return nullptr;
}

static bool roleIn(const std::string& r, std::initializer_list<const char*> roles)
{
    return std::any_of(roles.begin(), roles.end(), [&](const char* one) { return r == one; });
}

// An authored checked expression is authoritative for controls whose value is bound under another name.
// Keep the legacy checked/on fallback when no valid authored boolean or mixed state is supplied.
static void authoredChecked(json& o, const json& checked, const std::string& r)
{
    if (checked.is_null()) o.erase("checked");
    else if (checked.is_boolean()) o["checked"] = checked;
    else if (checked == "true") o["checked"] = true;
    else if (checked == "false") o["checked"] = false;
    else if (checked == "mixed" && (r == "checkbox" || r == "menuitemcheckbox")) o["checked"] = "mixed";
}

// (its "label": as written, or its expression's value as text)
json Core::accessibleName(const Node& n, const json* label, const json& view) const
{
    json name;
    if (!label) return name;
    name = *label;
    if (label->is_string())
        if (const auto f = wexpr::cached(label->get<std::string>())) {
            const json u = ui(n);
            const auto v = (*f)(wexpr::Scope{ &view, &u, nullptr });
            name = v.k == wexpr::Val::Undef || v.k == wexpr::Val::Null ? json() : json(v.toString());
        }
    return name;
}

// ("aria": { "valuenow": expr }: its states and properties, as they are now)
void Core::accessibleAria(const Node& n, const std::string& r, json& o) const
{
    const auto a = n.def->find("aria");
    if (a == n.def->end() || !a->is_object()) return;
    json attrs = json::object();
    for (const auto& [k, src] : a->items()) attrs[k] = src.is_string() ? json(textOf(n, src)) : src;
    if (o.contains("checked") && attrs.contains("checked")) authoredChecked(o, attrs["checked"], r);
    o["aria"] = std::move(attrs);
}

// (a text field: its text, as a textbox's value is read)
void Core::accessibleText(const Node& n, const json& view, json& o) const
{
    if (edit_.active && edit_.path == n.path) o["text"] = edit_.text;
    else if (const InputHit h = inputOf(n); h.n) {
        const std::string v = script_->call(n.scriptKey, "__inputValue", json::array({ h.layer, view }).dump());
        o["text"] = v.empty() ? json("") : json::parse(v, nullptr, false);
    }
}

// (its parts, a tab list's tabs; the current one)
void Core::accessibleItems(const Node& n, json& o) const
{
    const auto it = n.def->find("ariaItems");
    if (it == n.def->end() || !it->is_string()) return;
    o["items"] = valueOf(n, it->get<std::string>());
    if (const auto ac = n.def->find("ariaActive"); ac != n.def->end() && ac->is_string()) o["active"] = valueOf(n, ac->get<std::string>());
}

// (one node's entry, its children aside)
json Core::accessibleOf(const Node& n) const
{
    const json* role = entryOrDef(*n.entry, *n.def, "role");
    const json& view = n.path.empty() ? state : n.view();
    const json name = accessibleName(n, entryOrDef(*n.entry, *n.def, "label"), view);
    const std::string r = role && role->is_string() ? role->get<std::string>() : std::string();
    json o = { { "path", n.path },
               { "role", r.empty() ? json() : json(r) },
               { "name", name },
               { "rect", { n.r.x, n.r.y, n.r.w, n.r.h } },
               { "focusable", flag(*n.entry, "focusable") || flag(*n.def, "focusable") },
               { "focused", focusSet_ && focus_ == n.path } };
    if (roleIn(r, { "switch", "checkbox", "radio", "menuitemcheckbox", "menuitemradio" })) o["checked"] = flag(view, view.contains("checked") ? "checked" : "on");
    accessibleAria(n, r, o);
    if (r == "textbox") accessibleText(n, view, o);
    accessibleItems(n, o);
    if (roleIn(r, { "slider", "spinbutton", "progressbar", "meter", "scrollbar" }))
        o["value"] = { { "now", view.value("value", json()) }, { "min", view.value("min", json()) }, { "max", view.value("max", json()) } };
    return o;
}

// the spec's accessibility tree: instances with a role, the others' children in their place; the root always there
json Core::accessibility() const
{
    if (!root_.def) return json();
    std::function<void(const Node&, json&)> walk = [&](const Node& n, json& out) {
        if (n.hidden) return;
        json kids = json::array();
        for (const auto& k : n.kids) walk(k, kids);
        json me = accessibleOf(n);
        if (me["role"].is_null()) {
            for (auto& k : kids) out.push_back(std::move(k));
            return;
        }
        me["children"] = std::move(kids);
        out.push_back(std::move(me));
    };
    json kids = json::array();
    for (const auto& k : root_.kids) walk(k, kids);
    json root = accessibleOf(root_);
    if (root["role"].is_null()) root["role"] = "group";
    root["children"] = std::move(kids);
    return root;
}

// the definition's script: its behaviour, and one function more - __view(s, ui): which layers show, the texts they show -
// its "when"s and text expressions compiled as they are written (the web's runtime makes the same source)
std::string Core::ensureScript(const json& def)
{
    if (const auto it = scriptKeys_.find(&def); it != scriptKeys_.end()) return it->second;   // (this frame's: made once a definition)
    // (across frames: kept while the definition and the interactions it shares are as they were - its script's text not
    // written again each frame; the address only compared, never read)
    const uint64_t h = hashMix(defHashOf(def), hashText(behaviourSource(def, behaviourOf)));
    auto& memo = scriptMemo_[&def];
    if (memo.first != h || memo.second.empty()) {
        if (scriptMemo_.size() > 4096) {
            scriptMemo_.clear();
            return ensureScript(def);
        }
        memo = { h, makeScript(def) };
    }
    scriptKeys_[&def] = memo.second;
    return memo.second;
}

std::string Core::sharedInteraction(const json& component)
{
    for (const json* at : { &component, component.contains("widget") ? &component["widget"] : nullptr }) {
        if (!at || !at->is_object()) continue;
        for (const char* k : { "interaction", "behaviour" })
            if (const auto v = at->find(k); v != at->end() && v->is_string()) return v->get<std::string>();
    }
    return {};
}

std::string Core::behaviourSource(const json& def, const std::function<std::string(const std::string&)>& of)
{
    const char* key = def.contains("interaction") ? "interaction" : "behaviour";   // (interaction: its name now; behaviour the name it had)
    if (!def.contains(key)) return "({})";
    // one: its own text, or a shared one (its component's) called with its settings
    const auto one = [&](const json& b) -> std::string {
        if (b.is_string()) return b.get<std::string>();
        if (!b.is_object() || !b.contains("use") || !b["use"].is_string()) return std::string();
        const std::string shared = of ? of(b["use"].get<std::string>()) : std::string();
        if (shared.empty()) return std::string();
        json opts = b;
        opts.erase("use");   // (its settings: numbers, or the names of state keys - the behaviour reads them)
        return "((" + shared + "\n)(" + opts.dump() + "))";
    };
    const json& b = def[key];
    if (!b.is_array()) {
        const std::string s = one(b);
        return s.empty() ? "({})" : s;
    }
    // a list: composed as the web runtime composes them (ooidget.js composed(), the same text) - each event's handlers in
    // order, their patches merged, a later one winning a key both set; then each one's constrain(change, event, ...args)
    std::string objs;
    for (const auto& e : b)
        if (const std::string s = one(e); !s.empty()) objs += "((" + s + "\n) || {}),";
    return "((objs) => { const cons = objs.map(o => o.constrain).filter(c => typeof c === 'function');"
           " if (objs.length === 1 && !cons.length) return objs[0];"
           " const out = {};"
           " for (const name of new Set(objs.flatMap(o => Object.keys(o)))) {"
           "   if (name === 'constrain') continue;"
           "   const hs = objs.map(o => o[name]).filter(h => typeof h === 'function');"
           "   out[name] = hs.length === 1 && !cons.length ? hs[0] : (...args) => {"
           "     let r;"
           "     for (const h of hs) { const p = h(...args); if (p && typeof p === 'object') r = Object.assign(r || {}, p) }"
           "     for (const c of cons) { if (r && typeof r === 'object') { const q = c(r, name, ...args); if (q && typeof q === 'object') r = q } }"
           "     return r } }"
           " return out })([" +
           objs + "])";
}

namespace {
// a module name's folder ("components/controls/knob" -> "components/controls"), and a relative path joined to it
std::string folderOf(const std::string& name)
{
    const size_t k = name.rfind('/');
    return k == std::string::npos ? std::string() : name.substr(0, k);
}
std::string joinPath(const std::string& from, const std::string& rel)
{
    std::vector<std::string> parts;
    size_t a = 0;
    const std::string all = from.empty() ? rel : from + "/" + rel;
    while (a <= all.size()) {
        size_t b = all.find('/', a);
        if (b == std::string::npos) b = all.size();
        const std::string p = all.substr(a, b - a);
        if (p == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!p.empty() && p != ".") parts.push_back(p);
        a = b + 1;
    }
    std::string out;
    for (const auto& p : parts) out += (out.empty() ? "" : "/") + p;
    if (out.size() > 3 && out.compare(out.size() - 3, 3, ".js") == 0) out.resize(out.size() - 3);
    return out;
}
std::string trimmed(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// "a, b as c" (an import's or an export's list) -> its pairs [name, as]
std::vector<std::pair<std::string, std::string>> namesOf(const std::string& list)
{
    std::vector<std::pair<std::string, std::string>> out;
    size_t a = 0;
    while (a <= list.size()) {
        size_t b = list.find(',', a);
        if (b == std::string::npos) b = list.size();
        const std::string one = trimmed(list.substr(a, b - a));
        if (!one.empty()) {
            const size_t k = one.find(" as ");
            out.push_back(k == std::string::npos ? std::pair{ one, one } : std::pair{ trimmed(one.substr(0, k)), trimmed(one.substr(k + 4)) });
        }
        a = b + 1;
    }
    return out;
}
// re's first match in s at or after `from`, re's matches all beginning with `word`: tried only where the word is - a
// module may be a library of a hundred KB, and std::regex over all of it takes milliseconds a pattern
bool findAt(const std::string& s, size_t from, std::string_view word, const std::regex& re, std::smatch& m)
{
    for (size_t k = s.find(word, from); k != std::string::npos; k = s.find(word, k + 1)) {
        auto flags = std::regex_constants::match_continuous;
        if (k > 0) flags |= std::regex_constants::match_prev_avail;   // (for \b: the character before is the source's)
        if (std::regex_search(s.cbegin() + (std::ptrdiff_t)k, s.cend(), m, re, flags)) return true;
    }
    return false;
}
// s, every such match replaced by what `with` makes of it
template <class With> std::string replacedAll(const std::string& s, std::string_view word, const std::regex& re, With with)
{
    std::string out;
    std::smatch m;
    size_t at = 0;
    while (findAt(s, at, word, re, m)) {
        out.append(s, at, (size_t)(m[0].first - s.cbegin()) - at);
        out += with(m);
        at = (size_t)(m[0].second - s.cbegin());
    }
    out.append(s, at);
    return out;
}
// the modules a widget's script loads: each once, dependencies first - "globalThis.G = globalThis.G || (...)" lines
struct Modules {
    const Core::ModuleOf& of;
    const std::vector<std::string>& names;
    std::vector<std::string> lines;
    std::map<std::string, std::string> globals;
    std::string own, ownSrc;
    // the module `name` (its source given, or the host's): the global its exports are in - "" when there is none
    bool exports(const std::string& src, const std::string& fn) const
    {
        static const std::regex decl(R"(\bexport\s+(?:(?:async\s+)?function\s*\*?\s*|class\s+|const\s+|let\s+|var\s+)([A-Za-z_$][\w$]*))"), list(R"(\bexport\s*\{([^}]*)\})");
        std::smatch m;
        for (size_t at = 0; findAt(src, at, "export", decl, m); at = (size_t)(m[0].second - src.cbegin()))
            if (m[1].str() == fn) return true;
        for (size_t at = 0; findAt(src, at, "export", list, m); at = (size_t)(m[0].second - src.cbegin()))
            for (const auto& [n, as] : namesOf(m[1].str()))
                if (as == fn) return true;
        return false;
    }
    // a bare name's module: the component's own if it exports it, else the one module that does - none, or several, "" (name its module)
    std::string owner(const std::string& fn)
    {
        if (!ownSrc.empty() && exports(ownSrc, fn)) return own;
        std::string found;
        for (const auto& m : names)
            if (exports(of(m), fn)) {
                if (!found.empty()) return {};
                found = m;
            }
        return found.empty() ? std::string() : load(found);
    }
    std::string load(const std::string& name, std::string src = std::string(), bool given = false)
    {
        if (const auto it = globals.find(name); it != globals.end()) return it->second;
        if (!given) {
            src = of ? of(name) : std::string();
            if (src.empty()) return {};
        }
        const std::string g = "__m_" + std::to_string(hashText(name + '\n' + src));
        globals[name] = g;   // (before its imports: a cycle meets the global, not the loader again)
        static const std::regex imp(R"(import\s*(?:\{([^}]*)\}|([A-Za-z_$][\w$]*))\s*from\s*["']([^"']+)["']\s*;?)");
        // (imports: the modules they name, relative to this one - their exports bound)
        const std::string body = replacedAll(src, "import", imp, [&](const std::smatch& mt) {
            const std::string dep = load(joinPath(folderOf(name), mt[3].str()));
            if (mt[2].matched) return "const " + mt[2].str() + " = (" + (dep.empty() ? "{}" : dep) + ").default;";
            std::string bound = "const {";
            for (const auto& [n, as] : namesOf(mt[1].str())) bound += " " + n + ": " + as + ",";
            return bound + " } = " + (dep.empty() ? std::string("{}") : dep) + ";";
        });
        // (exports: plain declarations, their names collected - the module's object returned)
        std::vector<std::pair<std::string, std::string>> exports;
        static const std::regex decl(R"(\bexport\s+((?:async\s+)?function\s*\*?\s*|class\s+|const\s+|let\s+|var\s+)([A-Za-z_$][\w$]*))");
        static const std::regex def(R"(\bexport\s+default\s+)"), list(R"(\bexport\s*\{([^}]*)\}\s*;?)");
        std::string out = replacedAll(body, "export", decl, [&](const std::smatch& mt) {
            exports.push_back({ mt[2].str(), mt[2].str() });
            return mt[1].str() + mt[2].str();
        });
        out = replacedAll(out, "export", list, [&](const std::smatch& mt) {
            for (const auto& [n, as] : namesOf(mt[1].str())) exports.push_back({ n, as });
            return std::string();
        });
        if (std::smatch mt; findAt(out, 0, "export", def, mt)) {
            out.replace((size_t)(mt[0].first - out.cbegin()), (size_t)mt.length(0), "const __default = ");
            exports.push_back({ "__default", "default" });
        }
        std::string ret = "return {";
        for (const auto& [n, as] : exports) ret += " \"" + as + "\": " + n + ",";
        ret += " };";
        lines.push_back("globalThis." + g + " = globalThis." + g + " || (function () {\n" + out + "\n" + ret + "\n})();");
        return g;
    }
};
// (a module's function f called as the member `key` that names it calls it)
std::string fnCall(const std::string& f, const std::string& key)
{
    if (key == "fn") return f + "(u, s)";
    if (key == "interaction" || key == "behaviour") return "(" + f + ")";
    if (key == "edge") return f + "(t, a, x, y, s, m)";   // (an edge formula: called per point as the web calls it - a knob's knurls)
    if (key == "decorate") return f + "(text, caret, state, within, data)";
    return f + "(s, typeof ui === 'undefined' ? {} : ui, typeof m === 'undefined' ? {} : m)";
}
// a value { "fn": "name" | "module#name" } as the expression that calls it (inside a gradient's "fn": a function of u, s)
void rewriteFns(json& v, Modules& mods, const std::string& key)
{
    if (v.is_array()) {
        for (auto& x : v) rewriteFns(x, mods, key);
        return;
    }
    if (!v.is_object()) return;
    if (v.size() == 1 && v.contains("fn") && v["fn"].is_string()) {
        const std::string ref = v["fn"].get<std::string>();
        const size_t k = ref.find('#');
        std::string g, fn = ref;
        if (k == std::string::npos) g = mods.owner(fn);
        else {   // (another module: at the project's root, else among its components)
            const std::string mod = ref.substr(0, k);
            fn = ref.substr(k + 1);
            g = mods.load(mod);
            if (g.empty()) g = mods.load("components/" + mod);
        }
        if (g.empty()) {
            v = "undefined";
            return;
        }
        v = fnCall(g + "[\"" + fn + "\"]", key);
        return;
    }
    for (auto& [k2, x] : v.items()) rewriteFns(x, mods, k2);
}
// a component's own module: written in it, else its name.js - among the components, or by its name
std::string ownModuleSource(const json& component, const std::string& name, const Core::ModuleOf& moduleOf)
{
    std::string src = component.contains("module") && component["module"].is_string() ? component["module"].get<std::string>() : std::string();
    if (src.empty() && moduleOf) {
        src = moduleOf("components/" + name);
        if (src.empty()) src = moduleOf(name);
    }
    return src;
}
// a shared interaction - { use, ...its settings } - as the web loads it: its module, name.interaction - name.behaviour,
// as it was called - or name, its imports with it, its default export called with the settings; else as it is
void loadShared(json& e, Modules& mods)
{
    if (!e.is_object() || !e.contains("use") || !e["use"].is_string()) return;
    const std::string use = e["use"].get<std::string>();
    for (const char* sfx : { ".interaction", ".behaviour", "" }) {
        const std::string g = mods.load("components/" + use + sfx);
        if (g.empty()) continue;
        json opts = e;
        opts.erase("use");
        e = "((typeof " + g + ".default === 'function') ? " + g + ".default(" + opts.dump() + ") : {})";
        return;
    }
}
// (each interaction - or behaviour - of the widget, one or a list, its shared ones loaded)
void loadSharedInteractions(json& w, Modules& mods)
{
    for (const char* k : { "interaction", "behaviour" })
        if (w.contains(k)) {
            if (w[k].is_array())
                for (auto& e : w[k]) loadShared(e, mods);
            else loadShared(w[k], mods);
        }
}
// the module's interaction export - or behaviour, the name it had: the component's, its widget having none
void moduleInteraction(json& w, const std::string& own, const std::string& src)
{
    if (own.empty() || w.contains("interaction") || w.contains("behaviour")) return;
    for (const char* k : { "interaction", "behaviour" })
        if (std::regex_search(src, std::regex(std::string(R"(\bexport\s+(const|let|var|function)\s+)") + k + R"(\b|\bexport\s*\{[^}]*\b)" + k + R"(\b)"))) {
            w["interaction"] = "(" + own + "." + k + ")";
            break;
        }
}
// an input with no text of its own: a text layer showing its value - a text area
void inputTexts(json& w)
{
    if (!w.contains("layers") || !w["layers"].is_array()) return;
    for (auto& l : w["layers"])
        if (l.is_object() && l.contains("input") && l["input"].is_object() && !l.contains("text") && !l.contains("runs")) l["text"] = l["input"].value("value", std::string("''"));
}
}

Core::json Core::runtimeWidget(const json& component, const std::string& name, const ModuleOf& moduleOf, const std::vector<std::string>& moduleNames)
{
    json w = component.value("widget", json::object());
    Modules mods{ moduleOf, moduleNames };
    const std::string src = ownModuleSource(component, name, moduleOf);
    const std::string own = src.empty() ? std::string() : mods.load("components/" + name, src, true);
    mods.own = own;
    mods.ownSrc = src;
    rewriteFns(w, mods, std::string());
    loadSharedInteractions(w, mods);
    moduleInteraction(w, own, src);
    if (!mods.lines.empty()) w["__modules"] = mods.lines;
    inputTexts(w);
    return w;
}

// (a character of a script's name)
static bool nameChar(char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '$'; }

static bool namesEnv(const std::string& src)
{
    for (size_t k = src.find("env"); k != std::string::npos; k = src.find("env", k + 3))
        if ((k == 0 || !nameChar(src[k - 1])) && (k + 3 >= src.size() || !nameChar(src[k + 3]))) return true;
    return false;
}

static bool readsEnv(const std::string& src)
{
    return namesEnv(src) || ooidget_ui::exprtokens::readsTokens(src);   // (token(): env.tokens, read by the script's token)
}

// expressions.md's environment, to the scripts when it has changed; a part's kept drawing and subtree depend on it from then on
void Core::pushEnv()
{
    uint64_t h = hashMix(hashJson(hostEnv), tokensHash_);
    for (const float v : { envW_, envH_, envDensity_, reducedMotion ? 1.f : 0.f, resizing ? 1.f : 0.f, (float)orientation_, frameAspect_ }) h = hashMix(h, hashFloat(v));
    if (h == envHash_) return;
    envHash_ = h;
    const float w = envW_;
    json e = { { "width", envW_ },
               { "height", envH_ },
               { "sizeClass", w < 240  ? "watch" :
                              w < 600  ? "compact" :
                              w < 1024 ? "regular" :
                                         "wide" },
               { "shape", "rect" },
               { "hover", true },
               { "rotary", false },
               { "orientation", layout::orientationName(orientation_) },
               { "frameAspect", frameAspect_ },
               { "resizing", resizing },
               { "density", envDensity_ },
               { "dark", false },
               { "reducedMotion", reducedMotion },
               { "themes", json::array() },
               { "tokens", tokens } };
    e.merge_patch(hostEnv);
    script_->setGlobal("env", e.dump(-1, ' ', false, json::error_handler_t::replace));
}

// (the s or m at i a name of its own: neither part of a longer name nor a member)
static bool loneName(const std::string& src, size_t i) { return !((i && (nameChar(src[i - 1]) || src[i - 1] == '.')) || (i + 1 < src.size() && nameChar(src[i + 1]))); }

// the values an edge formula reads, when its source says: s.name and m.name throughout, as a script's array of "s.name"; "null" when it hands s or m on, or reads by a computed name
static std::string edgeReadsOf(const std::string& src)
{
    json out = json::array();
    for (size_t i = 0; i < src.size(); ++i) {
        if ((src[i] != 's' && src[i] != 'm') || !loneName(src, i)) continue;
        if (i + 2 >= src.size() || src[i + 1] != '.' || !nameChar(src[i + 2])) return "null";
        size_t e = i + 2;
        while (e < src.size() && nameChar(src[e])) ++e;
        out.push_back(src.substr(i, e - i));
    }
    return out.dump();
}

// (a '[' at i after a name, a call, an index or a member: a computed member)
static bool computedIndex(const std::string& source, size_t i)
{
    size_t before = i;
    while (before && std::isspace((unsigned char)source[before - 1])) --before;
    if (!before) return false;
    const unsigned char previous = source[before - 1];
    return std::isalnum(previous) || previous == '_' || previous == 36 || std::string(")]}.").find(char(previous)) != std::string::npos;
}

// (a source whose reads its text cannot tell: escapes, templates, spreads, comments, non-ASCII, computed members, reflection)
static bool opaqueSource(const std::string& source)
{
    bool unknown = source.find(char(92)) != std::string::npos;
    unknown |= source.find(char(96)) != std::string::npos || source.find("...") != std::string::npos || source.find("/*") != std::string::npos || source.find("//") != std::string::npos;
    for (size_t i = 0; i < source.size(); ++i) {
        const unsigned char c = source[i];
        if (c >= 128) unknown = true;
        if (c == '[' && computedIndex(source, i)) unknown = true;
    }
    for (const char* word : { "delete", "Reflect", "getOwnProperty", "getPrototypeOf", "arguments", "this", "eval", "Function", "globalThis", "constructor", "prototype", "__proto__", "hasOwnProperty",
                              "propertyIsEnumerable", "valueOf", "toString", "toLocaleString", "caller", "callee" })
        unknown |= source.find(word) != std::string::npos;
    return unknown;
}

// (the reads a source names - an array of "s.name", or null - cached by its text; computed holds one too large to cache)
static const json* layoutReads(const std::string& source, json& computed)
{
    static thread_local std::unordered_map<std::string, json> dependencies;
    static thread_local size_t dependencyBytes = 0;
    constexpr size_t maxBytes = 1u << 20, maxEntryBytes = 64u << 10;
    if (const auto found = dependencies.find(source); found != dependencies.end()) return &found->second;
    computed = opaqueSource(source) ? json() : json::parse(edgeReadsOf(source));
    // Approximate owned source/dependency storage; map overhead charged per entry.
    const size_t charge = source.size() + computed.dump().size() + 128 + computed.size() * sizeof(json);
    if (charge > maxEntryBytes) return &computed;   // Large authored expressions remain uncached.
    if (dependencies.size() >= 4096 || dependencyBytes + charge > maxBytes) {
        dependencies.clear();
        dependencyBytes = 0;
    }
    const json* reads = &dependencies.emplace(source, std::move(computed)).first->second;
    dependencyBytes += charge;
    return reads;
}

// Reduce transport only for plainly named state/motion reads. Evaluation still
// happens on every call; unknown JavaScript receives the original complete scope.
// (the members of state and motion source names, copied into the two: false - nothing to leave out, or no telling)
static bool layoutProjection(const std::string& source, const json& state, const json& motion, json& projectedState, json& projectedMotion)
{
    json computed;
    const json* reads = layoutReads(source, computed);
    if (!reads->is_array() || !state.is_object() || !motion.is_object()) return false;
    projectedState = projectedMotion = json::object();
    for (const auto& value : *reads) {
        const std::string key = value.get<std::string>();
        const json& from = key[0] == 's' ? state : motion;
        json& into = key[0] == 's' ? projectedState : projectedMotion;
        const std::string member = key.substr(2);
        const auto found = from.find(member);
        // A missing own member may resolve through a user-defined prototype getter.
        if (found == from.end()) return false;
        into[member] = *found;
    }
    return true;
}

namespace {
// (an expression as a script's source: its text, or its JSON; null the fallback)
std::string exprSource(const json& v, const char* fallback) { return v.is_string() ? v.get<std::string>() : v.is_null() ? std::string(fallback) : v.dump(); }
// makeScript's tables: each expression of a definition compiled into its list, in the order the script's source lists
// them. (Every expression sees s the state, ui the pointer, m the motion values - each easing toward its target; each one
// an expression or a block, expressions.md's Syntax - one that does not parse undefined, said to the host, the others run)
struct ScriptTables {
    Script& script;
    std::string& when;   // (the source so far, ending in the list of each layer's "when")
    std::string unparsed;   // (why the first expression that does not parse does not)
    std::string edgeReads = "];\n const edgeRead = [";
    std::string texts = "];\n const text = [", edges = "];\n const edge = [", inputs = "];\n const input = [", paths = "];\n const path = [";
    std::string motion = "];\n const motion = {", opacs = "];\n const opac = [", boxes = "];\n const boxf = [", svgs = "];\n const svgx = [", propxs = "];\n const propx = [";
    std::string fn(const char* params, const std::string& source)
    {
        std::string why;
        std::string f = script.function(params, source, &why);
        if (!why.empty() && unparsed.empty()) unparsed = why;
        return f;
    }
    // (each motion's target: "follow" - or "to", as it was)
    void addMotions(const json& motions)
    {
        for (const auto& [k, v] : motions.items()) motion += "'" + k + "': " + fn("s, ui, m", v.contains("follow") ? exprSource(v["follow"], "0") : exprSource(v.value("to", json("0")), "0")) + ",";
    }
    // (an input's value as text, its commit - the state an edited text sets - and, when it has one, its decorate)
    void addInputs(const json& def)
    {
        for (const auto& l : def.value("layers", json::array())) {
            if (!l.contains("input")) {
                inputs += "null,";
                continue;
            }
            const json& in = l["input"];
            inputs += "{ value: " + fn("s", in.value("value", std::string("''"))) + ", commit: " + fn("s, v", in.value("commit", std::string("undefined")));
            if (in.contains("decorate")) inputs += ", decorate: " + fn("text, caret, state, within, data", in.value("decorate", std::string("[]")));
            inputs += " },";
        }
    }
    // (a layer's text: spans on one line - their texts, an array - or its one text)
    void addText(const json& l)
    {
        if (l.contains("runs")) {
            texts += "(s, ui, m) => [";
            for (const auto& r : l["runs"]) texts += "(" + fn("s, ui, m", r.value("text", std::string("''"))) + ")(s, ui, m),";
            texts += "],";
        } else texts += fn("s, ui, m", l.contains("text") ? l["text"].get<std::string>() : std::string("''")) + ",";
    }
    // (a layer's expression of its own under key: its function, or null)
    void addOptional(std::string& table, const json& l, const char* key, const char* params) { table += l.contains(key) ? fn(params, l[key].get<std::string>()) + "," : std::string("null,"); }
    void addLayer(const json& l)
    {
        when += fn("s, ui, m", l.contains("when") ? l["when"].get<std::string>() : std::string("true")) + ",";
        addText(l);
        addOptional(edges, l, "edge", "t, a, x, y, s, m");
        edgeReads += l.contains("edge") ? edgeReadsOf(l["edge"].get<std::string>()) + "," : std::string("null,");
        addOptional(paths, l, "pathExpr", "s, ui, m");
        addOptional(opacs, l, "opacityExpr", "s, ui, m");
        addOptional(boxes, l, "boxExpr", "s, ui, m");
        addOptional(svgs, l, "svgExpr", "s, ui, m");
        propxs += "[";   // (any other property computed: its pointer and its function)
        for (const auto& [at, src] : exprProps(l)) propxs += "[" + json(at).dump() + ", " + fn("s, ui, m", src) + "],";
        propxs += "],";
    }
};
}

std::string Core::makeScript(const json& def)
{
    std::string pre;   // (its code modules first: their exports in globals the expressions call - runtimeWidget's)
    for (const auto& l : def.value("__modules", json::array()))
        if (l.is_string()) pre += l.get<std::string>() + "\n";
    std::string src = "(() => { " + pre + "const b = (" + behaviourSource(def, behaviourOf) + ") || {};\n const when = [";
    ScriptTables t{ *script_, src };
    const std::string lightSrc = def.contains("light") ? (def["light"].is_string() ? def["light"].get<std::string>() : def["light"].dump()) : std::string("270");
    const json motions = def.contains("motions") ?
                             def["motions"] :
                             def.value("motion", json::object());   // (the spec's "motions" - or "motion", as it was; kept: items() of a temporary would be read after it is gone)
    t.addMotions(motions);
    t.addInputs(def);
    for (const auto& l : def.value("layers", json::array())) t.addLayer(l);
    src +=
        t.texts + t.edges + t.edgeReads + t.inputs + t.paths + t.opacs + t.boxes + t.svgs + t.propxs + t.motion + "};\n const light = " + t.fn("s, ui", lightSrc) +
        ";\n const shown = (f, s, ui, m) => { try { return !!f(s, ui, m) } catch (e) { return false } };"
        " const boxed = (f, s, ui, m) => { try { const v = f ? f(s, ui, m) : null; return Array.isArray(v) && v.length === 4 ? v.map(Number) : null } catch (e) { return null } };"
        " return Object.assign({}, b, {"
        " __layer(i, s, ui, m) { return { show: shown(when[i], s, ui, m), box: boxed(boxf[i], s, ui, m) } },"
        " __ev(f, s, ui, m) { try { const v = f(s, ui, m || {}); return typeof v === 'boolean' ? (v ? 1 : 0) : (+v || 0) } catch (x) { return 0 } },"
        " __condition(f, s, ui, m) { try { return !!f(s, ui, m || {}) } catch (x) { return false } },"
        " __val(f, s, ui) { try { const v = f(s, ui); return v === undefined ? null : v } catch (x) { return null } },"
        " __inputValue(i, s) { try { const v = input[i].value(s); return v == null ? '' : String(v) } catch (e) { return '' } },"
        " __inputCommit(i, s, v) { try { return input[i].commit(s, v) } catch (e) { return undefined } },"
        " __inputDecorate(i, text, caret, state, within, data) { return input[i].decorate(text, caret, state, within, data) },"
        " __sample(f, n, s) { const o = []; for (let i = 0; i <= n; ++i) { let v = 0; try { v = +f(i / n, s || {}) || 0 } catch (e) {} o.push(Math.min(1, Math.max(0, v))) } return o },"
        " __light(s, ui) { try { const v = +light(s, ui); return isFinite(v) ? v : 270 } catch (e) { return 270 } },"
        " __motion(s, ui, m) { const o = {}; for (const k in motion) { try { o[k] = +motion[k](s, ui, m) || 0 } catch (e) { o[k] = 0 } } return o },"
        " __edges(i, pts, s, m) { const f = edge[i]; const deps = {}; const known = edgeRead[i];"   // (the values it read - recorded, so the host can reuse the result while they stay)
        "   if (known) { for (const k of known) { const v = (k[0] === 's' ? s : m)[k.slice(2)]; deps[k] = v === undefined ? null : v }"   // (named in its source: no need to watch it read them)
        "     return { d: pts.map(p => { try { return f ? (+f(p[0], p[1], p[2], p[3], s, m) || 0) : 0 } catch (e) { return 0 } }), deps } }"
        "   const rec = (o, tag) => new Proxy(o || {}, { get (t, k) { if (typeof k === 'string') deps[tag + k] = t[k] === undefined ? null : t[k]; return t[k] } });"   // (one not there yet recorded as null: JSON drops an undefined, and the result was then reused once it came - a knob's m.k)
        "   const ps = rec(s, 's.'), pm = rec(m, 'm.');"
        "   return { d: pts.map(p => { try { return f ? (+f(p[0], p[1], p[2], p[3], ps, pm) || 0) : 0 } catch (e) { return 0 } }), deps } },"
        " __view(s, ui, m) { m = m || {}; let place = false;"   // (watched as it is read - a function is given all of ui, and only the read says)
        " for (const k of ['rootBox', 'rootSize']) if (ui && k in ui) { const v = ui[k]; Object.defineProperty(ui, k, { get() { place = true; return v }, enumerable: true, configurable: true }) }"
        " return {"
        " show: when.map(f => shown(f, s, ui, m)),"
        " path: path.map(f => { try { return f ? String(f(s, ui, m)) : null } catch (e) { return null } }),"
        " svg: svgx.map(f => { try { return f ? String(f(s, ui, m)) : null } catch (e) { return null } }),"
        " box: boxf.map(f => boxed(f, s, ui, m)),"
        " opacity: opac.map(f => { try { return f ? Math.min(1, Math.max(0, +f(s, ui, m) || 0)) : null } catch (e) { return null } }),"
        " text: text.map(f => { try { const v = f(s, ui, m); return Array.isArray(v) ? v.map(x => x == null ? '' : String(x)) : v == null ? '' : String(v) } catch (e) { return '' } }),"
        " props: propx.map(ps => ps.length ? ps.map(([p, f]) => { try { const v = f(s, ui, m); return v === undefined ? null : [p, v] } catch (e) { return null } }).filter(Boolean) : null), place } } }); })()";
    if (!usesEnv_ && readsEnv(src)) {
        usesEnv_ = true;
        pushEnv();
    }
    const uint64_t h = hashText(src);
    const std::string key = "w" + std::to_string(h);
    if (!loaded_.count(key)) {
        if (!script_->load(key, src)) error = script_->lastError;
        else if (!t.unparsed.empty()) error = t.unparsed;
        loaded_[key] = h;
    }
    return key;
}

double Core::num(const json& v, const json& s, const json& u, double fallback, const json* m)
{
    if (v.is_number()) return v.get<double>();
    if (!v.is_string()) return fallback;
    double out = 0;
    const std::string src = v.get<std::string>();
    if (evalNum(src, s, u, out, m)) return out;
    // (an expression the evaluator does not know: the root's script evaluates it)
    const std::string r = scriptExpression("__ev", src, s, u, m);
    const json a = json::parse(r.empty() ? "null" : r, nullptr, false);
    return a.is_number() ? a.get<double>() : fallback;
}

bool Core::condition(const json& v, const json& s, const json& u, const json* m)
{
    json result = v;
    if (v.is_string()) {
        const auto src = v.get<std::string>();
        if (const auto f = wexpr::cached(src)) return (*f)(wexpr::Scope{ &s, &u, m }).truthy();
        const auto r = scriptExpression("__condition", src, s, u, m);
        result = json::parse(r.empty() ? "null" : r, nullptr, false);
    }
    return !result.is_discarded() && !result.is_null() && !(result.is_boolean() && !result.get<bool>()) && !(result.is_number() && result.get<double>() == 0) &&
           !(result.is_string() && result.get_ref<const std::string&>().empty());
}

json Core::arrangeEvaluated(const json& L, const json& s, const json& u)
{
    const auto a = L.is_object() ? L.find("arrange") : L.end();
    if (!L.is_object() || a == L.end() || !a->is_object()) return L;
    json out = L;
    json& o = out["arrange"];
    for (auto& [k, v] : o.items())
        if (v.is_string()) v = num(v, s, u, 0);
    if (auto t = o.find("target"); t != o.end() && t->is_object())
        for (auto& [k, v] : t->items())
            if (v.is_string()) v = num(v, s, u, 0);
    return out;
}

// a component as its presentation k shows it: the presentation's layout, children and layers in place of the widget's,
// its size the presentation's, and its id and detail for ui.presentation and ui.detail
const json& Core::presentedDef(const json& def, int k)
{
    const uint64_t h = defHashOf(def);
    auto& slot = presented_[{ &def, k }];
    if (slot.second.is_null() || slot.first != h) {
        json d = def;
        const json& p = def["presentations"][(size_t)k];
        for (const char* m : { "layout", "children", "layers" })
            if (p.contains(m)) d[m] = p[m];
        if (p.contains("prefer")) d["size"] = p["prefer"];
        else if (p.contains("min")) d["size"] = p["min"];
        d["__presentation"] = { { "id", p.value("id", std::string()) }, { "detail", p.value("detail", json::object()) } };
        slot = { h, std::move(d) };
    }
    return slot.second;
}

// an entry's "bind": "*" - its view its parent's, whole (its own state, props and items aside): a page that only passes
// its window's state on to its parts, with no thousand binds to look up a frame
static bool bindsAll(const json& entry)
{
    const auto bs = entry.find("bind");
    return bs != entry.end() && bs->is_string() && bs->get_ref<const std::string&>() == "*";
}

static const json* rootBindings(const json& entry)
{
    const auto bindings = entry.find("bindRoot");
    return bindings != entry.end() && bindings->is_object() && !bindings->empty() ? &*bindings : nullptr;
}

// Root references are addresses, evaluated from the instance's ordinary view, never copies of parameter values.
static std::string rootBindingKey(const json& binding, const json& view)
{
    if (binding.is_string()) return binding.get<std::string>();
    if (!binding.is_object() || !binding.contains("keyExpr") || !binding["keyExpr"].is_string()) return {};
    const std::string source = binding["keyExpr"].get<std::string>();
    json value;
    if (const auto expression = wexpr::cached(source)) value = (*expression)(wexpr::Scope{ &view, nullptr, nullptr }).toJson();
    else {
        thread_local ooidget_ui::Script script;
        if (!script.loaded("rootBinding")) script.load("rootBinding", "({})");
        const std::string result = script.callWith("rootBinding", "value", "s", source, json::array({ view }).dump());
        value = json::parse(result.empty() ? "null" : result, nullptr, false);
    }
    return value.is_string() ? value.get<std::string>() : std::string();
}

// viewFrom's and viewKey's sources, in the order a later one wins: the definition's state, its entry's props, its own state
// under "#children", its entry's binds, its item's fields, its root bindings

// (a repeated child's item in its parent's view: null when the array has none at its index)
static const json* itemOf(const json& entry, int item, const json& pv)
{
    const std::string each = entry.value("each", std::string());
    if (pv.contains(each) && pv[each].is_array() && item < (int)pv[each].size()) return &pv[each][(size_t)item];
    return nullptr;
}

// (its entry's fixed values: an icon, a label)
static void entryProps(const json& entry, json& v)
{
    if (const auto pr = entry.find("props"); pr != entry.end() && pr->is_object())
        for (const auto& [k, x] : pr->items()) v[k] = x;
}

// A child's own state - what its click or input returned for keys nothing binds, kept between frames - is kept under the
// root's "#children" by the child's identity, never its place alone: the component it uses, and its entry's "key" (else
// "id": a string or number) among its parent's children when it has one, else its place. A different component or
// identity at a place is another child, starting without the old one's state (a switch flipped in one tab is not the
// next tab's switch there); a keyed child moved among its siblings takes its state along; an unchanged one keeps it

// (an entry's identity among its siblings: its key, else its id - "" none)
static std::string entryIdentity(const json& entry)
{
    for (const char* field : { "key", "id" })
        if (const auto it = entry.find(field); it != entry.end()) {
            if (it->is_string() && !it->get_ref<const std::string&>().empty()) return it->get<std::string>();
            if (it->is_number()) return it->dump();
        }
    return {};
}

// (where under "#children" a child's own state is: its identity, then the component it uses - "0/3|switch",
// "0/key:wifi|switch"; a repeated keyed child's item index after its key, "0/key:row.2|cell")
static std::string ownKey(const std::string& path, const json& entry, int item)
{
    const std::string identity = entryIdentity(entry);
    const std::string at = identity.empty() ? path : parentOf(path) + "/key:" + identity + (item >= 0 ? "." + std::to_string(item) : "");
    return at + "|" + entry.value("use", std::string());
}

// (a child's own state: null - none)
static const json* ownStateOf(const json& state, const std::string& path, const json& entry, int item)
{
    const auto own = state.find("#children");
    if (own == state.end() || own->empty()) return nullptr;
    const auto slot = own->find(ownKey(path, entry, item));
    return slot == own->end() ? nullptr : &*slot;
}

static void ownState(const json& state, const std::string& path, const json& entry, int item, json& v)
{
    if (const json* own = ownStateOf(state, path, entry, item))
        for (const auto& [k, x] : own->items()) v[k] = x;
}

static void entryBinds(const json& entry, const json& pv, json& v)
{
    if (const auto bs = entry.find("bind"); bs != entry.end() && bs->is_object())
        for (const auto& [ck, p] : bs->items())
            if (p.is_string())
                if (const auto it = pv.find(p.get_ref<const std::string&>()); it != pv.end()) v[ck] = *it;
}

// (a repeated child: its item's fields, its index)
static void itemFields(const json& entry, int item, const json& pv, json& v)
{
    if (item < 0) return;
    v["index"] = item;
    if (const json* it = itemOf(entry, item, pv); it && it->is_object() && entry.contains("bindItem"))
        for (const auto& [ck, f] : entry["bindItem"].items())
            if (f.is_string() && it->contains(f.get<std::string>())) v[ck] = (*it)[f.get<std::string>()];
}

static void rootBound(const json& bindings, const json& state, json& v)
{
    const bool literal = std::all_of(bindings.begin(), bindings.end(), [](const json& binding) { return binding.is_string(); });
    // Literal addresses ignore the view; dynamic addresses keep the original snapshot.
    const json addressView = literal ? json() : v;
    for (const auto& [member, binding] : bindings.items()) {
        const std::string key = rootBindingKey(binding, addressView);
        if (!key.empty() && key != "#children")
            if (const auto value = state.find(key); value != state.end()) v[member] = *value;
    }
}

json Core::viewFrom(const Node& n, const json& pv) const
{
    if (n.path.empty()) return state;
    if (bindsAll(*n.entry) && !rootBindings(*n.entry)) return pv;
    json v = bindsAll(*n.entry) ? pv : n.def->value("state", json::object());
    if (!bindsAll(*n.entry)) {
        entryProps(*n.entry, v);
        ownState(state, n.path, *n.entry, n.item, v);
        entryBinds(*n.entry, pv, v);
        itemFields(*n.entry, n.item, pv, v);
    }
    if (const auto bindings = rootBindings(*n.entry)) rootBound(*bindings, state, v);
    return v;
}

// (one key of a source: v, where it has it)
static void keyFrom(const json& from, const std::string& k, json& v)
{
    if (const auto it = from.find(k); it != from.end()) v = *it;
}

static void bindKey(const json& entry, const json& pv, const std::string& k, json& v)
{
    if (const auto bs = entry.find("bind"); bs != entry.end() && bs->is_object())
        if (const auto p = bs->find(k); p != bs->end() && p->is_string()) keyFrom(pv, p->get_ref<const std::string&>(), v);
}

static void itemKey(const json& entry, int item, const json& pv, const std::string& k, json& v)
{
    if (item < 0) return;
    if (k == "index") v = item;
    if (const json* it = itemOf(entry, item, pv))
        if (const auto bi = entry.find("bindItem"); it->is_object() && bi != entry.end())
            if (const auto f = bi->find(k); f != bi->end() && f->is_string() && it->contains(f->get_ref<const std::string&>())) v = (*it)[f->get_ref<const std::string&>()];
}

// one key of a node's view, as viewFrom makes it - the last of its sources that has it (null: none has)
json Core::viewKey(const Node& n, const json& pv, const std::string& k) const
{
    if (rootBindings(*n.entry)) {
        const json view = viewFrom(n, pv);
        const auto value = view.find(k);
        return value == view.end() ? json() : *value;
    }
    if (bindsAll(*n.entry)) {
        const auto it = pv.find(k);
        return it == pv.end() ? json() : *it;
    }
    json v;
    if (const auto st = n.def->find("state"); st != n.def->end() && st->is_object()) keyFrom(*st, k, v);
    if (const auto pr = n.entry->find("props"); pr != n.entry->end() && pr->is_object()) keyFrom(*pr, k, v);
    if (const json* own = ownStateOf(state, n.path, *n.entry, n.item)) keyFrom(*own, k, v);
    bindKey(*n.entry, pv, k, v);
    itemKey(*n.entry, n.item, pv, k, v);
    return v;
}

const json Core::Node::noEntry = json::object();

const json& Core::Node::view() const
{
    static const json none = json::object();
    return viewP ? *viewP : none;
}

// a root key's share of what reads it: its fingerprint, as a root reference records it (0: no such key)
uint64_t Core::rootKeyShare(const std::string& key) const
{
    const auto value = rootKeys_->find(key);
    return value == rootKeys_->end() ? 0 : hashMix(value->second, 1);
}

// what a child's view is made from, key by key in order: its definition's state, its entry's props, its own state, what it
// binds of its parent's view (with its parent's fingerprints), its item's
struct Core::ViewSources {
    const json& def;
    const std::string& path;
    const json& entry;
    int item;
    const json& parentView;
    const std::map<std::string, uint64_t>& parentKeys;
};

// (each of a child's view's keys with its fingerprint, as viewFrom makes them - a key twice: the later wins, as in its view)
template <class F> void Core::eachViewKey(const ViewSources& v, const F& f) const
{
    if (const auto st = v.def.find("state"); st != v.def.end() && st->is_object())
        for (const auto& [k, x] : st->items()) f(k, hashJson(x));
    if (const auto pr = v.entry.find("props"); pr != v.entry.end() && pr->is_object())
        for (const auto& [k, x] : pr->items()) f(k, hashJson(x));
    if (const json* own = ownStateOf(state, v.path, v.entry, v.item))
        for (const auto& [k, x] : own->items()) f(k, hashJson(x));
    eachBoundKey(v, f);
    if (v.item >= 0) eachItemKey(v, f);
}

// (what a child binds of its parent's view: each key with its parent's fingerprint of it)
template <class F> void Core::eachBoundKey(const ViewSources& v, const F& f)
{
    const auto bs = v.entry.find("bind");
    if (bs == v.entry.end() || !bs->is_object()) return;
    for (const auto& [ck, p] : bs->items())
        if (p.is_string())
            if (const auto pv = v.parentView.find(p.get_ref<const std::string&>()); pv != v.parentView.end()) {
                const auto it = v.parentKeys.find(p.get_ref<const std::string&>());
                f(ck, it != v.parentKeys.end() ? it->second : hashJson(*pv));
            }
}

// (a repeated child's: its index, and the fields of its item it binds)
template <class F> void Core::eachItemKey(const ViewSources& v, const F& f)
{
    static const std::string index = "index";
    f(index, (size_t)v.item * 2654435761u + 7);
    const std::string each = v.entry.value("each", std::string());
    if (v.parentView.contains(each) && v.parentView[each].is_array() && v.item < (int)v.parentView[each].size()) {
        const json& it = v.parentView[each][(size_t)v.item];
        if (const auto bi = v.entry.find("bindItem"); it.is_object() && bi != v.entry.end())
            for (const auto& [ck, f2] : bi->items())
                if (f2.is_string() && it.contains(f2.get_ref<const std::string&>())) f(ck, hashJson(it[f2.get_ref<const std::string&>()]));
    }
}

Core::ViewOut Core::makeView(const json& def, const std::string& path, const json& entry, int item, const ViewOut* parent)
{
    OOIDGET_UI_TRACE("core.makeView");
    diagnostics::CorePhaseScope phaseTrace("core.instance.view", path);
    if (path.empty() || !parent) return rootView();
    // A root view already contains its same-named root references. Sharing it
    // preserves the entry's write-back mapping without copying the entire state.
    const auto rootRefs = rootBindings(entry);
    const auto redundantRootRefs = [&] {
        if (parent->view.get() != &state) return false;
        for (const auto& [member, binding] : rootRefs->items())
            if (!binding.is_string() || binding.get_ref<const std::string&>() != member) return false;
        return true;
    };
    if (bindsAll(entry) && (!rootRefs || redundantRootRefs())) {   // (all of its parent's: its parent's view and keys themselves)
        ViewOut o;
        o.view = parent->view;
        o.keys = parent->keys;
        o.hash = hashMix(parent->hash, hashText("*"));
        return o;
    }
    if (rootRefs) return rootBoundView(def, path, entry, item, *parent);
    return childView({ def, path, entry, item, *parent->view, *parent->keys });
}

// a root key's share of the root's hash: the root's hash is a sum over its keys, each key's share taken out and put back
// only when it changes, so an unchanged key's name is not hashed again
static uint64_t rootShare(const std::string& k, uint64_t fingerprint) { return hashMix(hashText(k), fingerprint); }

// the root's: the state itself - not copied - its keys' fingerprints kept in the same map each frame, updated in place.
// A host that reports its writes has only those keys fingerprinted again; any other has the whole state walked
Core::ViewOut Core::rootView()
{
    OOIDGET_UI_TRACE("core.makeView.root");
    ++rootFrame_;
    changedRootKeys_.clear();
    if (reportsChanges && !walkWhole_) {
        for (const auto& key : reported_) refreshRootKey(key);
        if (verifyChanges) walkRootKeys(true);
    } else {
        walkRootKeys(false);
        for (const auto& key : changedRootKeys_) stampKey(key);   // (changes found, not reported: their versions raised)
    }
    reported_.clear();
    walkWhole_ = !reportsChanges;
    const auto own = state.find("#children");
    const uint64_t ownHash = own != state.end() ? hashJson(*own) : 0;
    childStateChanged_ = ownHash != childStateHash_;
    childStateHash_ = ownHash;
    ViewOut o;
    o.hash = hashMix(kHashSeed, rootHashSum_);
    o.keys = rootKeys_;
    o.view = std::shared_ptr<const json>(std::shared_ptr<const json>(), &state);
    return o;
}

// a root key's fingerprint changed (or it came or went): in this frame's list, and in the misses when a reporting host's
// walk found it unreported
void Core::rootKeyChanged(const std::string& key, bool missed)
{
    changedRootKeys_.push_back(key);
    if (!missed) return;
    defaultsHeld_ = false;   // (a write missed may have been an erase)
    missedChanges.push_back(key);
    stampKey(key);
}

// The state and the kept fingerprints are both ordered by key, so they are walked side by side - a key added, changed or
// gone found in one pass, no lookups. verifying: after the reported keys' update, so what it finds was missed
void Core::walkRootKeys(bool verifying)
{
    auto& keys = *rootKeys_;
    const auto gone = [&](std::map<std::string, uint64_t>::iterator at) {
        rootKeyChanged(at->first, verifying);
        rootHashSum_ -= rootShare(at->first, at->second);
        return keys.erase(at);
    };
    auto at = keys.begin();
    for (const auto& [k, v] : state.items()) {
        if (k == "#children") continue;
        while (at != keys.end() && at->first < k) at = gone(at);
        const uint64_t fingerprint = hashJson(v);
        if (at != keys.end() && at->first == k) {
            if (at->second != fingerprint) {
                rootKeyChanged(k, verifying);
                rootHashSum_ += rootShare(k, fingerprint) - rootShare(k, at->second);
                at->second = fingerprint;
            }
        } else {
            at = keys.emplace_hint(at, k, fingerprint);
            rootKeyChanged(k, verifying);
            rootHashSum_ += rootShare(k, fingerprint);
        }
        ++at;
    }
    while (at != keys.end()) at = gone(at);
}

// one reported key's fingerprint made again from the state: a change listed only where it differs (a key reported twice
// is listed once)
void Core::refreshRootKey(const std::string& key)
{
    if (key == "#children") return;
    auto& keys = *rootKeys_;
    const auto value = state.find(key);
    const auto at = keys.find(key);
    if (value == state.end()) {
        if (at == keys.end()) return;
        rootHashSum_ -= rootShare(key, at->second);
        keys.erase(at);
        rootKeyChanged(key, false);
        return;
    }
    const uint64_t fingerprint = hashJson(*value);
    if (at != keys.end() && at->second == fingerprint) return;
    rootHashSum_ += rootShare(key, fingerprint) - (at != keys.end() ? rootShare(key, at->second) : 0);
    keys.insert_or_assign(at, key, fingerprint);
    rootKeyChanged(key, false);
}

// A child with root references (bindRoot). Literal root addresses and selected ordinary bindings have known inputs: a
// static one - no inherited view, no item - reuses its view before copying default state (which can contain large tables).
// Dynamic addresses, inherited views and repeated items retain the full path: the view made, its addresses resolved.
Core::ViewOut Core::rootBoundView(const json& def, const std::string& path, const json& entry, int item, const ViewOut& parent)
{
    const auto& bindings = *rootBindings(entry);
    const bool staticRoot = !bindsAll(entry) && item < 0 && !entry.contains("bindItem") && !entry.contains("each") &&
                            std::all_of(bindings.begin(), bindings.end(), [](const json& binding) { return binding.is_string(); });
    ooidget_ui::trace::Scope rootViewTrace(staticRoot ? "core.makeView.root.static" : "core.makeView.root.general", &path);
    uint64_t inputs = 0;
    uint64_t localInputs = 0;
    auto& cached = viewCache_[path];
    if (staticRoot && staticRootKept(cached, def, path, entry, parent, inputs, localInputs)) {   // (its view as its cache holds it, current this frame)
        cached.staticRootFrame = rootFrame_;
        ViewOut o;
        o.view = cached.view;
        o.keys = cached.keys;
        o.hash = cached.hash;
        o.rootRefs = cached.staticRootRefs;
        return o;
    }
    cached.staticRootValid = false;
    OOIDGET_UI_TRACE("core.makeView.root.resolve");
    const json& pvj = *parent.view;
    Node probe;
    probe.def = &def;
    probe.path = path;
    probe.entry = &entry;
    probe.item = item;
    json view = viewFrom(probe, pvj);
    const bool literal = std::all_of(bindings.begin(), bindings.end(), [](const json& binding) { return binding.is_string(); });
    json ordinary;
    if (!literal) {
        json ordinaryEntry = entry;
        ordinaryEntry.erase("bindRoot");
        probe.entry = &ordinaryEntry;
        ordinary = viewFrom(probe, pvj);
    }
    const auto refs = rootRefsOf(bindings, ordinary);
    auto keys = std::make_shared<std::map<std::string, uint64_t>>();
    uint64_t hash = kHashSeed;
    for (const auto& [key, value] : view.items()) {
        const auto h = hashJson(value);
        (*keys)[key] = h;
        hash = hashMix(hash, hashText(key));
        hash = hashMix(hash, h);
    }
    if (!cached.view || cached.hash != hash) {
        cached.view = std::make_shared<const json>(std::move(view));
        cached.keys = keys;
        cached.hash = hash;
        cached.sources = keys->size();
    }
    if (staticRoot) {
        cached.staticRootValid = true;
        cached.staticRootInputs = inputs;
        cached.staticRootLocalInputs = localInputs;
        cached.staticRootFrame = rootFrame_;
        cached.staticRootRefs = refs;
    }
    ViewOut o;
    o.rootRefs = refs;
    o.view = cached.view;
    o.keys = cached.keys;
    o.hash = cached.hash;
    return o;
}

// (the root keys a child's addresses name - evaluated from its ordinary view, when they are expressions - each with its share)
std::shared_ptr<const std::map<std::string, uint64_t>> Core::rootRefsOf(const json& bindings, const json& ordinaryView) const
{
    auto refs = std::make_shared<std::map<std::string, uint64_t>>();
    for (const auto& [member, binding] : bindings.items()) {
        const std::string key = rootBindingKey(binding, ordinaryView);
        if (!key.empty() && key != "#children") (*refs)[key] = rootKeyShare(key);
    }
    return refs;
}

// (a static root child kept, its cache current - true - or its inputs: its local ones - its definition, entry, own state and
// ordinary bindings - and those with the root keys it addresses. The order of these checks is the fast path's: cheapest first)
bool Core::staticRootKept(ViewCache& cached, const json& def, const std::string& path, const json& entry, const ViewOut& parent, uint64_t& inputs, uint64_t& localInputs)
{
    const uint64_t defHash = defHashOf(def);
    if (staticRootCurrent(cached, entry, parent, defHash)) return true;
    OOIDGET_UI_TRACE("core.makeView.root.inputs");
    inputs = localInputs = staticRootLocalInputs(cached, path, entry, parent, defHash);
    if (staticRootUntouched(cached, localInputs)) return true;
    for (const auto& [member, binding] : rootBindings(entry)->items()) {
        const auto& key = binding.get_ref<const std::string&>();
        if (key.empty() || key == "#children") continue;
        inputs = hashMix(inputs, rootKeyShare(key));
    }
    if (cached.staticRootValid && cached.staticRootInputs == inputs && cached.view) {
        cached.staticRootLocalInputs = localInputs;
        return true;
    }
    return false;
}

// (a root child as it was last frame - the same entry, definition and own state, and none of the root keys it binds, by root
// address or ordinary binding, changed: it keeps its view without hashing its inputs again)
bool Core::staticRootCurrent(const ViewCache& cached, const json& entry, const ViewOut& parent, uint64_t defHash) const
{
    return cached.staticRootValid && cached.view && cached.staticRootRefs && cached.staticRootFrame + 1 == rootFrame_ && parent.keys.get() == rootKeys_.get() && !childStateChanged_ &&
           parent.definitionHash && cached.entry == &entry && cached.entryOwnerHash == parent.definitionHash && cached.defHash == defHash && !readsChanged(nullptr, *cached.staticRootRefs, entry);
}

// (its local inputs as they were, current this frame - or the last, none of the root keys it addresses changed since)
bool Core::staticRootUntouched(const ViewCache& cached, uint64_t localInputs) const
{
    if (!cached.staticRootValid || cached.staticRootLocalInputs != localInputs || !cached.view || !cached.staticRootRefs) return false;
    if (cached.staticRootFrame == rootFrame_) return true;
    return cached.staticRootFrame + 1 == rootFrame_ && std::none_of(changedRootKeys_.begin(), changedRootKeys_.end(), [&](const std::string& key) { return cached.staticRootRefs->contains(key); });
}

// (a static root child's local inputs: its definition and entry - the entry's hash kept while its owner's is the same -,
// its own state, what its ordinary bindings read of its parent's view)
uint64_t Core::staticRootLocalInputs(ViewCache& cached, const std::string& path, const json& entry, const ViewOut& parent, uint64_t defHash)
{
    // The parent definition owns this entry. Its content fingerprint
    // also covers in-place edits and state-selected layout profiles.
    if (!parent.definitionHash || cached.entry != &entry || cached.entryOwnerHash != parent.definitionHash) {
        cached.entry = &entry;
        cached.entryOwnerHash = parent.definitionHash;
        cached.entryHash = hashJson(entry);
    }
    cached.defHash = defHash;
    uint64_t inputs = hashMix(defHash, cached.entryHash);
    if (const json* own = ownStateOf(state, path, entry, -1)) inputs = hashMix(inputs, hashMix(hashJson(*own), 1));   // (a static one: no item)
    const json& pvj = *parent.view;
    const auto& pk = *parent.keys;
    if (const auto ordinary = entry.find("bind"); ordinary != entry.end() && ordinary->is_object())
        for (const auto& [member, source] : ordinary->items())
            if (source.is_string()) {
                const auto& key = source.get_ref<const std::string&>();
                const auto value = pvj.find(key);
                if (value == pvj.end()) inputs = hashMix(inputs, 0);
                else {
                    const auto fingerprint = pk.find(key);
                    inputs = hashMix(inputs, hashMix(fingerprint == pk.end() ? hashJson(*value) : fingerprint->second, 1));
                }
            }
    return inputs;
}

// A child's view: its fingerprint streamed - no map made - from what it is made of; unchanged, last frame's view and keys
// as they were; changed, patched in place where it can be, else made anew
Core::ViewOut Core::childView(const ViewSources& v)
{
    ViewOut o;
    {
        OOIDGET_UI_TRACE("core.makeView.fingerprint");
        uint64_t hsh = kHashSeed;
        eachViewKey(v, [&](const std::string& k, uint64_t x) {
            hsh = hashMix(hsh, hashText(k));
            hsh = hashMix(hsh, x);
        });
        o.hash = hsh;
    }
    ViewCache& c = viewCache_[v.path];
    c.staticRootValid = false;
    if (c.view && c.keys && c.hash == o.hash) {
        o.view = c.view;
        o.keys = c.keys;
        return o;
    }
    Node probe;
    probe.def = &v.def;
    probe.path = v.path;
    probe.entry = &v.entry;
    probe.item = v.item;
    if (!patchView(c, v, probe, o.hash)) {
        auto keys = std::make_shared<std::map<std::string, uint64_t>>();
        size_t sources = 0;
        eachViewKey(v, [&](const std::string& k, uint64_t x) {
            (*keys)[k] = x;
            ++sources;
        });
        c.hash = o.hash;
        c.view = std::make_shared<const json>(viewFrom(probe, v.parentView));
        c.keys = keys;
        c.sources = sources;
    }
    o.view = c.view;
    o.keys = c.keys;
    return o;
}

// (changed, its keys the same and its view and keys held by no more than its cache and its node: the keys that moved
// written into both in place - a view binding a thousand keys, one of them moving each frame, is not made anew each
// frame. A key not there, or not as many as before: its keys changed - false, made anew)
bool Core::patchView(ViewCache& c, const ViewSources& v, const Node& probe, uint64_t hash)
{
    if (!c.view || !c.keys || c.view.use_count() > 2 || c.keys.use_count() > 2) return false;
    OOIDGET_UI_TRACE("core.makeView.patch");
    auto& keys = const_cast<std::map<std::string, uint64_t>&>(*c.keys);   // (made here, shared with no one else - as counted)
    std::vector<const std::string*> moved;
    size_t count = 0;
    bool same = true;
    eachViewKey(v, [&](const std::string& k, uint64_t x) {
        ++count;
        if (!same) return;
        const auto it = keys.find(k);
        if (it == keys.end()) {
            same = false;
            return;
        }
        if (it->second != x) {
            it->second = x;
            moved.push_back(&it->first);
        }
    });
    if (!same || count != c.sources) return false;
    json& view = const_cast<json&>(*c.view);
    for (const std::string* k : moved) {
        json x = viewKey(probe, v.parentView, *k);
        if (x.is_null()) view.erase(*k);
        else view[*k] = std::move(x);
    }
    c.hash = hash;
    return true;
}

// (the profile a "layoutProfile" names: its name as written, else its expression's value - "" none)
std::string Core::profileName(const json& def, const json& profiles, const json& view, const std::string& source, Rect box, float zoom)
{
    if (profiles.contains(source)) return source;
    std::string name;
    const json u = { { "w", box.w / zoom }, { "h", box.h / zoom } };
    if (const auto f = wexpr::cached(source)) {
        const auto value = (*f)(wexpr::Scope{ &view, &u, nullptr });
        if (value.k != wexpr::Val::Undef && value.k != wexpr::Val::Null) name = value.toString();
    } else {
        const std::string value = js(ensureScript(def), "__layoutProfile", json::array({ view, u, json::object() }).dump(), { "s, ui, m", source });
        const json result = json::parse(value.empty() ? "null" : value, nullptr, false);
        if (result.is_string()) name = result.get<std::string>();
    }
    return name;
}

const json& Core::profiledDef(const json& def, const json& view, Rect box, float zoom)
{
    const auto profiles = def.find("layoutProfiles"), selection = def.find("layoutProfile");
    if (profiles == def.end() || !profiles->is_object() || selection == def.end() || !selection->is_string()) return def;
    const std::string name = profileName(def, *profiles, view, selection->get<std::string>(), box, zoom);
    if (name.empty() || !profiles->contains(name)) return def;
    const uint64_t hash = defHashOf(def);
    auto& cached = profiled_[{ &def, name }];
    if (cached.second.is_null() || cached.first != hash) {
        json result;
        std::string why;
        if (!layout::applyProfile(def, name, result, why)) error = why;
        cached = { hash, std::move(result) };
    }
    return cached.second;
}

const std::unordered_set<std::string>& Core::subtreeRefsOf(Node& n)
{
    if (!n.subtreeRefs) {
        auto refs = std::make_shared<std::unordered_set<std::string>>();
        if (n.rootRefs)
            for (const auto& [key, hash] : *n.rootRefs) refs->insert(key);
        for (auto& child : n.kids)
            if (!child.hidden) {
                const auto& below = subtreeRefsOf(child);
                refs->insert(below.begin(), below.end());
            }
        n.subtreeRefs = std::move(refs);
    }
    return *n.subtreeRefs;
}

namespace {
using KeySet = std::unordered_set<std::string>;

// (the state keys one value reads, added to keys: true when that is known - a number, or an expression the evaluator
// compiles reading s.name only; false for one the script evaluates, or one reading s some other way)
bool addReads(const json& v, KeySet& keys)
{
    if (!v.is_string()) return true;
    const auto* r = wexpr::readsOf(v.get_ref<const std::string&>());
    if (!r || r->all) return false;
    keys.insert(r->keys.begin(), r->keys.end());
    return true;
}

bool addEachReads(const json& o, KeySet& keys)
{
    return !o.is_object() || std::all_of(o.begin(), o.end(), [&](const json& v) { return addReads(v, keys); });
}

// (what a child entry's place reads: its when, basis, x, y and frame; false for a repeated one, laid out by its count and
// its own views)
bool addEntryReads(const json& e, KeySet& keys)
{
    if (e.contains("each")) return false;
    for (const char* k : { "when", "basis", "x", "y" })
        if (const auto v = e.find(k); v != e.end() && !addReads(*v, keys)) return false;
    const auto f = e.find("frame");
    return f == e.end() || addEachReads(*f, keys);
}

// (a layout that keeps state of its own - arranged, in regions, virtual: never held)
bool layoutKeepsState(const json& def)
{
    if (flag(def, "virtual")) return true;
    const auto L = def.find("layout");
    return L != def.end() && L->is_object() && (L->contains("arrange") || L->contains("regions"));
}
}   // namespace

const std::unordered_set<std::string>* Core::layoutReadsOf(const json& def)
{
    const uint64_t hash = defHashOf(def);
    auto& [madeFrom, reads] = layoutReads_[&def];
    if (madeFrom == hash && madeFrom) return reads.get();
    madeFrom = hash;
    reads.reset();
    if (layoutKeepsState(def)) return nullptr;
    auto keys = std::make_shared<KeySet>();
    if (const auto sc = def.find("scroll"); sc != def.end() && !addEachReads(*sc, *keys)) return nullptr;
    const auto children = def.find("children");
    if (children != def.end() && children->is_array() && !std::all_of(children->begin(), children->end(), [&](const json& e) { return addEntryReads(e, *keys); })) return nullptr;
    reads = std::move(keys);
    return reads.get();
}

Core::ViewCache* Core::heldView(const Node& k, const json& def, const json& entry, uint64_t ownerHash)
{
    const auto c = viewCache_.find(k.path);
    if (c == viewCache_.end()) return nullptr;
    auto& cached = c->second;
    const bool current = cached.staticRootValid && cached.staticRootRefs && cached.staticRootFrame + 1 == rootFrame_ && cached.view == k.viewP;
    const bool same = cached.entry == &entry && cached.entryOwnerHash == ownerHash && cached.defHash == defHashOf(def);
    return current && same ? &cached : nullptr;
}

// (a key that changed this frame read by subtree - when there is one - or bound: by root address, or by the entry's ordinary binding)
bool Core::readsChanged(const std::unordered_set<std::string>* subtree, const std::map<std::string, uint64_t>& bound, const json& entry) const
{
    const auto bind = entry.find("bind");
    const auto binds = [&](const std::string& key) {
        return bind != entry.end() && bind->is_object() &&
               std::any_of(bind->begin(), bind->end(), [&](const json& source) { return source.is_string() && source.get_ref<const std::string&>() == key; });
    };
    return std::any_of(changedRootKeys_.begin(), changedRootKeys_.end(), [&](const std::string& key) { return (subtree && subtree->contains(key)) || bound.contains(key) || binds(key); });
}

bool Core::untouched(Node& k, const json& def, const json& entry, uint64_t ownerHash)
{
    // (current last frame, its view reused then by the root-binding path, and still the same definition and entry)
    if (childStateChanged_ || !k.buildKey || k.def != &def || k.laidOut + 1 != rootFrame_ || k.referencesFrame + 1 != rootFrame_) return false;
    ViewCache* cached = heldView(k, def, entry, ownerHash);
    // (and no key that changed is one its subtree reads, or one its view binds - by root address or ordinary binding)
    if (!cached || readsChanged(&subtreeRefsOf(k), *cached->staticRootRefs, entry)) return false;
    cached->staticRootFrame = rootFrame_;
    k.referencesFrame = k.laidOut = rootFrame_;
    ++subtreesKept;
    return true;
}

// A node being built: its definition and path, its box and zoom, its view (s), its size in its own units, the ui its layout
// reads (u: w and h; presentation and detail, the one its parent arranged it in; its layout profile), and its children -
// each entry once, or once an item of its array - with their views, whether hidden, and its scroll
struct Core::BuildPass {
    using Kid = ListedKid;
    Node& n;
    const json& def;
    const std::string& path;
    const Rect r;
    const float z;
    const json& s;
    const double W, H;
    json u;
    std::vector<Kid> kids;
    std::vector<ViewOut> vouts;
    std::vector<bool> hidden;
    json sc;
    json m = json::object();   // (its motions as this layout steps them: its children's "when" and frames read them)
    bool moving = false;   // (one of them still on its way)
    double sx = 0, sy = 0;
    bool virt = false;   // (a long list: only the children it shows are built, and a view made only when asked for)
    BuildPass(Node& node, const json& d, const std::string& p, Rect box, float zoom)
        : n(node), def(d), path(p), r(box), z(zoom), s(*node.viewP), W(box.w / zoom), H(box.h / zoom), u({ { "w", W }, { "h", H } })
    {
        if (const auto pr = def.find("__presentation"); pr != def.end()) {
            u["presentation"] = (*pr)["id"];
            u["detail"] = (*pr)["detail"];
        }
        if (def.contains("__layoutProfile")) u["layoutProfile"] = def["__layoutProfile"];
    }
};

// A container's regions laid out: declared in order, each by its id (names), those shown - their when true - as items of a
// column, their boxes (rectangles); each region's plan - its layout, its track set, the children shown in it as items - and
// the widths auto tracks share across regions using the same track set and width
struct Core::RegionLayout {
    struct Plan {
        size_t index;
        std::array<double, 4> box;
        json layout;
        std::string track;
        std::vector<size_t> shown;
        std::vector<layout::Item> items;
    };
    const json& declared;
    std::map<std::string, size_t> names;
    std::vector<size_t> shownRegions;
    std::vector<layout::Item> regionItems;
    std::map<size_t, std::array<double, 4>> rectangles;
    std::vector<Plan> plans;
    std::map<std::tuple<std::string, double, double>, std::vector<double>> shared;
};

// (a collapsing child's opacity: its share of its room above least, squared - faint as it goes)
static float collapsedOpacity(double fade, double least) { return fade < 1 ? (float)std::pow(std::max(0.0, (fade - least) / (1 - least)), 2) : 1.f; }

namespace {
// (a draw node moved by dx, dy - a node laid out the same elsewhere: a scroll moved it - each op's place with it)
void moveRect(Rect& r, float dx, float dy)
{
    r.x += dx;
    r.y += dy;
}
void moveOutline(std::vector<float>& xy, float dx, float dy)
{
    for (size_t i = 0; i + 1 < xy.size(); i += 2) {
        xy[i] += dx;
        xy[i + 1] += dy;
    }
}
void moveNode(DrawNode& n, float dx, float dy);
void moveOp(DrawOp& op, float dx, float dy)
{
    moveRect(op.rect, dx, dy);
    if (auto* s = std::get_if<ShapeOp>(&op.as)) {
        moveRect(s->box, dx, dy);
        moveRect(s->clip, dx, dy);
        moveOutline(s->outline, dx, dy);
    } else if (auto* i = std::get_if<ImageOp>(&op.as)) moveOutline(i->outline, dx, dy);
    else if (auto* t = std::get_if<TextOp>(&op.as)) moveRect(t->box, dx, dy);
    else if (auto* r = std::get_if<RunsOp>(&op.as)) {
        for (auto& g : r->glyphs) moveRect(g.at, dx, dy);
        for (auto& f : r->fills) moveRect(f.r, dx, dy);
        for (auto& l : r->lines) {
            l.x += dx;
            l.baseline += dy;
        }
        moveRect(r->clipBox, dx, dy);
    } else if (auto* g = std::get_if<GroupOp>(&op.as); g && g->node) {
        auto moved = std::make_shared<DrawNode>(*g->node);
        moveNode(*moved, dx, dy);
        g->node = std::move(moved);
    }   // (an SVG's texts, the host's ops: placed by the op's rect)
}
DrawSegments movedSegments(const DrawSegments& segs, float dx, float dy)
{
    DrawSegments out = segs;
    for (auto& s : out)
        if (s.ops) {
            auto ops = std::make_shared<DrawOps>(*s.ops);
            for (auto& op : *ops) moveOp(op, dx, dy);
            s.ops = std::move(ops);
        }
    return out;
}
void moveNode(DrawNode& n, float dx, float dy)
{
    moveRect(n.rect, dx, dy);
    if (n.body) n.body = std::make_shared<const DrawSegments>(movedSegments(*n.body, dx, dy));
    n.text = movedSegments(n.text, dx, dy);
    for (auto& k : n.kids) moveNode(k, dx, dy);
}
// (a place's fraction of a device pixel, exactly - negative places too: two places share it only a whole number of device
// pixels apart, and are snapped to the pixels alike; no bucket of nearby fractions, which could straddle a snap's edge)
float devicePhase(float v, float scale)
{
    const float d = v * scale;
    return d - std::floor(d);
}
}

// (what a node's children's places are worked out from - its definition, path, box and zoom, the children's own states and
// the frame's settings: its layout's key. With its view, its build key. Of its place, its fraction of a device pixel alone:
// moved whole pixels - scrolled - it is laid out the same, its subtree kept and moved there - moveBuilt)
uint64_t Core::layoutKeyOf(const json& def, const std::string& path, Rect r, float z)
{
    uint64_t lk = hashMix(defHashOf(def), ownHash_);
    lk = hashMix(lk, hashText(path));
    for (const float v : { devicePhase(r.x, pixelScale_), devicePhase(r.y, pixelScale_), r.w, r.h, z }) lk = hashMix(lk, hashFloat(v));
    if (envHash_) lk = hashMix(lk, envHash_);
    if (resizing) lk = hashMix(lk, 1);   // (a resize's end: arranged containers settle to their best, so nothing built during it is kept)
    if (!glideFrom_.empty()) lk = hashMix(lk, hashFloat(glideE_));
    return lk;
}

// (every root key a subtree read - it and its shown descendants - as it read it)
bool Core::referencesCurrent(const Node& node) const
{
    if (node.rootRefs)
        for (const auto& [key, hash] : *node.rootRefs)
            if (rootKeyShare(key) != hash) return false;
    for (const auto& child : node.kids)
        if (!child.hidden && !referencesCurrent(child)) return false;
    return true;
}

// (checked last frame and none of the keys changed since read anywhere in it: still current, with no walk)
bool Core::referencesUnchanged(Node& n)
{
    if (!n.referencesFrame || n.referencesFrame + 1 != rootFrame_) return false;
    if (changedRootKeys_.empty()) return true;
    const auto& refs = subtreeRefsOf(n);
    return std::none_of(changedRootKeys_.begin(), changedRootKeys_.end(), [&](const std::string& key) { return refs.contains(key); });
}

// (its subtree kept as it was built: this frame's view, entry and item its own)
void Core::keepBuilt(Node& n, const json& entry, int item, const ViewOut& vo)
{
    n.referencesFrame = rootFrame_;
    if (n.rootRefs != vo.rootRefs) n.subtreeRefs.reset();
    n.rootRefs = vo.rootRefs;
    n.viewP = vo.view;
    n.viewHash = vo.hash;
    n.keyHash = vo.keys;
    n.entry = &entry;
    n.item = item;
    n.hidden = false;
    n.overlay = flag(entry, "overlay");
    n.laidOut = rootFrame_;
    ++subtreesKept;
}

// (its layout as last frame left it - the same layout key and definition, at the same place, laid out then, no glide on its way)
bool Core::laidOutLastFrame(const Node& n, const json& def, uint64_t lk, Rect r) const
{ return n.layoutKey == lk && n.r.x == r.x && n.r.y == r.y && n.laidOut && n.laidOut + 1 == rootFrame_ && n.def == &def && glideFrom_.empty(); }

// (a subtree kept as built, moved by dx, dy: its nodes' boxes - the hidden's too -, their last evaluations and the places
// they drew; what each kept of its own, Retained, moved as it is evaluated - Retained::At)
void Core::moveBuilt(Node& n, float dx, float dy)
{
    if (dx == 0 && dy == 0) return;
    n.r.x += dx;
    n.r.y += dy;
    moveNode(n.evaluated.d, dx, dy);
    for (auto& d : n.evaluated.drawn) moveRect(d.r, dx, dy);
    for (auto& k : n.kids) moveBuilt(k, dx, dy);
}

namespace {
// (build's last act: each child as it leaves them - built again or kept, its entry, item and fade set - numbered anew, so
// evaluated again; not when its layout was held, a child then numbered anew only where its own view was made anew)
template <class N> struct Renumber {
    N& n;
    uint64_t& serial;
    bool all = true;
    ~Renumber()
    {
        if (all)
            for (auto& k : n.kids) k.built = ++serial;
    }
};
}

void Core::build(Node& n, const json& sourceDef, const std::string& path, const json& entry, int item, const ViewOut& vo, Rect r, float z)
{
    const json& def = profiledDef(sourceDef, *vo.view, r, z);
    ooidget_ui::trace::Scope buildTrace("core.build", &path);
    diagnostics::CorePhaseScope phaseTrace("core.instance.build", path);
    // (its subtree kept as it was built when what it was built from is the same: its definition, its view - every key -,
    // its box and zoom, and the children's own states; a change anywhere else costs it nothing)
    // (its layout's key: all of that but its view - the same, and its layout reading none of the keys that changed, its
    // children keep their places)
    const uint64_t lk = layoutKeyOf(def, path, r, z);
    const uint64_t bk = hashMix(lk, vo.hash);
    const bool referencesKept = referencesUnchanged(n);
    if (n.buildKey == bk && !n.movingLayout && n.def == &def && n.path == path && (referencesKept || referencesCurrent(n))) {
        moveBuilt(n, r.x - n.r.x, r.y - n.r.y);   // (the same but moved whole pixels: scrolled)
        keepBuilt(n, entry, item, vo);
        return;
    }
    // (its layout as last frame left it, read before this build changes it)
    const bool layoutHeld = laidOutLastFrame(n, def, lk, r);
    const float heldW = n.contentW, heldH = n.contentH;
    n.layoutKey = lk;
    n.laidOut = rootFrame_;
    n.referencesFrame = 0;
    n.subtreeRefs.reset();
    n.buildKey = bk;
    n.stack.clear();   // (its children built again: the stack its last drawing made no longer theirs)
    ++subtreesBuilt;
    // (changed: it, and each child as this leaves it - built again or kept, its entry, item and fade set here - evaluated again)
    n.built = ++buildSerial_;
    Renumber<Node> renumber{ n, buildSerial_ };
    const Grid heldGrid = path.empty() ? rootGrid_ : Grid{};
    if (path.empty()) rootGrid_ = {};   // (the root built again: its grid, if it has one, set as it is laid out)
    // (its children kept, not cleared: each is built again only where what it was built from changed - a value moving at the
    // root rebuilds the parts that read it, not the whole tree under it)
    n.def = &def;
    n.path = path;
    n.r = r;
    n.z = z;
    n.entry = &entry;
    n.item = item;
    n.hidden = false;
    n.contentW = n.contentH = 0;
    n.overlay = flag(entry, "overlay");
    n.scriptKey = ensureScript(def);
    n.defKey = defKeyOf(def, n.scriptKey);
    n.viewP = vo.view;
    n.viewHash = vo.hash;
    n.keyHash = vo.keys;
    n.rootRefs = vo.rootRefs;
    BuildPass b(n, def, path, r, z);
    listChildren(b);
    // (motions may place its children: its layout is not held over a change they follow)
    if (!movesChildren(def) && layoutHeld && layoutHolds(b)) {
        renumber.all = false;
        holdLayout(b, heldW, heldH, heldGrid);
    } else {
        layOut(b);
    }
    // (placed by a motion still on its way - or a part of it is -: built again next frame, never kept)
    n.movingLayout = b.moving || std::any_of(n.kids.begin(), n.kids.end(), [](const Node& k) { return !k.hidden && k.movingLayout; });
}

// (whether a definition has motions and children placed: their frames may read them)
bool Core::movesChildren(const json& def)
{
    if (!def.contains("motions") && !def.contains("motion")) return false;
    const auto children = def.find("children");
    return children != def.end() && std::any_of(children->begin(), children->end(), [](const json& e) { return e.contains("frame") || e.contains("frameItem") || e.contains("when"); });
}

// (the children listed for a node still its children: listed under its definition, each repeated entry's array as long)
bool Core::listedStill(const BuildPass& b, const ListedKids& l) const
{
    if (l.def != &b.def) return false;
    return std::all_of(l.each.begin(), l.each.end(), [&](const auto& each) {
        const auto items = b.s.find((*each.first)["each"].template get_ref<const std::string&>());
        return (items != b.s.end() && items->is_array() ? items->size() : 0) == each.second;
    });
}

// (its children: each entry once, or once an item of its array, resolved in the scope it is used in; an unknown one left
// out. As last listed while the definitions are held and its own are the same - listedStill)
void Core::listChildren(BuildPass& b)
{
    ListedKids* listed = listsHeld_ ? &listed_[b.path] : nullptr;
    if (listed && listedStill(b, *listed)) {
        b.kids = listed->kids;
        return;
    }
    ListedKids made{ &b.def, {}, {} };
    static const json noKids = json::array();
    const json& children = b.def.contains("children") ? b.def["children"] : noKids;
    for (size_t i = 0; i < children.size(); ++i) {
        const json& k = children[i];
        const json* cd = resolveIn_ ? resolveIn_(k.value("use", std::string()), scopeOf(b.def), k.contains("tokenOverrides") ? &k["tokenOverrides"] : nullptr) : nullptr;
        if (!cd) continue;
        const std::string base = b.path.empty() ? std::to_string(i) : b.path + "/" + std::to_string(i);
        if (k.contains("each")) {
            const std::string each = k["each"].get<std::string>();
            const size_t cnt = b.s.contains(each) && b.s[each].is_array() ? b.s[each].size() : 0;
            made.each.emplace_back(&k, cnt);
            for (size_t j = 0; j < cnt; ++j) b.kids.push_back({ cd, &k, base + "." + std::to_string(j), (int)j });
        } else b.kids.push_back({ cd, &k, base, -1 });
    }
    if (!listed) return;
    made.kids = b.kids;
    *listed = std::move(made);
}

// (its layout held as last frame left it: the same children, at the root's view, its layout reading none of the keys that changed)
bool Core::layoutHolds(BuildPass& b)
{
    const Node& n = b.n;
    const auto& kids = b.kids;
    if (n.kids.size() != kids.size() || n.viewP.get() != &state) return false;
    for (size_t i = 0; i < kids.size(); ++i)
        if (n.kids[i].def != kids[i].def || n.kids[i].path != kids[i].path) return false;
    const auto* reads = layoutReadsOf(b.def);
    return reads && std::none_of(changedRootKeys_.begin(), changedRootKeys_.end(), [&](const std::string& key) { return reads->contains(key); });
}

// (laid out as last frame: each child shown keeps its box, built again only where its own view changed; the hidden stay
// hidden, their when reading nothing that changed)
void Core::holdLayout(BuildPass& b, float heldW, float heldH, const Grid& heldGrid)
{
    Node& n = b.n;
    const auto& kids = b.kids;
    n.contentW = heldW;
    n.contentH = heldH;
    if (b.path.empty()) rootGrid_ = heldGrid;
    const ViewOut self{ n.viewP, n.viewHash, n.keyHash, {}, defHashOf(b.def) };
    for (size_t i = 0; i < kids.size(); ++i) {
        Node& k = n.kids[i];
        if (k.hidden || untouched(k, *kids[i].def, *kids[i].entry, self.definitionHash)) continue;
        const json* viewWas = k.viewP.get();
        build(k, *kids[i].def, kids[i].path, *kids[i].entry, kids[i].item, makeView(*kids[i].def, kids[i].path, *kids[i].entry, kids[i].item, &self), k.r, k.z);
        if (k.viewP.get() != viewWas) k.built = ++buildSerial_;   // (a view of its own made anew: what its evaluation held of the old one goes)
    }
    ++layoutsHeld;
}

// (its children laid out afresh: their views, whether shown, its scroll; then in its regions, at their frames - no layout -,
// or in its row, column, grid or arrangement)
void Core::layOut(BuildPass& b)
{
    b.n.kids.resize(b.kids.size());
    b.vouts.resize(b.kids.size());
    b.hidden.assign(b.kids.size(), false);
    if (movesChildren(b.def)) {
        const bool before = std::exchange(animating_, false);
        b.m = stepMotions(b.n, *b.n.viewP);
        b.moving = animating_;
        animating_ |= before;
    }
    b.virt = flag(b.def, "virtual");
    for (size_t i = 0; i < b.kids.size(); ++i) {
        const json& entry = *b.kids[i].entry;
        if (!b.virt) childViewOf(b, i);
        if (entry.contains("when")) b.hidden[i] = !condition(entry["when"], basisView(b, i), b.u, &b.m);
    }
    b.sc = b.def.value("scroll", json::object());
    b.sx = b.sc.contains("x") ? num(b.sc["x"], b.s, b.u, 0) : 0;
    b.sy = b.sc.contains("y") ? num(b.sc["y"], b.s, b.u, 0) : 0;
    json L = b.def.value("layout", json());
    if (L.is_object() && L.contains("regions") && L["regions"].is_array() && !L["regions"].empty()) {
        if (layoutRegions(b, L)) return;
        error = "layout.regions requires unique nonempty ids";
    }
    L = trackLayout(L, L);
    if (!L.is_object()) layoutFrames(b);   // (each at its frame - anchored - or x / y at its own size)
    else layoutFlow(b, L);
}

// (child i's view, made when first asked for: every child's as a list is laid out, a virtual list's only where its
// layout reads it or the child is built)
const Core::ViewOut& Core::childViewOf(BuildPass& b, size_t i)
{
    ViewOut& v = b.vouts[i];
    if (!v.view) {
        const ViewOut self{ b.n.viewP, b.n.viewHash, b.n.keyHash, {}, defHashOf(b.def) };
        const auto& kid = b.kids[i];
        v = makeView(*kid.def, kid.path, *kid.entry, kid.item, &self);
    }
    return v;
}

// (what a child's "when" and basis read: a repeated one's own view, else its parent's)
const json& Core::basisView(BuildPass& b, size_t i) { return b.kids[i].item >= 0 ? *childViewOf(b, i).view : b.s; }

// (a child placed: its box from x, y, w, h in its parent's units - laid out at w x h, drawn scale that much smaller about its
// centre; gliding, from where it was toward its place - and built there; a virtual list's child out of sight placed, not built)
void Core::placeChild(BuildPass& b, size_t i, double x, double y, double w, double h, double scale)
{
    Node& n = b.n;
    n.contentW = std::max(n.contentW, (float)(x + b.sx + w));
    n.contentH = std::max(n.contentH, (float)(y + b.sy + h));
    const double cx = x + w / 2, cy = y + h / 2, dw = w * scale, dh = h * scale;
    Rect kr{ b.r.x + (float)((cx - dw / 2) * b.z), b.r.y + (float)((cy - dh / 2) * b.z), (float)(dw * b.z), (float)(dh * b.z) };
    if (const auto from = glideFrom_.find(b.kids[i].path); from != glideFrom_.end()) {
        const Rect& f = from->second;
        const float rz = root_.z, e = glideE_;
        kr = { root_.r.x + f.x * rz + (kr.x - root_.r.x - f.x * rz) * e, root_.r.y + f.y * rz + (kr.y - root_.r.y - f.y * rz) * e, f.w * rz + (kr.w - f.w * rz) * e, f.h * rz + (kr.h - f.h * rz) * e };
    }
    const float kz = b.z * (float)scale;
    const Rect& r = b.r;
    if (b.virt && (kr.y + kr.h < r.y || kr.y > r.y + r.h || kr.x + kr.w < r.x || kr.x > r.x + r.w)) {
        Node& k = hideChild(b, i);
        k.r = kr;
        k.z = kz;
        k.entry = b.kids[i].entry;
        k.item = b.kids[i].item;
        k.viewP = b.vouts[i].view;
        k.viewHash = b.vouts[i].hash;
        k.keyHash = b.vouts[i].keys;
        return;
    }
    build(n.kids[i], *b.kids[i].def, b.kids[i].path, *b.kids[i].entry, b.kids[i].item, childViewOf(b, i), kr, kz);
}

// (a child not built this frame - its when false, given way, out of sight - holds nothing of an earlier one: its subtree
// and its key gone, as a node never built, so nothing walking the tree finds, hits or draws a part of it as it was; its
// definition and path its own. In a layout, its fade and opacity reset)
Core::Node& Core::hideChild(BuildPass& b, size_t i, bool inLayout)
{
    Node& k = b.n.kids[i];
    k.hidden = true;
    k.kids.clear();
    k.buildKey = 0;
    k.def = b.kids[i].def;
    k.path = b.kids[i].path;
    if (inLayout) k.fade = k.opacity = 1;
    return k;
}

// (a child's box in a box w x h: at its frame - anchored - or at x / y at its own size; a repeated one's frameItem read in
// its own view; u, the ui its expressions read)
std::array<double, 4> Core::childFrame(BuildPass& b, size_t i, const json& u, double w, double h)
{
    const json& e = *b.kids[i].entry;
    const json size = b.kids[i].def->value("size", json::array({ 32, 32 }));
    std::array<double, 4> f{ num(e.value("x", json(0)), b.s, u, 0), num(e.value("y", json(0)), b.s, u, 0), size[0].get<double>(), size[1].get<double>() };
    if (e.contains("frame")) f = frameBox(e["frame"], w, h, [&](const json& v) { return num(v, b.s, u, 0, &b.m); });
    if (e.contains("frameItem") && b.kids[i].item >= 0) f = frameBox(e["frameItem"], w, h, [&](const json& v) { return num(v, *childViewOf(b, i).view, u, 0, &b.m); });
    return f;
}

// Named tracks align related regions without inserting containers into the child tree: a grid's columns or rows named, the
// track set of that name in the container's layout (from)
json Core::trackLayout(json layout, const json& from)
{
    if (!layout.is_object() || !layout.contains("grid") || !layout["grid"].is_object()) return layout;
    for (const char* axis : { "columns", "rows" })
        if (layout["grid"].contains(axis) && layout["grid"][axis].is_string()) {
            const std::string name = layout["grid"][axis].get<std::string>();
            const json tracks = from.is_object() ? from.value("tracks", json::object()) : json::object();
            if (tracks.is_object() && tracks.contains(name) && tracks[name].is_array()) layout["grid"][axis] = tracks[name];
            else error = "unknown layout track set: " + name;
        }
    return layout;
}

// (each child at its frame, or x / y at its own size: no layout here, so none collapsing)
void Core::layoutFrames(BuildPass& b)
{
    for (size_t i = 0; i < b.kids.size(); ++i) {
        if (b.hidden[i]) {
            hideChild(b, i);
            continue;
        }
        b.n.kids[i].fade = b.n.kids[i].opacity = 1;
        const auto f = childFrame(b, i, b.u, b.W, b.H);
        placeChild(b, i, f[0] - b.sx, f[1] - b.sy, f[2], f[3]);
    }
}

// (an arranged container's choice - its lines, presentations, places - kept under key. While the host resizes, what it showed
// is held for a margin; a new arrangement glides there from where the parts were - built again next frame: its key was taken
// before the glide began. Each child shown in the presentation chosen: its own content)
layout::Arranged Core::arrangeChildren(BuildPass& b, const std::string& key, const layout::Container& c, double w, double h, const std::vector<size_t>& shown, const std::vector<layout::Item>& items)
{
    auto& last = arranged_[key];
    const bool same = last.kids == shown;
    auto a = layout::arrangeBoxes(c, w, h, items, resizing && same ? &last.a : nullptr);
    if (same && !last.a.lines.empty() && (a.lines != last.a.lines || a.shown != last.a.shown || a.placed != last.a.placed)) {
        startGlide();
        b.n.buildKey = 0;
    }
    last.kids = shown;
    last.a = a;
    for (size_t j = 0; j < shown.size(); ++j)
        if (a.shown[j] >= 0) b.kids[shown[j]].def = &presentedDef(*b.kids[shown[j]].def, a.shown[j]);
    return a;
}

// (a row or column that scrolls along its length: laid out as long as its items need, never squeezed to its box (w x h) -
// what goes past it is scrolled to, as a CSS overflow container's content)
static void scrolledLength(const layout::Container& C, const json& scroll, const std::vector<layout::Item>& items, double& w, double& h)
{
    const bool col = C.dir == layout::Dir::Column;
    double need = (col ? C.rowGap : C.colGap) * std::max(0.0, (double)items.size() - 1) + (col ? C.pad[0] + C.pad[2] : C.pad[1] + C.pad[3]);
    for (const auto& it : items) need += it.basis ? *it.basis : it.size[col ? 1 : 0];
    if (col && scroll.contains("y")) h = std::max(h, need);
    else if (!col && scroll.contains("x")) w = std::max(w, need);
}

// (rows, columns and grids by layoutBoxes; a collapsing child laid out at its own size, centred on what is left of its
// room, and drawn scaled about that centre)
void Core::layoutFlow(BuildPass& b, const json& L)
{
    layout::Container C = layout::containerOf(arrangeEvaluated(L, b.s, b.u), &tokens);
    C.arrange.orientation = orientation_;
    std::vector<size_t> shown;
    std::vector<layout::Item> items;
    flowItems(b, C, shown, items);
    double lw = b.W, lh = b.H;
    if (b.def.contains("scroll") && !C.grid) scrolledLength(C, b.sc, items, lw, lh);
    // (an arranged container: its choice, laid out at its scale - each child at its size, drawn that much smaller)
    double scale = 1;
    std::vector<layout::Placed> boxes;
    if (C.arrange.on && C.wrap && !C.grid) {
        auto a = arrangeChildren(b, b.path, C, lw, lh, shown, items);
        scale = a.scale;
        boxes = std::move(a.boxes);
    } else boxes = layout::layoutBoxes(C, lw, lh, items);
    if (b.path.empty() && C.grid) keepRootGrid(b, C, lw, lh, items);
    placeFlowed(b, shown, items, boxes, scale);
}

// (a flowed container's children shown, as items: each at its size, its basis read in its view, its presentations offered
// when it is arranged; the hidden out)
void Core::flowItems(BuildPass& b, const layout::Container& C, std::vector<size_t>& shown, std::vector<layout::Item>& items)
{
    static const json defaultSize = json::array({ 32, 32 });
    shown.reserve(b.kids.size());
    items.reserve(b.kids.size());
    for (size_t i = 0; i < b.kids.size(); ++i) {
        if (b.hidden[i]) {
            hideChild(b, i, true);
            continue;
        }
        const json& e = *b.kids[i].entry;
        const auto sz = b.kids[i].def->find("size");
        const json& size = sz != b.kids[i].def->end() ? *sz : defaultSize;
        const auto basisAt = e.find("basis");
        std::optional<double> basis;
        // (a basis written as a number reads no view)
        if (basisAt != e.end() && !basisAt->is_null()) basis = basisAt->is_number() ? basisAt->get<double>() : num(*basisAt, basisView(b, i), b.u, 0);
        items.push_back(layout::itemOf(e, size[0].get<double>(), size[1].get<double>(), basis));
        shown.push_back(i);
        if (C.arrange.on)
            if (const auto p = b.kids[i].def->find("presentations"); p != b.kids[i].def->end()) items.back().presentations = layout::presentationsOf(&*p);
    }
}

// (the root's grid, kept for tools: its lines on the canvas)
void Core::keepRootGrid(BuildPass& b, const layout::Container& C, double w, double h, const std::vector<layout::Item>& items)
{
    const auto g = layout::gridTracks(C, w, h, items);
    const Rect& r = b.r;
    const float z = b.z;
    Grid& G = rootGrid_;
    G.on = true;
    G.inner = { r.x + (float)((g.inner[0] - b.sx) * z), r.y + (float)((g.inner[1] - b.sy) * z), (float)(g.inner[2] * z), (float)(g.inner[3] * z) };
    for (const auto& s : g.columns) G.columns.push_back({ G.inner.x + (float)(s.at * z), (float)(s.size * z) });
    for (const auto& s : g.rows) G.rows.push_back({ G.inner.y + (float)(s.at * z), (float)(s.size * z) });
}

// (a flowed container's children placed: an arranged one's each at its size, scaled; a collapsing one faint, centred on its
// room and scaled, gone below its minScale - its opacity's floor)
void Core::placeFlowed(BuildPass& b, const std::vector<size_t>& shown, const std::vector<layout::Item>& items, const std::vector<layout::Placed>& boxes, double scale)
{
    for (size_t j = 0; j < shown.size(); ++j) {
        const size_t i = shown[j];
        const auto& r = boxes[j].rect;
        const double fade = boxes[j].fade;
        if (scale != 1 && fade > 0) {
            b.n.kids[i].fade = b.n.kids[i].opacity = 1;
            const double fw = r[2] / scale, fh = r[3] / scale;
            placeChild(b, i, r[0] + r[2] / 2 - fw / 2 - b.sx, r[1] + r[3] / 2 - fh / 2 - b.sy, fw, fh, scale);
            continue;
        }
        const double least = items[j].minScale.value_or(0.7);   // (its opacity's floor, and the share below which it is gone)
        if (fade < least || fade <= 0) {
            hideChild(b, i, true);
            continue;
        }
        Node& k = b.n.kids[i];
        k.fade = (float)fade;
        k.opacity = collapsedOpacity(fade, least);
        if (fade < 1) {
            const double fw = r[2] / fade, fh = r[3] / fade;
            placeChild(b, i, r[0] + r[2] / 2 - fw / 2 - b.sx, r[1] + r[3] / 2 - fh / 2 - b.sy, fw, fh, fade);
        } else placeChild(b, i, r[0] - b.sx, r[1] - b.sy, r[2], r[3]);
    }
}

// (laid out in its regions: false when their ids are not unique and nonempty - laid out as if it had none)
bool Core::layoutRegions(BuildPass& b, const json& L)
{
    RegionLayout R{ L["regions"] };
    if (!listRegions(b, R)) return false;
    json outer = L;
    outer.erase("regions");
    outer.erase("grid");
    outer.erase("arrange");
    outer["wrap"] = false;
    if (!outer.contains("dir")) outer["dir"] = "column";
    const auto frames = layout::layoutBoxes(layout::containerOf(outer, &tokens), b.W, b.H, R.regionItems);
    for (size_t j = 0; j < R.shownRegions.size(); ++j) R.rectangles[R.shownRegions[j]] = frames[j].rect;
    for (const auto& [index, box] : R.rectangles) planRegion(b, R, index, box, L);
    shareTrackWidths(R);
    for (size_t p = 0; p < R.plans.size(); ++p) placeRegion(b, R, p);
    placeOutsideRegions(b, R);
    return true;
}

// (its regions, each by its id: those shown - their when true - as items of a column; false at an id missing or not unique)
bool Core::listRegions(BuildPass& b, RegionLayout& R)
{
    for (size_t j = 0; j < R.declared.size(); ++j) {
        const auto& region = R.declared[j];
        if (!region.is_object() || !region.contains("id") || !region["id"].is_string() || region["id"].get<std::string>().empty() || !R.names.emplace(region["id"].get<std::string>(), j).second)
            return false;
        if (region.contains("when") && !condition(region["when"], b.s, b.u)) continue;
        std::optional<double> basis;
        if (region.contains("basis")) basis = num(region["basis"], b.s, b.u, 0);
        R.regionItems.push_back(layout::itemOf(region, 0, 0, basis));
        R.shownRegions.push_back(j);
    }
    return true;
}

// (a region's plan: its layout - its named tracks resolved - its track set, and the children shown in it as items, their
// basis read with the region's size as ui)
void Core::planRegion(BuildPass& b, RegionLayout& R, size_t index, const std::array<double, 4>& box, const json& L)
{
    const json& region = R.declared[index];
    json regional = region.value("layout", json());
    std::string track;
    if (regional.is_object() && regional.contains("grid") && regional["grid"].is_object() && regional["grid"].value("columns", json()).is_string())
        track = regional["grid"]["columns"].get<std::string>();
    RegionLayout::Plan plan{ index, box, trackLayout(regional, L), track, {}, {} };
    json ru = b.u;
    ru["w"] = box[2];
    ru["h"] = box[3];
    for (size_t i = 0; i < b.kids.size(); ++i)
        if (b.kids[i].entry->value("region", std::string()) == region["id"].get<std::string>()) {
            if (b.hidden[i]) continue;
            const auto& e = *b.kids[i].entry;
            const json size = b.kids[i].def->value("size", json::array({ 32, 32 }));
            std::optional<double> basis;
            if (e.contains("basis")) basis = num(e["basis"], basisView(b, i), ru, 0);
            plan.items.push_back(layout::itemOf(e, size[0].get<double>(), size[1].get<double>(), basis));
            plan.shown.push_back(i);
        }
    R.plans.push_back(std::move(plan));
}

// Auto tracks share the largest intrinsic measurement across rows using the same track set and width.
void Core::shareTrackWidths(RegionLayout& R)
{
    for (const auto& plan : R.plans)
        if (!plan.track.empty() && plan.layout.is_object()) {
            const auto c = layout::containerOf(plan.layout, &tokens);
            const auto measured = layout::gridTracks(c, plan.box[2], plan.box[3], plan.items);
            auto& widths = R.shared[{ plan.track, measured.inner[2], c.colGap }];
            widths.resize(measured.columns.size(), 0);
            for (size_t j = 0; j < measured.columns.size(); ++j) widths[j] = std::max(widths[j], measured.columns[j].size);
        }
}

// (a region's children placed in its box: by its layout - its auto tracks the widths shared, an arrangement its choice -
// collapsing as a flowed container's do; with none, each at its frame)
void Core::placeRegion(BuildPass& b, RegionLayout& R, size_t p)
{
    auto& plan = R.plans[p];
    const auto& box = plan.box;
    json ru = b.u;
    ru["w"] = box[2];
    ru["h"] = box[3];
    if (!plan.layout.is_object()) {
        for (const size_t i : plan.shown) {
            const auto f = childFrame(b, i, ru, box[2], box[3]);
            b.n.kids[i].fade = b.n.kids[i].opacity = 1;
            placeChild(b, i, box[0] + f[0] - b.sx, box[1] + f[1] - b.sy, f[2], f[3]);
        }
        return;
    }
    auto c = layout::containerOf(arrangeEvaluated(plan.layout, b.s, ru), &tokens);
    if (!plan.track.empty()) {
        const auto measured = layout::gridTracks(c, box[2], box[3], plan.items);
        const auto& widths = R.shared[{ plan.track, measured.inner[2], c.colGap }];
        auto& columns = plan.layout["grid"]["columns"];
        for (size_t j = 0; j < columns.size() && j < widths.size(); ++j)
            if (columns[j] == "auto") columns[j] = widths[j];
        c = layout::containerOf(arrangeEvaluated(plan.layout, b.s, ru), &tokens);
    }
    double regionalScale = 1;
    std::vector<layout::Placed> placed;
    if (c.arrange.on && c.wrap && !c.grid) {
        c.arrange.orientation = orientation_;
        for (size_t j = 0; j < plan.shown.size(); ++j)
            if (const auto pr = b.kids[plan.shown[j]].def->find("presentations"); pr != b.kids[plan.shown[j]].def->end()) plan.items[j].presentations = layout::presentationsOf(&*pr);
        auto arranged = arrangeChildren(b, b.path + "@region:" + R.declared[plan.index]["id"].get<std::string>(), c, box[2], box[3], plan.shown, plan.items);
        placed = std::move(arranged.boxes);
        regionalScale = arranged.scale;
    } else placed = layout::layoutBoxes(c, box[2], box[3], plan.items);
    placeInRegion(b, R, p, placed, regionalScale);
}

// (a region's children at their places in its box: collapsing - faint, scaled - as a flowed container's do, gone below
// their minScale; an arranged region's each at its scale)
void Core::placeInRegion(BuildPass& b, RegionLayout& R, size_t p, const std::vector<layout::Placed>& placed, double regionalScale)
{
    const auto& plan = R.plans[p];
    const auto& box = plan.box;
    for (size_t j = 0; j < plan.shown.size(); ++j) {
        const size_t i = plan.shown[j];
        const auto& at = placed[j];
        b.n.kids[i].fade = b.n.kids[i].opacity = 1;
        const double least = plan.items[j].minScale.value_or(.7);
        if (at.fade < least || at.fade <= 0) {
            hideChild(b, i, true);
            continue;
        }
        const double scale = regionalScale != 1 ? regionalScale : at.fade;
        b.n.kids[i].fade = (float)at.fade;
        b.n.kids[i].opacity = collapsedOpacity(at.fade, least);
        const double width = at.rect[2] / scale, height = at.rect[3] / scale;
        placeChild(b, i, box[0] + at.rect[0] + at.rect[2] / 2 - width / 2 - b.sx, box[1] + at.rect[1] + at.rect[3] / 2 - height / 2 - b.sy, width, height, scale);
    }
}

// (the children in no region at their frames; those in a region not shown, and the hidden, gone; an unknown region an error)
void Core::placeOutsideRegions(BuildPass& b, RegionLayout& R)
{
    for (size_t i = 0; i < b.kids.size(); ++i) {
        const std::string region = b.kids[i].entry->value("region", std::string());
        const auto named = R.names.find(region);
        const bool declared = !region.empty() && named != R.names.end();
        if (b.hidden[i] || (declared && !R.rectangles.contains(named->second))) {
            hideChild(b, i, true);
            continue;
        }
        if (declared) continue;
        if (!region.empty()) error = "unknown layout region: " + region;
        const auto f = childFrame(b, i, b.u, b.W, b.H);
        b.n.kids[i].fade = b.n.kids[i].opacity = 1;
        placeChild(b, i, f[0] - b.sx, f[1] - b.sy, f[2], f[3]);
    }
}

const Core::Node* Core::find(const std::string& path) const
{
    const auto it = index_.find(path);
    return it == index_.end() ? nullptr : it->second;
}

json Core::viewOf(const Node& n) const
{
    if (n.path.empty()) return state;
    const Node* p = find(parentOf(n.path));
    return viewFrom(n, p ? viewOf(*p) : json::object());
}

// write's routes for a node's keys: each to a root key, its parent's view, its item's fields, or its own state
struct Core::WriteRoutes {
    const json* binds;   // (its entry's "bind", an object; null: none)
    const json bi;   // (its entry's "bindItem")
    const json addressView;   // (its view with no root bindings: what a dynamic root address reads)
    json up = json::object(), itemUp = json::object();   // (the keys its parent is written, and its item's fields)
};

// (a node's view as it is without its root bindings: the view its root addresses are evaluated from)
json Core::rootAddressView(const Node& n) const
{
    json entry = *n.entry;
    entry.erase("bindRoot");
    Node probe;
    probe.def = n.def;
    probe.path = n.path;
    probe.entry = &entry;
    probe.item = n.item;
    const Node* parent = find(parentOf(n.path));
    return viewFrom(probe, parent ? viewOf(*parent) : json::object());
}

// (one key written: to the root key its binding addresses, its parent's, its item's, else its own state's)
void Core::writeKey(const Node& n, WriteRoutes& w, const std::string& k, const json& v)
{
    if (const auto bindings = rootBindings(*n.entry); bindings && bindings->contains(k)) {
        const std::string key = rootBindingKey((*bindings)[k], w.addressView);
        if (!key.empty() && key != "#children" && state.contains(key)) setState(key, v);
    } else if (bindsAll(*n.entry)) w.up[k] = v;   // (all of its parent's: each key its parent's own)
    else if (const auto b = w.binds ? w.binds->find(k) : json::const_iterator(); w.binds && b != w.binds->end() && b->is_string()) w.up[b->get_ref<const std::string&>()] = v;
    else if (n.item >= 0 && w.bi.contains(k)) w.itemUp[w.bi[k].get<std::string>()] = v;
    else state["#children"][ownKey(n.path, *n.entry, n.item)][k] = v;
}

// (a repeated child's item changed: the parent's array, that item's fields replaced)
void Core::writeItem(const Node& n, const Node& p, WriteRoutes& w)
{
    const std::string each = n.entry->value("each", std::string());
    json arr = viewOf(p).value(each, json::array());
    if (arr.is_array() && n.item < (int)arr.size()) {
        for (const auto& [k, v] : w.itemUp.items()) arr[(size_t)n.item][k] = v;
        w.up[each] = arr;
    }
}

void Core::write(const Node& n, const json& partial)
{
    if (!partial.is_object()) return;
    if (n.path.empty()) {
        for (const auto& [k, v] : partial.items()) setState(k, v);
        return;
    }
    const auto bs = n.entry->find("bind");
    WriteRoutes w{ bs != n.entry->end() && bs->is_object() ? &*bs : nullptr, n.entry->value("bindItem", json::object()), rootBindings(*n.entry) ? rootAddressView(n) : json() };
    for (const auto& [k, v] : partial.items()) writeKey(n, w, k, v);
    const Node* p = find(parentOf(n.path));
    if (!w.itemUp.empty() && p) writeItem(n, *p, w);
    if (!w.up.empty() && p) write(*p, w.up);
}

// a node's box for input: a collapsing one's full box, about the centre it is drawn scaled about, not what is drawn of it
template <class N> static Rect inputBoxOf(const N& n)
{
    if (n.fade >= 1) return n.r;
    const float w = n.r.w / n.fade, h = n.r.h / n.fade;
    return { n.r.x + n.r.w / 2 - w / 2, n.r.y + n.r.h / 2 - h / 2, w, h };
}

bool Core::pointerExcluded(const Node& n) const
{
    for (const Node* p = &n; p; p = p->path.empty() ? nullptr : find(parentOf(p->path))) {
        if (!p->def) return true;   // Native window input can arrive before the first layout, or after forget().
        const json& source = p->entry->contains("pointerEvents") ? *p->entry : *p->def;
        if (source.value("pointerEvents", std::string("auto")) == "none") return true;
    }
    return false;
}

const Core::Node* Core::at(float x, float y, bool pointer) const
{
    std::function<const Node*(const Node&, float, float)> walk = [&](const Node& n, float px, float py) -> const Node* {
        if (!n.def || n.hidden || n.fade < .5f || (pointer && pointerExcluded(n))) return nullptr;
        if (!inputBoxOf(n).contains(px, py)) return nullptr;
        // (its own parts are placed as it is drawn, scaled: the point mapped to them)
        const float cx = n.r.x + n.r.w / 2, cy = n.r.y + n.r.h / 2, kx = cx + (px - cx) * n.fade, ky = cy + (py - cy) * n.fade;
        // (the topmost first: the order they were drawn in, backwards - built again since, the order they will be)
        const std::vector<uint32_t> made = n.stack.empty() ? stackOf(n) : std::vector<uint32_t>();
        const std::vector<uint32_t>& stack = n.stack.empty() ? made : n.stack;
        for (size_t j = n.kids.size(); j-- > 0;)
            if (const Node& kid = stackedKid(n, stack, j); !kid.overlay)
                if (const Node* k = walk(kid, kx, ky)) return k;
        return &n;
    };
    for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it)
        if (const Node* k = walk(**it, x, y)) return k;   // (overlays first: they are on top)
    return walk(root_, x, y);
}

std::string Core::regionAt(float x, float y) const
{
    if (menu_.isOpen()) return {};   // (every press is the menu's: on it, its row's; elsewhere it closes it, and moves or sizes no window)
    const Node* n = at(x, y);
    return n && n->def ? regionOf(*n, x, y) : std::string();
}

std::string Core::regionOf(const Node& n, float x, float y) const
{
    const float lx = (x - n.r.x) / n.z, ly = (y - n.r.y) / n.z;
    const double W = n.r.w / n.z, H = n.r.h / n.z;
    const json regions = n.def->value("regions", json::object());
    for (const auto& [name, r0] : regions.items()) {
        const auto r = regionBox(r0, W, H);
        if (!r) continue;
        if (lx >= (*r)[0] && ly >= (*r)[1] && lx < (*r)[0] + (*r)[2] && ly < (*r)[1] + (*r)[3]) return name;
    }
    return {};
}

// (states forced - a dev tool's :hover, :active, :focus - for every node, or one path's: "force": { "*": {...}, "0/1": {...} })
void Core::forcedUi(const Node& n, bool& h, bool& d, bool& f) const
{
    const bool unforced = n.def && n.def->value("unforced", false);   // (a frame round forced contents - a card - not forced by "*" itself)
    for (const char* scope : { "*", n.path.c_str() })
        if ((!unforced || scope[0] != '*' || scope[1]) && force.contains(scope) && force[scope].is_object()) {
            const json& fs = force[scope];
            h = fs.value("hover", h);
            d = fs.value("down", d);
            f = fs.value("focus", f);
        }
}

Core::UiOf Core::uiOf(const Node& n) const
{
    bool h = hoverSet_ && hover_ == n.path, d = downSet_ && down_ == n.path, f = edit_.active && edit_.path == n.path;
    forcedUi(n, h, d, f);
    static const std::string none;
    const bool pointer = (h || d) && pointerX_ > -1e8f;
    return { h,
             d,
             f,
             focusSet_ && focus_ == n.path,
             pointer,
             d ? &downRegion_ :
             h ? &hoverRegion_ :
                 &none,
             n.r.w / n.z,
             n.r.h / n.z,
             std::max(n.r.w / n.z, n.contentW),
             std::max(n.r.h / n.z, n.contentH),
             pointer ? (pointerX_ - n.r.x) / n.z : 0,
             pointer ? (pointerY_ - n.r.y) / n.z : 0 };
}

uint64_t Core::uiHash(const Node& n, uint32_t reads) const
{
    const UiOf u = uiOf(n);
    uint64_t k = reads & UiRegion ? hashText(*u.region) : kHashSeed;
    const auto bit = [&](uint32_t read, bool on, uint32_t value) { return reads & read && on ? value : 0u; };
    k = hashMix(k, bit(UiHover, u.hover, 1) | bit(UiDown, u.down, 2) | bit(UiFocus, u.focus, 4) | bit(UiFocused, u.focused, 8) | bit(UiFocusVisible, u.focused && focusVisible_, 16) |
                       bit(UiShift, shiftHeld, 32) | bit(UiPointer, u.pointer, 64) | bit(UiCtrl, ctrlHeld, 128) | bit(UiAlt, altHeld, 256) | bit(UiButton, true, (uint32_t)pressButton << 9));
    return uiHashGeometry(n, u, reads, k);
}

// (uiHash's sizes, pointer, root box and item, each read, mixed into k in that order)
uint64_t Core::uiHashGeometry(const Node& n, const UiOf& u, uint32_t reads, uint64_t k) const
{
    if (reads & UiSize)
        for (const float v : { u.w, u.h, u.contentW, u.contentH }) k = hashMix(k, hashFloat(v));
    if (reads & UiPointer)
        for (const float v : { u.px, u.py }) k = hashMix(k, hashFloat(v));
    if (reads & UiRootPointer) {
        k = hashMix(k, u.pointer ? 1 : 0);
        if (u.pointer)
            for (const float v : { (pointerX_ - root_.r.x) / root_.z, (pointerY_ - root_.r.y) / root_.z }) k = hashMix(k, hashFloat(v));
    }
    if (reads & UiRootBox)
        for (const float v : { (n.r.x - root_.r.x) / root_.z, (n.r.y - root_.r.y) / root_.z, n.r.w / root_.z, n.r.h / root_.z, root_.r.w / root_.z, root_.r.h / root_.z }) k = hashMix(k, hashFloat(v));
    if (reads & UiItem) k = hashMix(k, hashFloat((float)n.item));
    return k;
}

// (the ui a node reads, as ui(n) has it: its own of the hover, the press, the edit and the focus, the modifiers, the pointer and
// region while it is under it or pressed - its size, item and root box are its build's and the frame's. Never with a state forced)
uint64_t Core::uiStamp(const Node& n, uint32_t reads) const
{
    if (!reads) return 0;
    const bool h = hoverSet_ && hover_ == n.path, d = downSet_ && down_ == n.path, f = edit_.active && edit_.path == n.path, focused = focusSet_ && focus_ == n.path;
    uint64_t k = hashMix(kHashSeed, (uint64_t)h | (uint64_t)d << 1 | (uint64_t)f << 2 | (uint64_t)focused << 3 | (uint64_t)(focused && focusVisible_) << 4 | (uint64_t)shiftHeld << 5 |
                                        (uint64_t)ctrlHeld << 6 | (uint64_t)altHeld << 7 | (uint64_t)(uint32_t)pressButton << 8);
    if (h || d) {
        k = hashMix(k, hashText(d ? downRegion_ : hoverRegion_));
        k = hashMix(k, hashFloat(pointerX_));
        k = hashMix(k, hashFloat(pointerY_));
        if (reads & UiPointer)   // (from its own corner: moved under a still pointer, it has another)
            for (const float v : { pointerX_ - n.r.x, pointerY_ - n.r.y }) k = hashMix(k, hashFloat(v));
    }
    if (reads & UiRootBox)   // (where it is in the root: a subtree moved - kept as built, moveBuilt - evaluated again where it reads it)
        for (const float v : { n.r.x - root_.r.x, n.r.y - root_.r.y }) k = hashMix(k, hashFloat(v));
    return k;
}

uint64_t Core::defHashOf(const json& def)
{
    auto dh = defHashes_.find(&def);
    if (dh == defHashes_.end()) dh = defHashes_.emplace(&def, hashJson(def)).first;
    return dh->second;
}

uint64_t Core::defKeyOf(const json& def, const std::string& scriptKey) { return hashMix(defHashOf(def), hashText(scriptKey)); }

const detail::DefExprs& Core::exprsOf(const Node& n)
{
    auto it = compiled_.find(n.defKey);
    if (it == compiled_.end()) it = compiled_.emplace(n.defKey, std::make_shared<DefExprsHolder>(DefExprsHolder{ compileDef(*n.def) })).first;
    return it->second->d;
}

json Core::ui(const Node& n) const
{
    const UiOf o = uiOf(n);
    json::object_t members;
    members.emplace("hover", o.hover);
    members.emplace("down", o.down);
    members.emplace("focus", o.focus);
    members.emplace("editing", o.focus);
    members.emplace("focused", o.focused);
    members.emplace("focusVisible", o.focused && focusVisible_);
    members.emplace("region", *o.region);
    members.emplace("w", o.w);
    members.emplace("h", o.h);
    members.emplace("shift", shiftHeld);
    members.emplace("ctrl", ctrlHeld);
    members.emplace("alt", altHeld);
    members.emplace("button", pressButton);
    // Content extents are CSS scrollWidth/scrollHeight, in the node's units.
    members.emplace("contentW", o.contentW);
    members.emplace("contentH", o.contentH);
    json u(std::move(members));
    if (n.item >= 0) u["item"] = n.item;
    if (const auto p = n.def ? n.def->find("__presentation") : json::const_iterator(); n.def && p != n.def->end()) {
        u["presentation"] = (*p)["id"];
        u["detail"] = (*p)["detail"];
    }
    if (n.def && n.def->contains("__layoutProfile")) u["layoutProfile"] = (*n.def)["__layoutProfile"];
    // Build object members directly: initializer lists first allocate temporary
    // JSON arrays for each pair, on every script-context construction.
    json::object_t rootBox;
    rootBox.emplace("x", (n.r.x - root_.r.x) / root_.z);
    rootBox.emplace("y", (n.r.y - root_.r.y) / root_.z);
    rootBox.emplace("w", n.r.w / root_.z);
    rootBox.emplace("h", n.r.h / root_.z);
    u["rootBox"] = json(std::move(rootBox));
    json::object_t rootSize;
    rootSize.emplace("w", root_.r.w / root_.z);
    rootSize.emplace("h", root_.r.h / root_.z);
    u["rootSize"] = json(std::move(rootSize));
    if (o.pointer) {
        u["px"] = u["x"] = o.px;
        u["py"] = u["y"] = o.py;
    }   // (the pointer inside it, its own units: px, py - and x, y, the web's names for them too)
    if (o.pointer) {
        u["rootX"] = (pointerX_ - root_.r.x) / root_.z;
        u["rootY"] = (pointerY_ - root_.r.y) / root_.z;
    }
    return u;
}

// a function of the definition's script, called when it is there ("" when it is not - a definition whose code failed
// to compile has no script: its error is shown, nothing drawn from it crashes)
std::string Core::js(const std::string& key, const char* fn, const std::string& args, const std::pair<const char*, std::string>& compiled)
{
    if (!script_->has(key, fn)) return std::string();
    const double t0 = clockMs();
    std::string r = compiled.first ? script_->callWith(key, fn, compiled.first, compiled.second, args) : script_->call(key, fn, args);
    jsMs += (float)(clockMs() - t0);
    jsCalls[fn]++;
    jsBytes += args.size() + r.size();
    return r;
}

// an input's "commit" asked of its node's script, the state it would set as JSON text: its values cross as they are - a
// live text area asks at every key, its text twice over in them
std::string Core::inputCommit(const Node& n, int layer, const json& value)
{
    const char* fn = "__inputCommit";
    if (!script_->has(n.scriptKey, fn)) return std::string();
    const double t0 = clockMs();
    const json index = layer, view = viewOf(n);
    size_t text = 0;
    std::string r = script_->callValues(n.scriptKey, fn, { &index, &view, &value }, &text);
    jsMs += (float)(clockMs() - t0);
    ++jsCalls[fn];
    jsBytes += text + r.size();
    return r;
}

// (the scope's values cross as they are, with no JSON text: a view that binds what a whole page holds is not written out
// and read again for each frame of each of its parts)
std::string Core::scriptExpression(const char* fn, const std::string& src, const json& s, const json& u, const json* m)
{
    if (!script_->has(root_.scriptKey, fn)) return std::string();
    static const json none = json::object();
    const json& motion = m ? *m : none;
    json state, moved;
    const bool projected = layoutProjection(src, s, motion, state, moved);
    const double t0 = clockMs();
    size_t text = 0;
    std::string r = script_->callWithValues(root_.scriptKey, fn, "s, ui, m", src, { projected ? &state : &s, &u, projected ? &moved : &motion }, &text);
    jsMs += (float)(clockMs() - t0);
    ++jsCalls[fn];
    jsBytes += text + r.size();
    return r;
}

Core::json Core::work() const
{
    size_t calls = 0;
    for (const auto& [fn, k] : jsCalls) calls += (size_t)k;
    return { { "built", subtreesBuilt },     { "kept", subtreesKept },       { "planned", nodesPlanned }, { "evaluated", nodesEvaluated },
             { "nativeViews", nativeViews }, { "scriptViews", scriptViews }, { "jsCalls", calls },        { "jsBytes", jsBytes } };
}

bool Core::call(const Node& n, const char* fn, const json& args)
{
    if (!script_->has(n.scriptKey, fn)) return false;
    const std::string r = script_->call(n.scriptKey, fn, args.dump());
    if (r.empty()) {
        if (!script_->lastError.empty()) error = script_->lastError;
        return false;
    }
    return applyResult(n, json::parse(r, nullptr, false)), true;
}

bool Core::applyResult(const Node& n, json j)
{
    if (!j.is_object()) return false;
    if (const auto f = j.find("$focus"); f != j.end()) {
        requestFocus(n, *f);
        j.erase(f);
    }
    const bool dismissed = j.value("$dismiss", false);
    j.erase("$dismiss");
    json menu, cmd;
    if (const auto c = j.find("$menu"); c != j.end()) {   // (a menu: drawn here, or the host's to show - its answer through menuChosen)
        if (drawsMenus) openPartMenu(*c, n);
        else menu = { { "method", "$menu" }, { "params", { { "items", *c }, { "x", (pointerX_ - root_.r.x) / root_.z }, { "y", (pointerY_ - root_.r.y) / root_.z } } }, { "from", n.path } };
        j.erase(c);
    }
    const json edit = j.value("$edit", json());   // (begun once the rest is written: its value read as the result left it)
    j.erase("$edit");
    if (const auto c = j.find("$cmd"); c != j.end()) {   // (a command: the host's - with its arguments and where it came from)
        cmd = { { "method", *c }, { "params", j.value("$args", json::object()) }, { "from", n.path } };
        j.erase("$cmd");
    }
    j.erase("$args");
    // Synchronous host callbacks must see the completed write, including child bindings.
    if (!j.empty()) write(n, j);
    if (!menu.is_null()) emitCommand(std::move(menu));
    if (!cmd.is_null()) emitCommand(std::move(cmd));
    if (!edit.is_null()) editRequested(n, edit);
    if (dismissed) dismiss(n);
    return true;
}

namespace {
// (a part by its path under another's, as "$focus" and "$edit" name one; an empty one: that other)
std::string pathUnder(const std::string& path, const std::string& under)
{
    if (under.empty()) return path;
    return path.empty() ? under : path + "/" + under;
}
}

// ("$edit": true - the node's input edited, as a click on a field begins it: a rename from a menu or a key -, or a path
// under it - that part's. The part has to have one; an edit under way elsewhere is committed first, as a press elsewhere
// commits it. "$edit": false - the node's own edit over, nothing committed: a field its part puts back as it was)
void Core::editRequested(const Node& n, const json& target)
{
    if (target == false) {
        if (edit_.active && edit_.path == n.path) endEdit(false);
        return;
    }
    const Node* part = target == true ? &n : target.is_string() ? find(pathUnder(n.path, target)) : nullptr;
    if (!part) return;
    const InputHit hit = editableInputOf(*part);
    if (!hit.n) return;
    if (edit_.active) endEdit(true);
    beginEdit(*hit.n, hit.layer);
}

void Core::dismiss(const Node& n)
{
    const json dm = n.entry->value("dismiss", json());
    const Node* p = find(parentOf(n.path));
    if (!p) p = &root_;
    if (dm.is_string()) write(*p, { { dm.get<std::string>(), json() } });
    else if (dm.is_object()) applyResult(*p, dm);
}

void Core::requestFocus(const Node& n, const json& target)
{
    if (target.is_boolean() && !target.get<bool>()) {   // (back to where it was)
        if (focusReturns_.empty()) return;
        focus_ = focusReturns_.back().back;
        focusSet_ = focusReturns_.back().backSet;
        focusReturns_.pop_back();
        focusAsked_ = true;
        return;
    }
    std::string to = n.path;
    if (target.is_string()) to = pathUnder(n.path, target);
    else if (!target.is_boolean()) return;
    if (focusSet_ && focus_ == to) return;
    focusReturns_.push_back({ to, focus_, focusSet_ });
    focus_ = to;
    focusSet_ = true;
    focusAsked_ = true;
}

// (a path shown: it and each part above it there, none hidden)
bool Core::focusThere(const std::string& path) const
{
    for (std::string p = path;; p = parentOf(p)) {
        const Node* n = find(p);
        if (!n || n->hidden) return false;
        if (p.empty()) return true;
    }
}

// (each overlay shown since last settled: its "shown" called; each one shown then too whose box has another size: its
// "resized" - whether any ran - and the overlays shown kept, with their sizes)
bool Core::callShown()
{
    std::vector<ShownOverlay> now;
    for (const Node* o : overlays_) now.push_back({ o->path, o->r.w / o->z, o->r.h / o->z });
    bool ran = false;
    for (const ShownOverlay& o : now) {
        const auto was = std::find_if(overlaysShown_.begin(), overlaysShown_.end(), [&](const ShownOverlay& s) { return s.path == o.path; });
        // (a size scaled and back differs by its rounding alone: not another size)
        const auto differs = [](float a, float b) { return std::abs(a - b) > .01f; };
        const char* handler = was == overlaysShown_.end() ? "shown" : differs(was->w, o.w) || differs(was->h, o.h) ? "resized" : nullptr;
        if (!handler) continue;
        const Node* n = find(o.path);
        if (n && script_->has(n->scriptKey, handler)) ran = call(*n, handler, json::array({ viewOf(*n), ui(*n) })) || ran;
    }
    overlaysShown_ = std::move(now);
    return ran;
}

// (what took the focus has gone: back, if the focus is still within it)
void Core::returnFocus()
{
    for (size_t k = focusReturns_.size(); k-- > 0;) {
        const FocusReturn fr = focusReturns_[k];
        if (focusThere(fr.owner)) continue;
        if (focusSet_ && (focus_ == fr.owner || focus_.rfind(fr.owner + "/", 0) == 0)) {
            focus_ = fr.back;
            focusSet_ = fr.backSet;
            focusAsked_ = true;
        }   // (the host's own focus too)
        focusReturns_.erase(focusReturns_.begin() + (std::ptrdiff_t)k);
    }
}

bool Core::settleFocus()
{
    const bool ran = callShown();
    returnFocus();
    if (focusSet_ && !focusThere(focus_)) {
        focusSet_ = false;
        focus_.clear();
    }
    return ran;
}

void Core::reset()
{
    releaseInputs();
    state = def_.value("state", json::object());
    stateReplaced();
}
void Core::relayout()
{
    trees_.clear();   // (everyone's)
    root_ = Node{};
    index_.clear();
    overlays_.clear();
    indexedOverlays_.clear();
    drawn_.clear();
    viewCache_.clear();
    retained_.clear();
    layerRuns_.clear();
    layerKinds_.clear();
    compiled_.clear();
    motionTargets_.clear();
    lights_.clear();
    profiled_.clear();
    scriptKeys_.clear();   // (kept by a definition's address, some of those just dropped)
    defHashes_.clear();
    heldDefHash_ = 0;
    unlistSelectables();
    listed_.clear();
}
void Core::forget()
{
    releaseInputs();
    relayout();   // (the trees built from the definitions replaced)
    hoverSet_ = downSet_ = focusSet_ = focusVisible_ = false;
    hover_.clear();
    down_.clear();
    focus_.clear();
    focusReturns_.clear();
    heldKeys_.clear();
    overlaysShown_.clear();
    edit_ = Edit{};
    select_ = Selection{};
    selectedPaths_.clear();
    menu_.close();
    defHash_ = 0;
}

void Core::swapTree(Tree& t)
{
    std::swap(root_, t.root);
    std::swap(drawn_, t.drawn);
    std::swap(viewCache_, t.viewCache);
    std::swap(retained_, t.retained);
    std::swap(layerRuns_, t.layerRuns);
    std::swap(arranged_, t.arranged);
    std::swap(motionTargets_, t.motionTargets);
    std::swap(lights_, t.lights);
    std::swap(edgeMemo_, t.edgeMemo);
    ++evalEpoch_;   // (the motions are everyone's, stepped by the others' frames: no evaluation kept from before reused)
}

void Core::treeFor(const std::string& who)
{
    if (who == treeOf_) return;
    releaseInputs();
    swapTree(trees_[treeOf_]);   // (the one leaving: kept as it is)
    const auto it = trees_.find(who);
    if (it != trees_.end()) {
        swapTree(it->second);
        trees_.erase(it);
    }   // (theirs back - a new one's: nothing kept, built whole)
    treeOf_ = who;
    stateReplaced();   // (the host puts their state in: walked whole)
    reindex();
}

void Core::treeDrop(const std::string& who)
{
    if (who != treeOf_) {
        trees_.erase(who);
        return;
    }
    releaseInputs();
    Tree gone;
    swapTree(gone);
    stateReplaced();
    reindex();   // (the one shown: an empty tree in its place, built whole at its next frame)
}

void Core::reindex()
{
    index_.clear();
    overlays_.clear();
    std::function<void(const Node&, bool)> indexOf = [&](const Node& n, bool shown) {
        index_[n.path] = &n;
        shown = shown && !n.hidden;
        if (shown && n.overlay) overlays_.push_back(&n);
        for (const auto& k : n.kids) indexOf(k, shown);
    };
    indexOf(root_, true);
    indexedOverlays_ = overlays_;
}

void Core::stepHeadless(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs)
{
    layoutAt(widget, area, resolve, zoom, pixelScale, nowMs);
    animating_ = false;   // (not drawn - headless -: its motions stepped all the same, so it eases as a drawn one and says so)
    std::function<void(const Node&)> step = [&](const Node& n) {
        if (n.hidden) return;
        stepMotions(n, n.viewP ? *n.viewP : state);
        for (const auto& k : n.kids) step(k);
    };
    step(root_);
    if (!glideFrom_.empty()) animating_ = true;
}

// ({group.token}: a letter first, at least one dot, words between - anything else in braces is no reference) where the
// name after the brace at a ends, and whether it has its dot
static size_t referenceEnd(const std::string& text, size_t a, bool& dot)
{
    const auto wordy = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '-'; };
    size_t e = a + 1;
    dot = false;
    if (e < text.size() && std::isalpha((unsigned char)text[e]))
        while (e < text.size() && (wordy(text[e]) || (text[e] == '.' && e + 1 < text.size() && wordy(text[e + 1])))) dot |= text[e++] == '.';
    return e;
}

std::string Core::tokenMarkup(const std::string& text, const json& tokens)
{
    if (!tokens.is_object() || tokens.empty() || text.find('{') == std::string::npos) return text;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const size_t a = text.find('{', i);
        if (a == std::string::npos) {
            out.append(text, i, std::string::npos);
            break;
        }
        out.append(text, i, a - i);
        i = a;
        bool dot;
        const size_t e = referenceEnd(text, a, dot);
        const auto it = dot && e < text.size() && text[e] == '}' ? tokens.find(text.substr(a + 1, e - a - 1)) : tokens.end();
        if (it == tokens.end()) {
            out += '{';
            ++i;
            continue;
        }
        out += it->is_string() ? it->get<std::string>() : it->dump();
        i = e + 1;
    }
    return out;
}

// a member whose string is an expression (expressions.md): its references read by it, token("…"), not pasted in as text
static bool exprKey(const std::string& k) { return k == "when" || (k.size() > 4 && k.compare(k.size() - 4, 4, "Expr") == 0); }

// "{name}" alone: a token reference (styles-tokens.md); the name between the braces
static bool tokenAlias(const json& v)
{
    if (!v.is_string()) return false;
    return ooidget_ui::isWholeReference(v.get_ref<const std::string&>());
}
// whether a definition has a token reference - a member's whole value, or in an expression, which applyTokens makes the
// expression read: applyTokens to run even with no tokens, so a reference to nothing is an absent member
static bool tokenRefs(const json& v)
{
    if (tokenAlias(v)) return true;
    if (v.is_object()) {
        for (const auto& [k, x] : v.items())
            if (exprKey(k) && x.is_string() ? x.get_ref<const std::string&>().find('{') != std::string::npos : tokenRefs(x)) return true;
    } else if (v.is_array()) {
        for (const auto& x : v)
            if (tokenRefs(x)) return true;
    }
    return false;
}

// a reference's value, its aliases followed; null when it resolves to nothing - no such token, or a cycle
static json resolveAlias(json v, const json& tokens)
{
    std::vector<std::string> seen;
    while (tokenAlias(v)) {
        std::string name = v.get<std::string>();
        name = name.substr(1, name.size() - 2);
        if (std::find(seen.begin(), seen.end(), name) != seen.end()) return nullptr;
        seen.push_back(name);
        const auto it = tokens.find(name);
        if (it == tokens.end()) return nullptr;
        v = *it;
    }
    return v;
}

// (a formula over tokens: its value; one reading a token there is none of, absent; one with no value, as written)
static json formulaTokens(const json& v, const json& tokens)
{
    for (const auto& r : ooidget_ui::values::references(v))
        if (!tokens.is_object() || !tokens.contains(r)) return nullptr;
    const auto got = ooidget_ui::values::evaluate(v, [&](const std::string& r) -> std::optional<json> { return tokens[r]; });
    return got ? *got : v;
}

// (an expression's references made reads, token("…") - literal: each one's value written in, where the tokens have it)
static std::string expressionTokens(const std::string& x, const json& tokens, bool literal)
{
    const ooidget_ui::exprtokens::TokenLiteral own = [&](const std::string& name) -> std::optional<std::string> {
        const auto t = tokens.is_object() ? tokens.find(name) : tokens.end();
        return t == tokens.end() ? std::nullopt : std::optional<std::string>(t->dump(-1, ' ', false, json::error_handler_t::replace));
    };
    return ooidget_ui::exprtokens::expand(x, literal ? &own : nullptr);
}

static json objectTokens(const json& v, const json& tokens, bool literal)
{
    json o = json::object();
    for (const auto& [k, x] : v.items()) {
        if (exprKey(k) && x.is_string()) {
            o[k] = expressionTokens(x.get<std::string>(), tokens, literal);
            continue;
        }
        json r = Core::applyTokens(x, tokens, literal);
        if (!r.is_null() || x.is_null()) o[k] = std::move(r);
    }
    return o;
}

static json arrayTokens(const json& v, const json& tokens, bool literal)
{
    json a = json::array();
    for (const auto& x : v) {
        json r = Core::applyTokens(x, tokens, literal);
        if (!r.is_null() || x.is_null()) a.push_back(std::move(r));
    }
    return a;
}

json Core::applyTokens(const json& v, const json& tokens, bool literal)
{
    // ("{name}": the token's value - a number stays a number, a colour a string; one that resolves to nothing is an absent
    // member, its default applying - styles-tokens.md - left out of its object or list)
    if (tokenAlias(v)) return resolveAlias(v, tokens);
    if (ooidget_ui::values::isFormula(v)) return formulaTokens(v, tokens);
    if (v.is_object()) return objectTokens(v, tokens, literal);
    if (v.is_array()) return arrayTokens(v, tokens, literal);
    return v;
}

// a layer drawn as its fallback (extensions.md's Fallbacks): one of a kind this runtime does not know - none of layers.md's
// kinds - or, for a host that draws no slots, a slot
static bool fallsBack(const json& l, bool slots)
{
    if (!l.is_object() || !l.contains("fallback") || !l["fallback"].is_object()) return false;
    if (slots && l.contains("slot")) return true;
    // (an extension's kind, named: its host's to draw where it has one - the core's extension point falls back itself, in its box)
    for (const char* kind : { "kind", "use", "slot", "primitive", "paint", "image", "svg", "svgExpr", "shape", "style", "pathExpr", "text", "runs" })
        if (l.contains(kind)) return false;
    return true;
}
static bool hasFallbacks(const json& widget, bool slots)
{
    const auto ls = widget.is_object() ? widget.find("layers") : widget.end();
    if (!widget.is_object() || ls == widget.end() || !ls->is_array()) return false;
    for (const auto& l : *ls)
        if (fallsBack(l, slots)) return true;
    return false;
}
static json withFallbacks(const json& widget, bool slots)
{
    if (!hasFallbacks(widget, slots)) return widget;
    json w = widget;
    for (auto& l : w["layers"]) {
        if (!fallsBack(l, slots)) continue;
        json f = l["fallback"];
        for (const char* k : { "box", "frame", "when", "name" })
            if (l.contains(k) && !f.contains(k)) f[k] = l[k];   // (where and when the layer is)
        l = std::move(f);
    }
    return w;
}

json Core::slotsToFallbacks(const json& widget) { return withFallbacks(widget, true); }

// the scope below `parent` where a component's own "tokenOverrides" and then its entry's apply (styles-tokens.md, Overriding tokens for a
// subtree): each value resolved against the tokens the parent has, so an override reads none beside it; one that resolves to nothing is ignored
uint32_t Core::scopeWith(uint32_t parent, const json* own, const json* entry)
{
    const auto some = [](const json* o) { return o && o->is_object() && !o->empty(); };
    if (!some(own) && !some(entry)) return parent;
    const uint64_t key = hashMix(hashMix(parent, own ? hashJson(*own) : 0), entry ? hashJson(*entry) : 0);
    if (const auto known = tokenScopeIds_.find(key); known != tokenScopeIds_.end()) return known->second;
    const json& inherited = tokensIn(parent);
    json eff = inherited;
    for (const json* o : { own, entry }) {
        if (!some(o)) continue;
        for (const auto& [name, value] : o->items()) {
            json r = applyTokens(value, inherited);
            if (!r.is_null()) eff[name] = std::move(r);
        }
    }
    uint32_t id = parent;
    if (eff != inherited) {
        tokenScopes_.push_back(std::move(eff));
        id = (uint32_t)tokenScopes_.size();
    }
    tokenScopeIds_[key] = id;
    return id;
}

void Core::startGlide()
{
    if (reducedMotion || !root_.def) return;
    glideFrom_.clear();
    glideT0_ = now_;
    glideE_ = 0;
    const float z = root_.z > 0 ? root_.z : 1;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden) return;
        for (const auto& k : n.kids) {
            if (!k.hidden) glideFrom_[k.path] = { (k.r.x - root_.r.x) / z, (k.r.y - root_.r.y) / z, k.r.w / z, k.r.h / z };
            walk(k);
        }
    };
    walk(root_);
}

// (the tokens' fingerprint - with slotFallbacks, walked, not written out: each frame, each host -, what was made of the
// tokens before dropped when it changed; the tokens with motion's built-ins under them, which a motion's duration may name)
uint64_t Core::refreshTokens()
{
    const uint64_t th = tokens.empty() && !slotFallbacks ? 0 : hashMix(tokens.empty() ? 0 : hashJson(tokens), slotFallbacks ? 1 : 0);
    if (th != tokensHash_) {
        releaseInputs();
        tokensHash_ = th;
        tokenUses_.clear();
        tokenScopes_.clear();
        tokenScopeIds_.clear();
        tokensEff_ = ooidget_ui::motion::tokensWithBuiltins(tokens);
    }
    if (tokensEff_.empty()) tokensEff_ = ooidget_ui::motion::tokensWithBuiltins(tokens);
    return th;
}

// (a definition's own "tokenOverrides": null none)
static const json* tokenOverridesOf(const json& d)
{
    const auto o = d.is_object() ? d.find("tokenOverrides") : d.end();
    return o != d.end() ? &*o : nullptr;
}

// (as it is when there is nothing to apply - no tokens, no reference in an expression, no fallbacks: the definition itself,
// which the host may know by its address, a font file beside it)
bool Core::plainDef(const json& d, uint32_t scope) const { return !scope && tokens.empty() && !slotFallbacks && !tokenRefs(d) && !hasFallbacks(d, false); }

// (in a scope of overridden tokens - 0 is none: below a component or an entry with "tokenOverrides" - it has the scope's own, its descendants' scope marked)
json Core::preparedDef(const json& d, uint32_t scope) const
{
    json t = !scope && tokens.empty() && !tokenRefs(d) ? d : applyTokens(d, tokensIn(scope), scope != 0);
    if (scope) t["__tokenScope"] = scope;
    return withFallbacks(t, slotFallbacks);
}

// (a component used: its tokens applied and the references in its expressions read by them, its slots' fallbacks in - kept
// while it and they are the same; with no tokens too, as an expression's reference still reads env.tokens, a host's)
void Core::setResolver(const Resolve& resolve)
{
    resolveIn_ = [this, resolve](const std::string& n, uint32_t scope, const json* entry) -> const json* {
        const json* d = resolve ? resolve(n) : nullptr;
        if (!d) return nullptr;
        const uint32_t sc = scopeWith(scope, tokenOverridesOf(*d), entry);
        auto& slot = tokenUses_[sc ? n + '\x1f' + std::to_string(sc) : n];
        if (slot.first != d) {
            slot.first = d;
            slot.second = plainDef(*d, sc) ? json() : preparedDef(*d, sc);
        }
        return slot.second.is_null() ? d : &slot.second;
    };
}

// (the definitions the same as last frame - the host's version unchanged, and the tokens with it -: their hashes and
// scripts, kept by address, still hold; else the widget hashed)
bool Core::definitionsHeld(const json& widget)
{
    const bool held = definitionVersion && &widget == versionedAt_ && definitionVersion == versionedIs_;
    if (!held) {
        versionedHash_ = hashJson(widget);
        versionedAt_ = definitionVersion ? &widget : nullptr;
        versionedIs_ = definitionVersion;
    }
    return held;
}

// (a new definition - or new tokens: the state it starts with, what it had kept where it still has those keys; the
// widget the same, only the tokens new, or never laid out: all of it, a member the host or a handler added too)
void Core::newDefinition(const json& widget, uint64_t h)
{
    releaseInputs();
    const uint32_t rootScope = scopeWith(0, tokenOverridesOf(widget), nullptr);
    defHash_ = h;
    def_ = plainDef(widget, rootScope) ? widget : preparedDef(widget, rootScope);
    trees_.clear();   // (the others' trees: of the definition gone)
    json s = def_.value("state", json::object());
    const bool all = !root_.def || versionedHash_ == definedWidgetHash_;
    definedWidgetHash_ = versionedHash_;
    if (state.is_object())
        for (const auto& [k, v] : state.items())
            if (all || s.contains(k) || k == "#children") s[k] = v;
    state = s;
    stateReplaced();
}

// (a state put back by its host - kept from before it was laid out - gets the defaults it lacks, its own values kept)
// (both ordered by key: walked side by side, each default looked for once, not searched for - a page's state has
// thousands. An insertion leaves the walk's place in the state where it was)
void Core::mergeDefaults()
{
    const auto st = def_.find("state");
    if (st == def_.end() || !st->is_object()) return;
    const json::object_comparator_t before{};
    auto at = state.begin();
    for (auto d = st->begin(); d != st->end(); ++d) {
        while (at != state.end() && before(at.key(), d.key())) ++at;
        if (at == state.end() || before(d.key(), at.key())) {
            state[d.key()] = *d;
            stateChanged(d.key());
        }
    }
}

// (the widget a frame is of: its tokens and definitions taken, the state it starts with in place - whether the
// definitions are the last frame's, and the time its hashing took)
bool Core::holdWidget(const json& widget, const Resolve& resolve, double& hashMs)
{
    const uint64_t th = refreshTokens();
    setResolver(resolve);
    const double begun = clockMs();
    const bool held = definitionsHeld(widget);
    const uint64_t h = hashMix(versionedHash_, th);
    hashMs = clockMs() - begun;
    if (h != defHash_) newDefinition(widget, h);
    // (not walked for the defaults while a reporting host's state holds them all: nothing erased since they were merged)
    else if (state.is_object() && !(defaultsHeld_ && reportsChanges && !walkWhole_)) mergeDefaults();
    defaultsHeld_ = state.is_object();
    return held;
}

void Core::startState(const json& widget, const Resolve& resolve)
{
    double hashMs = 0;
    holdWidget(widget, resolve, hashMs);
}

// (an app, or anything that says how it adapts: as big as its area, laid out in it)
static bool adaptsToArea(const json& def)
{ return def.contains("layout") || flag(def, "fit") || def.contains("minSize") || def.contains("maxSize") || def.contains("scaling") || def.contains("aspect"); }

// (an app in its window, or any root a page fits to its element (fitArea): minSize, maxSize, scaling and aspect, shown centred, as
// layout.md's fit has it; else, a preview, its design size fitted with a margin)
Core::RootFit Core::rootFit(Rect area, float zoom) const
{
    const json sz = def_.value("size", json::array({ 100, 40 }));
    if (!sz.is_array() || sz.size() != 2 || !sz[0].is_number() || !sz[1].is_number()) throw std::runtime_error("Widget size must resolve to two numbers");
    RootFit f{ sz[0].get<float>(), sz[1].get<float>(), 0 };
    constexpr float previewShare = .9f;   // (a preview's share of its area: a tenth of it a margin round the component)
    f.z = zoom > 0 ? zoom : std::min(area.w / f.w, area.h / f.h) * previewShare;
    if (((adaptsToArea(def_) && fillArea) || fitArea) && zoom <= 0) {
        const layout::Fit fit = layout::fitOf(def_, area.w, area.h);
        f.w = (float)fit.w;
        f.h = (float)fit.h;
        f.z = fit.scale > 0 ? (float)fit.scale : 1;   // (an empty area shows nothing: no zoom of 0 to divide by)
    }
    return f;
}

// (a resize glide begun when the root's size changes, and stepped)
void Core::stepGlide(const RootFit& f, double nowMs)
{
    if (resizeGlide && root_.def && glideW_ > 0 && (f.w != glideW_ || f.h != glideH_)) startGlide();
    glideW_ = f.w;
    glideH_ = f.h;
    if (!glideFrom_.empty()) {
        const float u = std::min(1.f, (float)(nowMs - glideT0_) / 220);
        glideE_ = 1 - std::pow(1 - u, 3.f);
        if (u >= 1) glideFrom_.clear();
    }
}

// (the frame's pixel scale and env: its size, density and orientation, told to the scripts that read it)
void Core::frameEnv(Rect area, float z, float pixelScale)
{
    pixelScale_ = pixelScale > 0 ? pixelScale : 1;
    envW_ = area.w / z;
    envH_ = area.h / z;
    envDensity_ = z * pixelScale_;
    if (area.h > 0) {   // (env.orientation: from the area's proportions, held while the host resizes)
        const auto tok = [&](const char* k, double d) {
            const auto t = tokens.find(k);
            return t != tokens.end() && t->is_number() ? t->get<double>() : d;
        };
        frameAspect_ = area.w / area.h;
        orientation_ = layout::orientationOf(frameAspect_, orientation_, resizing, tok("layout.orientation.threshold", 1.15), tok("layout.orientation.hold", 0.05));
    }
    if (usesEnv_) pushEnv();
}

// (the root's box, centred in the area; at a set zoom on whole device pixels - so edges on the design grid stay crisp at any DPI)
static Rect centredBox(Rect area, float w, float hh, float z, float zoom, float pixelScale)
{
    float ox = area.x + (area.w - w * z) / 2, oy = area.y + (area.h - hh * z) / 2;
    if (zoom > 0) {
        const float s = pixelScale > 0 ? pixelScale : 1.f;
        ox = std::round(ox * s) / s;
        oy = std::round(oy * s) / s;
    }
    return { ox, oy, w * z, hh * z };
}

// (what is kept by definition: dropped when the definitions changed; the root's hash and its script)
void Core::holdDefinitions(bool held, uint64_t h)
{
    if (!held || h != heldDefHash_) {
        scriptKeys_.clear();
        defHashes_.clear();
        listed_.clear();
        heldDefHash_ = h;
    }
    listsHeld_ = held;
    defHashes_[&def_] = defHash_;   // (the root's: the widget's and the tokens', made above - not walked again)
    root_.scriptKey = ensureScript(def_);
}

void Core::buildTree(Rect box, float z)
{
    ownHash_ = state.contains("#children") ? hashJson(state["#children"]) : 0;
    const ViewOut rootView = makeView(def_, "", json::object(), -1, nullptr);
    const size_t built = subtreesBuilt;
    build(root_, def_, "", Node::noEntry, -1, rootView, box, z);
    // (the whole tree kept - nothing it was built from changed since the last frame -: its nodes where they were, so
    // their index too; the overlays as it last listed them, for evaluate makes its own list, of those it drew)
    if (subtreesBuilt != built) reindex();
    else overlays_ = indexedOverlays_;
}

void Core::layoutAt(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs)
{
    OOIDGET_UI_TRACE("core.layoutAt");
    now_ = nowMs;
    double hashMs = 0;
    const bool held = holdWidget(widget, resolve, hashMs);
    area_ = area;
    const RootFit f = rootFit(area, zoom);
    stepGlide(f, nowMs);
    frameEnv(area, f.z, pixelScale);
    const Rect box = centredBox(area, f.w, f.h, f.z, zoom, pixelScale);
    parts_ = {};
    parts_.hash = hashMs;
    drawn_.clear();
    holdDefinitions(held, defHash_);
    const double tb = clockMs();
    buildTree(box, f.z);
    if (settleFocus()) buildTree(box, f.z);   // (what an overlay did on coming into being: in this frame, not the next)
    parts_.build = clockMs() - tb;
}

// what a script's answer about a node hangs on: its script, its view, the ui it reads, env. 0: nothing to go by, ask
uint64_t Core::askedKey(const Node& n, uint32_t reads) const
{
    if (!n.viewP && !n.path.empty()) return 0;
    uint64_t k = hashMix(hashText(n.scriptKey), n.viewHash);
    k = hashMix(k, uiHash(n, reads));
    k = hashMix(k, envHash_);
    return k ? k : 1;
}

// (its motions' targets, as its script says them: asked again only when what they hang on changed)
const json& Core::motionTargetsOf(const Node& n, const json& nv)
{
    const uint64_t asked = askedKey(n, exprsOf(n).uiAside);
    AskedOf& memo = motionTargets_[n.path];
    if (!memo.key || memo.key != asked) {
        const std::string r = js(n.scriptKey, "__motion", json::array({ nv, ui(n), json::object() }).dump());
        memo.value = json::parse(r.empty() ? "{}" : r, nullptr, false);
        memo.key = script_->lastError.empty() ? asked : 0;
    }
    return memo.value;
}

// (the spec's: eased by a CSS easing over its duration, or a spring; reduced motion: at its target at once)
float Core::specMotion(Tween& t, const json& spec, float to, double nowMs)
{
    const motion::Spec ms = motion::specOf(spec);
    if (reducedMotion) {
        t.st = {};
        motion::moveTo(t.st, ms, to, nowMs);
        return to;
    }
    if (motion::moveTo(t.st, ms, to, nowMs)) animating_ = true;
    return (float)t.st.value;
}

// (an old "ease" over u, 0 to 1)
static float easeOf(const std::string& ease, float u)
{
    float e = u;
    if (ease == "easeOut") e = 1 - (1 - u) * (1 - u) * (1 - u);
    else if (ease == "easeIn") e = u * u * u;
    else if (ease == "easeInOut") e = u < .5f ? 4 * u * u * u : 1 - std::pow(-2 * u + 2, 3.f) / 2;
    else if (ease == "spring") e = u >= 1 ? 1 : 1 - std::exp(-6 * u) * std::cos(12 * u);   // (an overshoot, settling)
    return e;
}

// (an old "ease", as it was: from where it is toward its target over its duration)
float Core::easedMotion(Tween& t, const json& spec, float to, bool fresh, double now)
{
    if (fresh) {
        t.from = t.to = t.value = to;
        t.t0 = now;
    } else if (to != t.to) {
        t.from = t.value;
        t.to = to;
        t.t0 = now;
    }   // (a new target: from where it is now, so a reversal is smooth)
    const float dur = std::max(1.f, spec.value("duration", 300.f));
    const float u = reducedMotion ? 1.f : std::min(1.f, (float)(now - t.t0) / dur);
    const float e = easeOf(spec.value("ease", std::string("easeOut")), u);
    t.value = t.from + (t.to - t.from) * e;
    if (u < 1) animating_ = true;
    return t.value;
}

// its motions stepped to now - each value toward its target (the spec's motion, Motion.h; an old "ease" as it was) -
// whether it is drawn or only laid out: a headless host eases as a drawn one
json Core::stepMotions(const Node& n, const json& nv)
{
    OOIDGET_UI_TRACE("core.evalNode.motion");
    const json& def = *n.def;
    json m = json::object();
    if (!def.contains("motions") && !def.contains("motion")) return m;
    auto& tw = tweens_[n.path];
    const json& targets = motionTargetsOf(n, nv);
    const json& specs = def.contains("motions") ? def["motions"] : def["motion"];
    for (const auto& [k, spec] : specs.items()) {
        const float to = targets.is_object() && targets.contains(k) && targets[k].is_number() ? targets[k].get<float>() : 0.f;
        auto [it, fresh] = tw.try_emplace(k);
        m[k] = it->second.shown = spec.contains("ease") ? easedMotion(it->second, spec, to, fresh, now_) : specMotion(it->second, spec, to, now_);
    }
    return m;
}

std::string Core::slotAt(float x, float y, Rect* r) const
{
    const Node* top = at(x, y);
    if (!top) return {};
    for (auto it = drawn_.rbegin(); it != drawn_.rend(); ++it)
        if (it->path == top->path && it->kind.rfind("slot ", 0) == 0 && it->r.contains(x, y)) {
            if (r) *r = it->r;
            return it->kind.substr(5);
        }
    return {};
}

std::vector<std::string> Core::uncompiled() { return uncompiledSources().list(); }

Core::Pick Core::pick(float x, float y) const
{
    const Node* n = at(x, y, false);
    if (!n) return {};
    Pick pk{ true, n->entry->value("use", std::string()), n->path, n->r };
    for (auto it = drawn_.rbegin(); it != drawn_.rend(); ++it)   // (the last drawn - the topmost - under the pointer)
        if (it->path == n->path && it->r.contains(x, y)) {
            pk.layer = it->layer;
            pk.layerR = it->r;
            pk.layerKind = it->kind;
            break;
        }
    return pk;
}

bool Core::pointerMove(float x, float y, double nowMs)
{
    now_ = nowMs;
    pointerX_ = x;
    pointerY_ = y;
    if (menu_.isOpen()) return menu_.hover(x, y);   // (the menu's row under the pointer highlighted; nothing else hovered)
    if (select_.dragging) return selectionDrag(x, y);
    if (edit_.selecting) {
        placeCaret(x, y);
        return true;
    }   // (dragging across the text: selecting)
    if (downSet_) {   // (pressed: a drag - from the state it had when pressed, by how far in its own units)
        const Node* n = find(down_);
        if (!n) return false;
        const float dx = (x - pressX_) / n->z, dy = (y - pressY_) / n->z;
        if (std::abs(dx) + std::abs(dy) > 2 / n->z) dragged_ = true;
        if (dragged_) call(*n, "drag", json::array({ pressState_, dx, dy, ui(*n), viewOf(*n) }));   // (its state as pressed, how far, and its state now - the web's five)
        return true;
    }
    return hoverTo(at(x, y), x, y);
}

// (the pointer rests on n now, or on nothing: the part it left and the one it came to are told)
bool Core::hoverTo(const Node* n, float x, float y)
{
    const bool set = n != nullptr;
    const std::string path = n ? n->path : std::string(), region = n ? regionOf(*n, x, y) : std::string();
    if (set == hoverSet_ && path == hover_ && region == hoverRegion_)
        return n && (exprsOf(*n).uiLayers | exprsOf(*n).uiAside) & UiPointer;   // (the same part: a change only to what reads where the pointer is)
    const bool moved = set != hoverSet_ || path != hover_, was = hoverSet_;
    const std::string from = hover_;
    hoverSet_ = set;
    hover_ = path;
    hoverRegion_ = region;
    if (moved && was) tellPointer(from, "pointerleave");
    if (moved && set) tellPointer(path, "pointerenter");
    return true;
}

void Core::tellPointer(const std::string& path, const char* handler)
{
    if (const Node* n = nodeAt(path)) call(*n, handler, json::array({ viewOf(*n), ui(*n) }));
}

bool Core::auxClick(float x, float y, double nowMs)
{
    now_ = nowMs;
    pointerX_ = x;
    pointerY_ = y;
    if (menu_.isOpen()) {
        menu_.close();
        return true;
    }
    for (const Node* n = at(x, y); n; n = above(*n))
        if (script_->has(n->scriptKey, "auxclick")) {
            call(*n, "auxclick", json::array({ viewOf(*n), ui(*n) }));
            return true;
        }
    return false;
}

// (an instance with no handler lets an event pass to its parent. A field or a focusable part keeps its press)
const Core::Node* Core::pressTarget(const Node* n) const
{
    for (const Node* p = n; p; p = p->path.empty() ? nullptr : (find(parentOf(p->path)) ? find(parentOf(p->path)) : &root_)) {
        for (const char* h : { "press", "drag", "release", "click", "dblclick" })
            if (script_->has(p->scriptKey, h)) return p;
        if (p->def->value("focusable", false) || p->entry->value("focusable", false) || inputOf(*p).n) return p;
    }
    return n;
}

// (a press outside the topmost modal overlay: that overlay dismissed, nothing else pressed)
bool Core::pressOutsideModal(float x, float y)
{
    for (auto overlay = overlays_.rbegin(); overlay != overlays_.rend(); ++overlay)
        if (!pointerExcluded(**overlay) && flag(*(*overlay)->entry, "modal")) {
            if (!(*overlay)->r.contains(x, y)) {
                downSet_ = false;
                down_.clear();
                dismiss(**overlay);
                return true;
            }
            break;
        }
    return false;
}

// (a click noted where and when it was: the first of a double click on a field)
void Core::noteClick(float x, float y)
{
    lastClick_ = now_;
    lastClickX_ = x;
    lastClickY_ = y;
}

// (a press while editing: on the field, the caret there - a second click soon after selects it all; with Shift, free
// text's selection extended to it - and taken; elsewhere, what was typed set and the press goes on)
bool Core::pressWhileEditing(float x, float y)
{
    const Node* on = at(x, y);
    if (!edit_.line.contains(x, y) && !(on && on->path == edit_.path && regionOf(*on, x, y).empty())) {
        endEdit(true);
        return false;
    }
    const bool extends = shiftHeld && edit_.free;   // (Shift with a press: the selection, from its anchor to there)
    const bool twice = !extends && now_ - lastClick_ < 400 && std::abs(x - lastClickX_) <= 4 && std::abs(y - lastClickY_) <= 4;   // (as Windows counts one: SM_CXDOUBLECLK)
    noteClick(x, y);
    if (twice && edit_.multiline) selectWord();   // (a text area's: the word clicked, not all its text)
    else if (twice) {
        edit_.anchor = 0;
        edit_.caret = (int)edit_.text.size();
    } else {
        placeCaret(x, y);
        if (!extends) edit_.anchor = edit_.caret;
        edit_.selecting = true;
    }
    edit_.since = now_;
    return true;
}

// (the word the caret is in or at: from the space before it to the space after it)
void Core::selectWord()
{
    const std::string& t = edit_.text;
    const auto space = [&](int i) {
        const auto ch = (unsigned char)t[(size_t)i];
        return ch < 128 && std::isspace(ch) != 0;
    };
    const auto back = [&](int i) { return utf8input::previous(t, i); };
    const auto on = [&](int i) { return utf8input::next(t, i); };
    const auto [a, b] = typeset::wordAround(edit_.caret, (int)t.size(), space, back, on);
    edit_.anchor = a;
    edit_.caret = b;
    edit_.upstream = false;
}

bool Core::pointerDown(float x, float y, double nowMs)
{
    utf8input::reset(this);
    now_ = nowMs;
    if (menu_.isOpen()) return menuPointerDown(x, y);
    if (pressOutsideModal(x, y)) return true;
    if (edit_.active && pressWhileEditing(x, y)) return true;
    pointerX_ = x;
    pointerY_ = y;
    for (const Node* o : std::vector<const Node*>(overlays_))
        if (!pointerExcluded(*o) && !o->r.contains(x, y)) dismiss(*o);   // (a press outside an overlay: as its entry says - a menu closes)
    if (selectionPress(x, y)) return true;   // (on selectable text: a selection begun, the press held back from the parts)
    return pressAt(x, y);
}

bool Core::pressAt(float x, float y)
{
    focusVisible_ = false;
    const Node* n = pressTarget(at(x, y));
    if (!n) return false;
    focus_ = n->path;
    focusSet_ = true;   // (the node last pressed: keys are its)
    downSet_ = true;
    down_ = n->path;
    downRegion_ = regionOf(*n, x, y);
    pressX_ = x;
    pressY_ = y;
    pressState_ = viewOf(*n);
    dragged_ = false;
    call(*n, "press", json::array({ viewOf(*n), ui(*n) }));
    return true;
}

bool Core::modalOpen() const
{
    return std::any_of(overlays_.begin(), overlays_.end(), [](const Node* node) { return flag(*node->entry, "modal"); });
}

Rect Core::findWhere(const std::string& key, const json& value) const
{
    std::function<const Node*(const Node&)> walk = [&](const Node& n) -> const Node* {
        // (its state as this frame laid it out, as its box: viewOf would make it again from every parent's, at each node)
        if (!n.hidden) {
            const json& v = n.path.empty() ? state : n.view();
            if (v.is_object())
                if (const auto it = v.find(key); it != v.end() && *it == value) return &n;
        }
        for (const auto& k : n.kids)
            if (const Node* r = walk(k)) return r;
        return nullptr;
    };
    const Node* n = walk(root_);
    return n ? n->r : Rect{};
}

template <class F> void Core::eachViewWith(const std::string& key, const F& f) const
{
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden) return;
        if (const json& v = n.path.empty() ? state : n.view(); v.is_object() && v.contains(key)) f(v, n.r);
        for (const auto& k : n.kids) walk(k);
    };
    walk(root_);
}

std::vector<std::pair<Core::json, Rect>> Core::findAll(const std::string& key) const
{
    std::vector<std::pair<json, Rect>> found;
    eachViewWith(key, [&](const json& view, Rect box) { found.emplace_back(view, box); });
    return found;
}

std::vector<Core::FoundView> Core::findViews(const std::string& key) const
{
    std::vector<FoundView> found;
    eachViewWith(key, [&](const json& view, Rect box) { found.push_back({ view, box }); });
    return found;
}

std::vector<Rect> Core::kidBoxes(size_t child) const
{
    std::vector<Rect> out;
    const std::string one = std::to_string(child), many = one + ".";
    for (const auto& k : root_.kids)
        if (!k.hidden && (k.path == one || k.path.rfind(many, 0) == 0)) out.push_back(k.r);
    return out;
}

bool Core::contextMenu(float x, float y, double nowMs)
{
    now_ = nowMs;
    pointerX_ = x;
    pointerY_ = y;
    menu_.close();
    if (textMenuAt(x, y)) return true;
    // (on a text field: its menu, the app's to show - "input.menu" with what it can do now; the pick back via editCommand)
    if (const Node* f = at(x, y); f && (edit_.active ? f->path == edit_.path :
                                                       (f->def->value("focusable", false) && inputOf(*f).n != nullptr &&
                                                        (*f->def)["layers"][inputOf(*f).layer]["input"].value("activate", std::string("click")) != "doubleClick"))) {
        const bool begun = edit_.active;   // (begun by this press: the caret goes where it is, nothing selected)
        if (!begun) {
            const InputHit h = inputOf(*f);
            beginEdit(*h.n, h.layer);
            placeClick(x, y);
        }
        const bool sel = begun && edit_.caret != edit_.anchor;
        const json params = {
            { "x", x }, { "y", y }, { "cut", sel }, { "copy", sel }, { "paste", clipboardGet && !clipboardGet().empty() }, { "selectAll", !edit_.text.empty() }, { "undo", !edit_.undo.empty() }
        };
        emitCommand({ { "method", "input.menu" }, { "params", params }, { "from", f->path } });
        return true;
    }
    for (const Node* n = at(x, y); n;) {
        // A secondary press supplies its own position, even without a prior
        // hover event. Bubble in each receiver's coordinates; do not synthesize
        // pointerMove, which could invoke an unrelated active drag.
        json contextUi = ui(*n);
        contextUi["px"] = contextUi["x"] = (x - n->r.x) / n->z;
        contextUi["py"] = contextUi["y"] = (y - n->r.y) / n->z;
        contextUi["rootX"] = (x - root_.r.x) / root_.z;
        contextUi["rootY"] = (y - root_.r.y) / root_.z;
        if (call(*n, "context", json::array({ viewOf(*n), contextUi }))) return true;
        if (n->path.empty()) break;
        n = find(parentOf(n->path));
        if (!n) n = &root_;
    }
    return false;
}

bool Core::pointerCancel(double nowMs)
{
    now_ = nowMs;
    edit_.selecting = false;
    select_.dragging = false;
    if (!downSet_) return false;
    const std::string path = down_;
    downSet_ = false;
    down_.clear();
    downRegion_.clear();
    pointerX_ = pointerY_ = -1e6f;
    if (hoverSet_) tellPointer(hover_, "pointerleave");
    hoverSet_ = false;
    hover_.clear();
    if (const Node* n = find(path)) {
        const char* handler = script_->has(n->scriptKey, "cancel") ? "cancel" : "release";
        call(*n, handler, json::array({ viewOf(*n), ui(*n) }));
    }
    return true;
}

// (a click that begins no edit: the part's click; a second soon after, near it, its dblclick - or a double-click field's edit)
void Core::clickPart(const Node& n, const InputHit& hit, bool doubleInput, float x, float y)
{
    const std::string path = n.path;
    call(n, "click", json::array({ viewOf(n), ui(n) }));
    const bool twice = clicked_.path == path && now_ - clicked_.at < 400 && std::abs(x - clicked_.x) <= 4 && std::abs(y - clicked_.y) <= 4;   // (as Windows counts one: SM_CXDOUBLECLK)
    clicked_ = twice ? ClickAt{} : ClickAt{ path, now_, x, y };   // (a third click starts another pair, as the DOM's dblclick)
    if (twice && doubleInput && !ctrlHeld) {
        beginEdit(*hit.n, hit.layer);
        noteClick(x, y);
    } else if (const Node* m = !twice ? nullptr : path.empty() ? &root_ : find(path)) call(*m, "dblclick", json::array({ viewOf(*m), ui(*m) }));
}

// (a press released where it began, not dragged: a field's edit begun, else a click)
void Core::releaseOn(const Node& n, float x, float y)
{
    InputHit hit = inputAt(x, y);
    if (!hit.n && n.def->value("focusable", false) && regionOf(n, x, y).empty()) hit = inputOf(n);   // (anywhere on a field - its icon too - as a text box takes a click)
    const bool doubleInput = hit.n && (*hit.n->def)["layers"][hit.layer]["input"].value("activate", std::string("click")) == "doubleClick";
    if (hit.n && hit.n->path == n.path && !doubleInput) {
        beginEdit(*hit.n, hit.layer);
        if (!flag((*hit.n->def)["layers"][hit.layer]["input"], "selectAll")) placeClick(x, y);
        noteClick(x, y);
    }   // (editing it, the caret where it was clicked; a double click's first)
    else
        clickPart(n, hit, doubleInput, x, y);
}

bool Core::pointerUp(float x, float y, double nowMs)
{
    now_ = nowMs;
    pointerX_ = x;
    pointerY_ = y;   // release and click observe this event, even without a preceding move
    if (menu_.isOpen()) return menuPointerUp(x, y);
    if (edit_.selecting) {
        edit_.selecting = false;
        if (const Wrapped* w = editWrap(); w && w->decorations) edit_.reveal = true;   // (decorated for the caret now: lines may move)
        return true;
    }
    if (select_.dragging)
        if (const auto done = selectionRelease()) return *done;   // (else a plain click: its press given to the parts now, and released)
    if (!downSet_) return false;
    if (const Node* n = find(down_); n && !dragged_ && inputBoxOf(*n).contains(x, y)) releaseOn(*n, x, y);
    if (const Node* n = find(down_)) call(*n, "release", json::array({ viewOf(*n), ui(*n) }));   // Every completed press releases, including an ordinary click with no movement.
    downSet_ = false;
    down_.clear();
    downRegion_.clear();
    pointerMove(x, y, nowMs);
    return true;
}

namespace {
// (a free-text input that edits several lines - layers.md: "multiline": its layer's text wrapped, edited or not)
bool wrapsInput(const json& l)
{
    const auto in = l.find("input");
    return in != l.end() && in->is_object() && flag(*in, "text") && flag(*in, "multiline");
}

// (a multi-line input that decorates its text)
static bool decoratedLayer(const json& l) { return wrapsInput(l) && l["input"].contains("decorate"); }
// (a text or runs layer whose text can be selected - layers.md's "Text selection": "selectable", and no input, whose
// edit has a selection of its own)
bool selectableLayer(const json& l) { return !l.contains("input") && flag(l, "selectable"); }
// (a text or runs layer laid out in lines by the core - layers.md's "Paragraph layout": one that gives breaking, or is
// justified, or is selectable; an input's lines are its own)
bool paragraphLayer(const json& l)
{
    const auto align = l.find("align");
    return !l.contains("input") && (l.contains("breaking") || l.contains("breaks") || (align != l.end() && *align == "justify") || flag(l, "selectable"));
}
// (a paragraph broken at its box's width: one that wraps, gives breaking or is justified - a selectable one that does
// none of them only at its line feeds, as the text it is would be drawn -, or where its breaks say)
bool breaksLines(const json& l)
{
    const auto align = l.find("align");
    return flag(l, "wrap") || l.contains("breaking") || l.contains("breaks") || (align != l.end() && *align == "justify");
}
// (a layer's breaks: the UTF-16 units of its text its lines start at - its author's, by its own measure -, ascending)
static std::vector<uint32_t> givenStarts(const json& l)
{
    std::vector<uint32_t> starts;
    for (const auto& b : l.value("breaks", json::array()))
        if (b.is_number() && b.get<double>() > 0) starts.push_back(b.get<uint32_t>());
    std::sort(starts.begin(), starts.end());
    return starts;
}
// a wrapped text's line pitch, in ems, when its layer gives none: the page's wrapped text's (SvgWrite's CSS line-height)
constexpr float kLinePitch = 1.35f;
float lineHeightOf(const json& l)
{
    const auto it = l.find("lineHeight");
    return it != l.end() && it->is_number() && it->get<float>() > 0 ? it->get<float>() : kLinePitch;
}
constexpr float kNewlineMark = .3f;   // (a selected line break, in ems: shown past its line's end)
// (a selection's colour where nothing gives one - an input's "selection", the "selection" token - and its opacity)
constexpr const char* kSelectionColour = "#3d7bd9";
constexpr uint32_t kSelectionRgb = 0x3d7bd9;
constexpr float kSelectionAlpha = .35f;
constexpr float kWheelLines = 3;   // (a wheel notch over an edit with no scroll of its own: lines scrolled)
std::string wrapKey(const std::string& path, size_t layer) { return path + '#' + std::to_string(layer); }
}

// --- inputs: a text layer's "input" - { mask: "___.___" (_ a digit's place, anything else a literal), value: JS (s) ->
// its text, commit: JS (s, v) -> the state an edited text sets } - edited in place: caret, selection, the keyboard -------

// (an input with "activate": "key" is begun only by its part's "$edit" or by F2 on the listbox it is the selected option
// of - a rename -: a press on it is its part's, it is no field to Tab to)
static bool keyActivated(const json& layer)
{
    const auto i = layer.find("input");
    return i != layer.end() && i->is_object() && i->value("activate", std::string()) == "key";
}

Core::InputHit Core::inputAt(float x, float y) const
{
    const Node* n = at(x, y);
    if (!n || !regionOf(*n, x, y).empty()) return {};   // (a named region - a chevron - is not the text)
    if (flag(n->view(), "disabled")) return {};   // (a disabled field: not edited)
    const InputHit offered = inputOf(*n);
    if (!offered.n) return {};
    const auto layers = n->def->value("layers", json::array());
    const bool noneShown = layerHidden(*n, offered.layer);   // (then each has its place, as inputOf says)
    for (size_t i = 0; i < layers.size(); ++i) {
        const json& l = layers[i];
        if (!l.contains("input") || keyActivated(l) || (!noneShown && layerHidden(*n, i))) continue;
        const Rect b = inputRect(*n, i);
        const Rect r{ n->r.x + b.x * n->z, n->r.y + b.y * n->z, b.w * n->z, b.h * n->z };
        if (r.contains(x, y)) return { n, i };
    }
    return {};
}

// (a box as given: four numbers)
static bool isBox(const json& b)
{
    return b.is_array() && b.size() == 4 && std::all_of(b.begin(), b.end(), [](const json& v) { return v.is_number(); });
}

// (as drawn: computed by its boxExpr, else anchored by its frame to the node's size, else its box; empty without one)
Rect Core::inputRect(const Node& n, size_t i) const
{
    const json& layer = (*n.def)["layers"][i];
    json b = layer.value("box", json::array({ 0, 0, 0, 0 }));
    if (layer.contains("frame")) {
        const float w = n.r.w / n.z, h = n.r.h / n.z;
        const json u = { { "w", w }, { "h", h } };
        const json& s = n.view();
        const json m = motionsOf(n);
        const auto fb = frameBox(layer["frame"], w, h, [&](const json& v) { return const_cast<Core*>(this)->num(v, s, u, 0, &m); });
        b = json::array({ fb[0], fb[1], fb[2], fb[3] });
    }
    if (layer.contains("boxExpr"))
        if (json v = layerNow(n, i).value("box", json()); isBox(v)) b = std::move(v);
    return { b[0].get<float>(), b[1].get<float>(), b[2].get<float>(), b[3].get<float>() };
}

// (a mask's groups of digits' places: each run of '_' between its literals, as [start, end))
static std::vector<std::pair<size_t, size_t>> maskGroups(const std::string& mask)
{
    std::vector<std::pair<size_t, size_t>> groups;
    size_t s0 = 0;
    for (size_t i = 0; i <= mask.size(); ++i)
        if (i == mask.size() || mask[i] != '_') {
            groups.push_back({ s0, i });
            s0 = i + 1;
        }
    return groups;
}

// (a value's digits, split at the mask's literals)
static std::vector<std::string> maskParts(const std::string& value, const std::string& mask)
{
    std::vector<std::string> parts;
    std::string cur;
    for (char ch : value) {
        if (std::isdigit((unsigned char)ch)) cur += ch;
        else if (mask.find(ch) != std::string::npos) {
            parts.push_back(cur);
            cur.clear();
        }
    }
    parts.push_back(cur);
    return parts;
}

// (the value into the mask: split at the literals; the first group right-aligned in its places, the others left. firstEnd:
// where the first group - the whole part - ends)
static std::string maskedText(const std::string& mask, const std::string& value, size_t& firstEnd)
{
    std::string text(mask.size(), ' ');
    for (size_t i = 0; i < mask.size(); ++i)
        if (mask[i] != '_') text[i] = mask[i];
    const auto groups = maskGroups(mask);
    const auto parts = maskParts(value, mask);
    for (size_t g = 0; g < groups.size() && g < parts.size(); ++g) {
        const auto [a, b] = groups[g];
        const std::string& p = parts[g];
        const size_t n2 = std::min(p.size(), b - a);
        if (g == 0)
            for (size_t k = 0; k < n2; ++k) text[b - n2 + k] = p[p.size() - n2 + k];
        else
            for (size_t k = 0; k < n2; ++k) text[a + k] = p[k];
    }
    firstEnd = groups.front().second;
    return text;
}

void Core::beginEdit(const Node& n, size_t layer)
{
    utf8input::reset(this);
    const json& l = (*n.def)["layers"][layer];
    const std::string r = js(n.scriptKey, "__inputValue", json::array({ (int)layer, viewOf(n) }).dump());
    const json v = json::parse(r.empty() ? "\"\"" : r, nullptr, false);
    const std::string value = v.is_string() ? v.get<std::string>() : std::string();
    Edit e;
    e.since = now_;
    e.active = true;
    e.path = n.path;
    e.layer = layer;
    e.reveal = true;
    if (flag(l["input"], "text")) {   // (free text: its value as it is, all selected)
        e.free = true;
        e.multiline = flag(l["input"], "multiline");
        e.text = value;
        e.anchor = 0;
        e.caret = (int)e.text.size();
    } else {
        e.mask = l["input"].value("mask", std::string("________"));
        size_t firstEnd = 0;
        e.text = maskedText(e.mask, value, firstEnd);
        // (the caret after the whole part's last digit, that digit marked; the first digit typed starts a fresh number)
        e.caret = e.anchor = (int)firstEnd;
        e.fresh = true;
    }
    edit_ = std::move(e);
}

void Core::endEdit(bool commit)
{
    utf8input::reset(this);
    if (!edit_.active) return;
    const Edit e = edit_;
    edit_ = Edit{};
    const Node* n = find(e.path);
    if (!commit || !n) return;
    if (e.free && e.undo.empty() && (*n->def)["layers"][e.layer]["input"].value("activate", std::string("click")) == "doubleClick") return;
    std::string v;
    for (size_t i = 0; i < e.text.size(); ++i)
        if (e.free || e.text[i] != ' ') v += e.text[i];   // (its digits and literals; free text as typed)
    const std::string r = inputCommit(*n, e.layer, v);
    const json j = json::parse(r.empty() ? "null" : r, nullptr, false);
    if (j.is_object()) applyResult(*n, j);
    else if (r.empty() && !script_->lastError.empty()) error = script_->lastError;   // (a command too: { $cmd })
}

int Core::placeAt(float x) const
{
    const auto& g = edit_.glyphs;
    if (g.empty()) return 0;
    int best = 0, bestByte = 0;
    float bd = 1e9f;
    // (each character's first glyph a caret stop - a UTF-16 surrogate pair is one character, its middle not one -, the
    // text's bytes walked alongside: a mask's glyphs are its bytes)
    for (int k = 0, byte = 0;;) {
        const float bx = k == 0 ? g[0].first : k == (int)g.size() ? g.back().second : (g[k - 1].second + g[k].first) / 2;
        if (std::abs(bx - x) < bd) {
            bd = std::abs(bx - x);
            best = k;
            bestByte = byte;
        }
        if (k >= (int)g.size() || (edit_.free && byte >= (int)edit_.text.size())) break;
        k += edit_.free ? utf8input::glyphUnits(edit_.text, byte) : 1;
        byte = edit_.free ? utf8input::next(edit_.text, byte) : byte + 1;
        k = std::min(k, (int)g.size());
    }
    return edit_.free ? bestByte : best;
}

Core::Ends Core::decorEnds(const Wrapped& w) const
{
    if (edit_.placeX >= 0) return {};
    if (edit_.selecting) return { w.caret, w.anchor };
    return { (size_t)edit_.caret, (size_t)edit_.anchor };
}

void Core::placeCaret(float x, float y)
{
    edit_.goalX = -1;
    edit_.reveal = true;
    edit_.upstream = false;
    Wrapped* w = editWrap();
    if (!w && edit_.multiline) {   // (its lines not laid out yet: placed there once they are, as a click that began the edit)
        edit_.placeX = x;
        edit_.placeY = y;
        return;
    }
    if (!w) {
        edit_.caret = placeAt(x);
        return;
    }
    const wrap::Line& l = w->layout.lines()[w->layout.lineAt(y - w->in.y + w->scroll)];
    const wrap::Caret c = w->layout.nearest(l, x - w->lineLeft(l));
    edit_.caret = (int)c.byte;
    edit_.upstream = c.upstream;
}

// (where the text was laid out as it is - a multi-line input's, drawn the frame before -: at once; else once it is, at the
// frame, and till then the caret at its end, nothing selected - a key before that frame adds to the text, never replaces it)
void Core::placeClick(float x, float y)
{
    edit_.placeX = x;   // (to be placed: till it is, a decorated input stays as the click saw it)
    edit_.placeY = y;
    if (Wrapped* w = editWrap()) return placePendingClick(*w);
    if (edit_.free) edit_.anchor = edit_.caret;
}

// (a click's place, now there are lines to find it in: the caret there, nothing selected, a decorated input decorated
// with it)
void Core::placePendingClick(Wrapped& w)
{
    placeCaret(edit_.placeX, edit_.placeY);
    edit_.anchor = edit_.caret;
    edit_.placeX = edit_.placeY = -1;
    layOutWrapped(w, edit_.text, decorEnds(w));
}

void Core::clearSelection()
{
    const int a = std::min(edit_.caret, edit_.anchor), b = std::max(edit_.caret, edit_.anchor);
    if (edit_.free) {
        edit_.text.erase((size_t)a, (size_t)(b - a));
        edit_.caret = edit_.anchor = a;
        return;
    }
    for (int i = a; i < b; ++i)
        if (edit_.mask[i] == '_') edit_.text[i] = ' ';
    edit_.caret = edit_.anchor = a;
}

// (where a mask's whole part - its first group - ends: at its first literal, else its end)
static int wholePartEnd(const std::string& mask)
{
    int end = (int)mask.size();
    for (int p = 0; p < (int)mask.size(); ++p)
        if (mask[p] != '_') {
            end = p;
            break;
        }
    return end;
}

void Core::typeDigit(char d)
{
    const int end = wholePartEnd(edit_.mask);
    if (edit_.fresh) {   // (the first digit typed: a new number - every place emptied, typed from the whole part's end)
        edit_.fresh = false;
        for (size_t k = 0; k < edit_.mask.size(); ++k)
            if (edit_.mask[k] == '_') edit_.text[k] = ' ';
        edit_.caret = edit_.anchor = end;
    }
    if (edit_.caret != edit_.anchor) clearSelection();
    if (edit_.caret <= end && !edit_.text.empty() && edit_.text[0] == ' ') {   // (the first group - the whole part - filled from the right, as a calculator)
        for (int p = 0; p + 1 < end; ++p) edit_.text[p] = edit_.text[p + 1];
        edit_.text[end - 1] = d;
        edit_.caret = edit_.anchor = end;
        return;
    }
    for (int p = edit_.caret; p < (int)edit_.mask.size(); ++p)
        if (edit_.mask[p] == '_') {
            edit_.text[p] = d;
            edit_.caret = edit_.anchor = p + 1;
            return;
        }
}

// (free text: the character before the caret, or after it)
void Core::eraseFree(bool forward)
{
    if (forward) {
        if (edit_.caret < (int)edit_.text.size()) edit_.text.erase((size_t)edit_.caret, (size_t)(utf8input::next(edit_.text, edit_.caret) - edit_.caret));
    } else if (edit_.caret > 0) {
        const int before = utf8input::previous(edit_.text, edit_.caret);
        edit_.text.erase((size_t)before, (size_t)(edit_.caret - before));
        edit_.caret = edit_.anchor = before;
    }
}

// (a mask's digit: the whole part's last, as a calculator - the rest shifted right -, else the next place's or the one before)
void Core::eraseMasked(bool forward)
{
    const int end = wholePartEnd(edit_.mask);
    if (!forward && edit_.caret == end && end > 0) {
        for (int p = end - 1; p > 0; --p) edit_.text[p] = edit_.text[p - 1];
        edit_.text[0] = ' ';
        return;
    }
    if (forward) {
        for (int p = edit_.caret; p < (int)edit_.mask.size(); ++p)
            if (edit_.mask[p] == '_') {
                edit_.text[p] = ' ';
                return;
            }
    } else
        for (int p = edit_.caret - 1; p >= 0; --p)
            if (edit_.mask[p] == '_') {
                edit_.text[p] = ' ';
                edit_.caret = edit_.anchor = p;
                return;
            }
}

void Core::erase(bool forward)
{
    edit_.fresh = false;
    if (edit_.caret != edit_.anchor) {
        clearSelection();
        return;
    }
    if (edit_.free) eraseFree(forward);
    else eraseMasked(forward);
}

std::vector<const Core::Node*> Core::focusables() const
{
    std::vector<const Node*> out;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden) return;
        if (flag(*n.entry, "focusable") || flag(*n.def, "focusable")) out.push_back(&n);
        for (const auto& k : n.kids) walk(k);
    };
    walk(root_);
    return out;
}

void Core::moveFocus(bool back)
{
    const auto fs = focusables();
    if (fs.empty()) return;
    // (how many come before the focus in tree order: it need not be one of them - a node pressed)
    int before = 0, self = 0;
    bool past = false;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden || past) return;
        const bool can = flag(*n.entry, "focusable") || flag(*n.def, "focusable");
        if (focusSet_ && n.path == focus_) {
            past = true;
            self = can;
            return;
        }
        before += can;
        for (const auto& k : n.kids) walk(k);
    };
    walk(root_);
    const int count = (int)fs.size(), to = !past ? (back ? count - 1 : 0) : back ? before - 1 : before + self;
    if (to < 0 || to >= count) {
        focus_.clear();
        focusSet_ = false;
        focusVisible_ = false;
        focusLeft_ = back ? -1 : 1;
        return;
    }   // (past the ends: out, to the host)
    focus_ = fs[(size_t)to]->path;
    focusSet_ = true;
    focusVisible_ = true;
    revealFocus();
}

// (how far a scroller scrolls, in its units, to show [start, start + length) on its axis: it all where it fits, else its
// start - at most to its content's end)
static double scrolledTo(double cur, double start, double length, double edge, double extent, double z, double content)
{
    const double delta = length > extent || start < edge ? start - edge : std::max(0.0, start + length - edge - extent);
    const double room = content - extent / z;
    return std::clamp(cur + delta / z, 0.0, std::max(0.0, room));
}

// (one axis of a scroller above the focus: scrolled - into patch - so the focus shows, what shows of it moved with it)
void Core::revealOnAxis(const Node& p, const json& ws, const json& view, bool vertical, Rect& visible, json& patch) const
{
    const char* axis = vertical ? "y" : "x";
    if (!ws.contains(axis) || !ws[axis].is_string()) return;
    const std::string key = ws[axis].get<std::string>();
    const auto old = view.find(key);
    if (old != view.end() && !old->is_number()) return;
    const double cur = old == view.end() ? 0.0 : old->get<double>();
    const double start = vertical ? visible.y : visible.x, length = vertical ? visible.h : visible.w;
    const double edge = vertical ? p.r.y : p.r.x, extent = vertical ? p.r.h : p.r.w;
    const double to = scrolledTo(cur, start, length, edge, extent, p.z, vertical ? p.contentH : p.contentW);
    if (std::abs(to - cur) < 1e-5) return;
    patch[key] = to;
    if (vertical) visible.y -= (float)((to - cur) * p.z);
    else visible.x -= (float)((to - cur) * p.z);
}

void Core::revealFocus()
{
    const Node* focused = focusSet_ ? find(focus_) : nullptr;
    if (!focused) return;
    Rect visible = focused->r;
    for (const Node* p = focused->path.empty() ? nullptr : find(parentOf(focused->path)); p; p = p->path.empty() ? nullptr : find(parentOf(p->path))) {
        const json ws = p->def->value("wheelScroll", json());
        if (!ws.is_object() || p->z <= 0) continue;
        json patch = json::object();
        const json view = viewOf(*p);
        for (const bool vertical : { false, true }) revealOnAxis(*p, ws, view, vertical, visible, patch);
        if (!patch.empty()) write(*p, patch);
    }
}

bool Core::focusIn(bool back)
{
    if (focusSet_ || focusables().empty()) return false;
    moveFocus(back);
    return true;
}

bool Core::focusPath(const std::string& path, bool visible)
{
    const Node* n = find(path);
    if (!n || !focusThere(path)) return false;
    if (focusSet_ && focus_ == path) {
        focusVisible_ = focusVisible_ || visible;
        return true;
    }
    if (edit_.active && edit_.path != path) endEdit(true);   // (the keys move on: its edit ends, as a press elsewhere ends it)
    focus_ = path;
    focusSet_ = true;
    focusVisible_ = visible;
    focusAsked_ = true;
    revealFocus();
    return true;
}

std::optional<EditState> Core::editState() const
{
    if (!edit_.active || !edit_.free) return std::nullopt;
    return EditState{ edit_.path, edit_.text, edit_.caret, edit_.anchor };
}

json Core::focusedNode() const
{
    const Node* n = focusSet_ ? find(focus_) : nullptr;
    if (!n) return nullptr;
    json out = { { "path", n->path } };
    if (const std::string use = n->entry ? n->entry->value("use", std::string()) : std::string(); !use.empty()) out["use"] = use;
    if (const std::string id = identityAt(n->path); !id.empty()) out["id"] = id;
    return out;
}

std::string Core::identityAt(const std::string& path) const
{
    const Node* n = find(path);
    return n && n->entry ? entryIdentity(*n->entry) : std::string();
}

std::optional<std::string> Core::pathOfIdentity(const std::string& identity) const
{
    if (identity.empty()) return std::nullopt;
    std::optional<std::string> found;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden || found) return;
        if (n.entry && entryIdentity(*n.entry) == identity) found = n.path;
        for (const auto& k : n.kids) walk(k);
    };
    walk(root_);
    return found;
}

std::string Core::focusedComponent() const
{
    if (!focusSet_) return {};
    const Node* node = find(focus_);
    return node && node->entry ? node->entry->value("use", std::string()) : std::string();
}

void Core::focusOut()
{
    // Release to the original recipient before focus is cleared; later platform key-up is a no-op.
    releaseInputs();

    if (edit_.active) endEdit(true);
    focus_.clear();
    focusSet_ = false;
    focusVisible_ = false;
    if (hoverSet_) tellPointer(hover_, "pointerleave");   // (what a part shows for the pointer resting on it ends with the window's keys)
}

bool Core::offerKey(const Node& n, const json& event, bool ctrl, bool alt)
{
    if (!script_->has(n.scriptKey, "key")) return false;
    json u = ui(n);
    u["ctrl"] = ctrl;
    u["alt"] = alt;
    const std::string r = script_->call(n.scriptKey, "key", json::array({ viewOf(n), event, u }).dump());
    if (r.empty()) {
        if (!script_->lastError.empty()) error = script_->lastError;
        return false;
    }
    const bool handled = applyResult(n, json::parse(r, nullptr, false));
    if (handled && script_->has(n.scriptKey, "keyUp")) heldKeys_.try_emplace(event.value("code", std::string()), n.path, event);
    return handled;
}

void Core::releaseInputs()
{
    pointerCancel(now_);
    releaseKeys();
}

void Core::releaseKeys()
{
    const auto held = heldKeys_;
    for (const auto& [code, recipient] : held) releaseKey(code, recipient.second);
}

bool Core::releaseKey(const std::string& code, const json& event)
{
    auto it = heldKeys_.find(code);
    if (it == heldKeys_.end()) return false;
    if (it->second.second.value("__shortcut", false)) {
        heldKeys_.erase(it);
        return true;
    }
    const std::string path = it->second.first;
    heldKeys_.erase(it);
    const Node* n = find(path);
    if (!n || !script_->has(n->scriptKey, "keyUp")) return false;
    const std::string r = script_->call(n->scriptKey, "keyUp", json::array({ viewOf(*n), event, ui(*n) }).dump());
    if (r.empty()) {
        if (!script_->lastError.empty()) error = script_->lastError;
        return false;
    }
    return applyResult(*n, json::parse(r, nullptr, false));
}

namespace {
// a virtual key's DOM names, for a host that has only the key: { key, code } as a KeyboardEvent gives them
void domNames(int vk, bool plainShift, std::string& key, std::string& code)
{
    static const std::map<int, std::pair<const char*, const char*>> named{ { 0x2E, { "Delete", "Delete" } },
                                                                           { 0x08, { "Backspace", "Backspace" } },
                                                                           { 0x25, { "ArrowLeft", "ArrowLeft" } },
                                                                           { 0x26, { "ArrowUp", "ArrowUp" } },
                                                                           { 0x27, { "ArrowRight", "ArrowRight" } },
                                                                           { 0x28, { "ArrowDown", "ArrowDown" } },
                                                                           { 0x0D, { "Enter", "Enter" } },
                                                                           { 0x1B, { "Escape", "Escape" } },
                                                                           { 0x20, { " ", "Space" } },
                                                                           { 0x24, { "Home", "Home" } },
                                                                           { 0x23, { "End", "End" } },
                                                                           { 0x09, { "Tab", "Tab" } },
                                                                           { 0x21, { "PageUp", "PageUp" } },
                                                                           { 0x22, { "PageDown", "PageDown" } },
                                                                           { 0x5D, { "ContextMenu", "ContextMenu" } },
                                                                           { 0xBB, { "=", "Equal" } },   // (the "=" and "+" key, and "-": zoom chords name them)
                                                                           { 0xBD, { "-", "Minus" } },
                                                                           { 0x14, { "CapsLock", "CapsLock" } } };
    std::string k, c;
    if (const auto it = named.find(vk); it != named.end()) {
        k = it->second.first;
        c = it->second.second;
    } else if (vk >= 'A' && vk <= 'Z') {
        k = std::string(1, (char)(plainShift ? vk : vk + 32));
        c = "Key" + std::string(1, (char)vk);
    } else if (vk >= '0' && vk <= '9') {
        k = std::string(1, (char)vk);
        c = "Digit" + k;
    } else if (vk >= 0x70 && vk <= 0x7B) c = k = "F" + std::to_string(vk - 0x6F);
    if (key.empty()) key = k;
    if (code.empty()) code = c;
}
// (a shortcut's name, as the root's "keys" name it: "ctrl+alt+shift+" as held, then the key's name in lower case)
std::string comboOf(const std::string& name, bool ctrl, bool alt, bool shift)
{
    std::string combo;
    if (ctrl) combo += "ctrl+";
    if (alt) combo += "alt+";
    if (shift) combo += "shift+";
    for (char ch : name) combo += char(std::tolower(static_cast<unsigned char>(ch)));
    return combo;
}
}

bool Core::keyUp(const KeyEvent& e, double nowMs)
{
    now_ = nowMs;
    std::string name = e.key, code = e.code;
    domNames(e.vk, e.shift && !e.ctrl && !e.alt, name, code);
    return releaseKey(code, json{ { "key", name }, { "code", code }, { "shift", e.shift }, { "ctrl", e.ctrl }, { "alt", e.alt }, { "meta", e.meta } });
}

bool Core::hasShortcut(const KeyEvent& e) const
{
    std::string name = e.key, code = e.code;
    const bool ctrl = e.ctrl || e.meta;
    domNames(e.vk, e.shift && !ctrl && !e.alt, name, code);
    return def_.value("keys", json::object()).contains(comboOf(name, ctrl, e.alt, e.shift));
}

// key's stages share the key offered to the parts: its DOM names, interaction.md's k, its modifiers (ctrl: Ctrl or Command)
struct Core::KeyOffer {
    std::string name, code;
    json event;
    bool shift, ctrl, alt;
};

// A held physical key belongs to its first recipient until release, including repeats after focus moves.
bool Core::heldKeyTaken(const KeyOffer& k)
{
    const auto held = heldKeys_.find(k.code);
    if (held == heldKeys_.end()) return false;
    if (held->second.second.value("__shortcut", false)) return true;
    if (const Node* original = find(held->second.first)) {
        offerKey(*original, k.event, k.ctrl, k.alt);
        return true;
    }
    heldKeys_.erase(held);
    return false;
}

// (a shortcut - the root's "keys": { "ctrl+s": { "$cmd": "save" } } - before the focused widget sees it: whether it was
// taken; none, nullopt)
std::optional<bool> Core::shortcutKey(const KeyOffer& k)
{
    const std::string combo = comboOf(k.name, k.ctrl, k.alt, k.shift);
    const json ks = def_.value("keys", json::object());
    if (!ks.contains(combo)) return std::nullopt;
    const auto& action = ks[combo];
    if (!action.is_string()) return applyResult(root_, action);
    if (modalOpen()) return false;
    const auto handler = action.get<std::string>();
    const bool handled = call(root_, handler.c_str(), json::array({ viewOf(root_), k.event, ui(root_) }));
    if (handled) {
        auto heldEvent = k.event;
        heldEvent["__shortcut"] = true;
        heldKeys_[k.code] = { root_.path, std::move(heldEvent) };
    }
    return handled;
}

// (the key offered to a part and then each part above it, the root's last: whether one took it - the focus then shown)
bool Core::offerUp(const Node* p, const KeyOffer& k)
{
    for (; p; p = p->path.empty() ? nullptr : (find(parentOf(p->path)) ? find(parentOf(p->path)) : &root_))
        if (offerKey(*p, k.event, k.ctrl, k.alt)) {
            focusVisible_ = true;
            return true;
        }
    return false;
}

// (Tab: the focused part's and those above it first - an overlay's: Tab may close it, as an ARIA menu's does -; else the
// next focusable one, Shift+Tab the one before)
bool Core::tabKey(const KeyOffer& k)
{
    if (focusSet_ && offerUp(find(focus_), k)) return true;
    if (focusables().empty()) return false;
    moveFocus(k.shift);
    return true;
}

// (Enter, Space or F2 on a field: its edit begun - a double-click field's by any of them, another's only where its part
// has no key handler of its own, and not by F2)
bool Core::keyEditsInput(const Node& n, const KeyOffer& k)
{
    if (k.ctrl || k.alt || (k.name != "Enter" && k.name != " " && k.name != "F2")) return false;
    const InputHit hit = inputOf(n);
    if (!hit.n) return false;
    const bool doubleInput = (*hit.n->def)["layers"][hit.layer]["input"].value("activate", std::string("click")) == "doubleClick";
    if (!doubleInput && (k.name == "F2" || script_->has(n.scriptKey, "key"))) return false;
    beginEdit(*hit.n, hit.layer);
    return true;
}

// (the key to the focused widget's behaviour - key(s, k, ui) - then its parents'; Enter or Space a focusable part's click
// where none took it)
bool Core::keyToFocused(const KeyOffer& k)
{
    if (!focusSet_) return false;
    const Node* n = find(focus_);
    if (!n) return false;
    if (keyEditsInput(*n, k) || offerUp(n, k)) return true;
    if (!k.ctrl && !k.alt && (k.name == "Enter" || k.name == " ") && n->def->value("focusable", false) && !script_->has(n->scriptKey, "key") && script_->has(n->scriptKey, "click")) {
        focusVisible_ = true;
        return call(*n, "click", json::array({ viewOf(*n), ui(*n) }));
    }
    return false;
}

// (a key while nothing is edited: a held key's, a shortcut, Tab, else the focused part's)
Core::KeyOffer Core::keyOffer(const KeyEvent& e, bool ctrl) const
{
    KeyOffer k{ e.key, e.code, json(), e.shift, ctrl, e.alt };
    domNames(e.vk, k.shift && !ctrl && !k.alt, k.name, k.code);
    if (!k.name.empty()) k.event = json{ { "key", k.name }, { "code", k.code }, { "shift", e.shift }, { "ctrl", e.ctrl }, { "alt", e.alt }, { "meta", e.meta } };   // (interaction.md's k)
    return k;
}

bool Core::keyToParts(const KeyEvent& e, bool ctrl)
{
    const KeyOffer k = keyOffer(e, ctrl);
    if (k.name.empty()) return false;
    if (heldKeyTaken(k)) return true;
    if (const auto taken = shortcutKey(k)) return *taken;
    if (e.vk == 0x09 && !ctrl && !k.alt) return tabKey(k);
    return keyToFocused(k);
}

// (where the caret steps to: a word's edge for Ctrl - free text's words -, a character; a mask's places one at a time)
int Core::caretStep(bool forward, bool ctrl)
{
    if (!edit_.free) return edit_.caret + (forward ? 1 : -1);
    const auto on = [&](int from) { return forward ? utf8input::next(edit_.text, from) : utf8input::previous(edit_.text, from); };
    int to = ctrl ? wordStep(edit_.caret, forward) : on(edit_.caret);
    if (const Wrapped* w = editWrap())   // (on past a hidden stretch's inside, to its edge)
        while (to > 0 && to < (int)edit_.text.size() && !w->layout.stopAt((uint32_t)to)) to = on(to);
    return to;
}

// (left, right - Ctrl: a word -, home, end: the caret moved, the selection with it unless Shift is held. False: not one)
bool Core::caretKey(int vk, bool shift, bool ctrl)
{
    const int n = (int)edit_.text.size();
    std::optional<int> to = wrappedCaretKey(vk, ctrl);
    if (!to) {
        edit_.upstream = false;
        switch (vk) {
        case 0x25: to = caretStep(false, ctrl); break;
        case 0x27: to = caretStep(true, ctrl); break;
        case 0x24: to = 0; break;
        case 0x23: to = n; break;
        default: return false;
        }
    }
    edit_.fresh = false;
    edit_.caret = std::clamp(*to, 0, n);
    if (!shift) edit_.anchor = edit_.caret;
    return true;
}

// (a multi-line input's: home and end - Ctrl: the whole text's -, up and down, a page up and down - the box's height in
// lines -, along its lines as laid out. None: not one of them, or not laid out - Left and Right step the text itself)
std::optional<int> Core::wrappedCaretKey(int vk, bool ctrl)
{
    Wrapped* w = editWrap();
    if (!w) return std::nullopt;
    const size_t at = w->layout.lineOf(caretOf());
    const wrap::Line& l = w->layout.lines()[at];
    switch (vk) {
    case 0x24: edit_.upstream = false; return ctrl ? 0 : (int)l.byte0;
    case 0x23: edit_.upstream = !ctrl && l.end == wrap::End::Word; return ctrl ? (int)edit_.text.size() : (int)w->layout.byteOf(l, w->layout.lastStop(l));
    case 0x26: return verticalTarget(*w, -1);
    case 0x28: return verticalTarget(*w, 1);
    case 0x21: return verticalTarget(*w, -(int)w->pageLines(at, false));
    case 0x22: return verticalTarget(*w, (int)w->pageLines(at, true));
    default: return std::nullopt;
    }
}

// (the caret by lines: at the goal x - the caret's x when the first of them was pressed - on the line so many away; past
// the first line the text's start, past the last its end)
int Core::verticalTarget(Wrapped& w, int by)
{
    const auto& lines = w.layout.lines();
    const size_t at = w.layout.lineOf(caretOf());
    if (edit_.goalX < 0) edit_.goalX = w.lineLeft(lines[at]) + w.layout.xOf(lines[at], (uint32_t)edit_.caret);
    const long to = (long)at + by;
    edit_.upstream = false;
    if (to < 0) return 0;
    if (to >= (long)lines.size()) return (int)edit_.text.size();
    const wrap::Line& l = lines[(size_t)to];
    if (l.whole) return (int)(by > 0 ? l.byte0 : w.layout.byteOf(l, w.layout.lastStop(l)));   // (a fold: into it where it is reached)
    const wrap::Caret c = w.layout.nearest(l, edit_.goalX - w.lineLeft(l));
    edit_.upstream = c.upstream;
    return (int)c.byte;
}

// (backspace, delete - Ctrl: the word before / up to the next one's start)
void Core::eraseKey(bool forward, bool ctrl)
{
    snapshot();
    if (edit_.free && ctrl && edit_.caret == edit_.anchor) edit_.anchor = wordStep(edit_.caret, forward);
    erase(forward);
    liveCommit();
}

// (Ctrl with a key while editing: select all, copy, cut, paste, undo - Shift: redo -, redo. False: none of them)
bool Core::editShortcut(int vk, bool shift, double nowMs)
{
    if (vk == 'A') return editCommand("selectAll", nowMs);
    const char* what = vk == 'C' ? "copy" : vk == 'X' ? "cut" : vk == 'V' ? "paste" : vk == 'Z' ? (shift ? "redo" : "undo") : vk == 'Y' ? "redo" : nullptr;
    if (!what) return false;
    editCommand(what, nowMs);
    return true;
}

// (a key while editing: the caret, erasing, done or given up, a shortcut; other keys the field's, unused)
namespace {
bool modifierKey(int vk) { return (vk >= 0x10 && vk <= 0x12) || vk == 0x5B || vk == 0x5C; }   // (Shift, Ctrl, Alt, the Windows keys)
bool verticalKey(int vk) { return vk == 0x26 || vk == 0x28 || vk == 0x21 || vk == 0x22; }   // (up, down, page up, page down)
}

bool Core::editKey(const KeyEvent& e, bool ctrl, double nowMs)
{
    if (!e.vk) return false;   // (a key with no place in an edit: a modifier alone, a dead key)
    edit_.since = now_;   // (the caret shown at once: its blink starts again; a click still to be placed is, once laid out)
    if (!modifierKey(e.vk)) edit_.reveal = true;   // (the view back to the caret: a multi-line input's)
    if (!modifierKey(e.vk) && !verticalKey(e.vk)) edit_.goalX = -1;
    if (keyPassed(e, ctrl)) return keyPastEdit(e, ctrl);
    if (caretKey(e.vk, e.shift, ctrl)) return true;
    switch (e.vk) {
    case 0x08:
    case 0x2E: eraseKey(e.vk == 0x2E, ctrl); return true;
    case 0x0D:   // (enter: a multi-line input's newline - Ctrl or Cmd: its edit done -, else the edit done)
        if (edit_.multiline && !ctrl) insertFree("\n");
        else endEdit(true);
        return true;
    case 0x1B: endEdit(false); return true;   // (escape)
    }
    return ctrl ? editShortcut(e.vk, e.shift, nowMs) || keyPastEdit(e, ctrl) : true;
}

// (a key the edited input passes on: one its "passKeys" names)
bool Core::keyPassed(const KeyEvent& e, bool ctrl) const
{
    const Node* n = edit_.path.empty() ? &root_ : find(edit_.path);
    if (!n) return false;
    const json& input = (*n->def)["layers"][edit_.layer]["input"];
    const auto keys = input.find("passKeys");
    return keys != input.end() && keys->is_array() && std::find(keys->begin(), keys->end(), keyOffer(e, ctrl).name) != keys->end();
}

// (Ctrl or Cmd with a key the authoring tool does not use - Cmd+S -: a shortcut's, else the edited part's own key, then those above
// it, as when nothing is edited. The edit goes on)
bool Core::keyPastEdit(const KeyEvent& e, bool ctrl)
{
    const KeyOffer k = keyOffer(e, ctrl);
    if (k.name.empty()) return false;
    if (const auto taken = shortcutKey(k)) return *taken;
    const Node* n = edit_.path.empty() ? &root_ : find(edit_.path);
    return n && offerUp(n, k);
}

// (free text in at the caret, over the selection: one change, one undo)
void Core::insertFree(const std::string& s)
{
    snapshot();
    if (edit_.caret != edit_.anchor) clearSelection();
    edit_.text.insert((size_t)edit_.caret, s);
    edit_.caret = edit_.anchor = edit_.caret + (int)s.size();
    edit_.upstream = false;
    edit_.goalX = -1;
    edit_.reveal = true;
    liveCommit();
}

bool Core::key(const KeyEvent& e, double nowMs)
{
    utf8input::reset(this);
    now_ = nowMs;
    const bool ctrl = e.ctrl || e.meta;   // (a shortcut's modifier: Ctrl, or Command)
    if (menu_.isOpen() && menuKey(e)) return true;   // (the context menu's while it is open - one it does not use closes it, and goes on)
    if (edit_.active && editKeyHook && offerEditKey(e, ctrl)) return true;   // (the host's first: Tab and Enter in a code editor)
    if (edit_.active && e.vk == 0x09 && !ctrl && !e.alt) endEdit(true);   // (Tab: the edit done, and on, as out of a form's field)
    if (edit_.active) return editKey(e, ctrl, nowMs);
    return keyToParts(e, ctrl) || selectionKey(e, ctrl) || selectedOptionKey(e, ctrl);   // (a key no part took: the selection's, the selected option's)
}

// (a multi-line free-text edit's key offered to the host: its reply applied; false - the edit's own key)
bool Core::offerEditKey(const KeyEvent& e, bool ctrl)
{
    if (!edit_.free || !edit_.multiline || !e.vk || modifierKey(e.vk)) return false;
    const KeyOffer k = keyOffer(e, ctrl);
    if (k.name.empty()) return false;
    const std::string path = edit_.path;
    const auto reply = editKeyHook(EditKeyOffer{ path, k.name, e.shift, ctrl, e.alt, edit_.text, edit_.caret, edit_.anchor });
    if (!reply || !edit_.active || edit_.path != path) return reply.has_value();   // (an edit the hook ended: nothing left to change)
    applyEditReply(*reply);
    return true;
}

// (a byte offset kept inside the text and on a character's first byte)
static int boundaryIn(const std::string& t, int at)
{
    at = std::clamp(at, 0, (int)t.size());
    while (at > 0 && at < (int)t.size() && ((unsigned char)t[(size_t)at] & 0xC0) == 0x80) --at;
    return at;
}

void Core::applyEditReply(const EditKeyReply& r)
{
    if (r.text && !utf8input::valid(*r.text)) return;   // (not text: refused, the key taken)
    const bool rewritten = r.text && *r.text != edit_.text;
    if (rewritten) snapshot();   // (a caret moved alone is no undo step)
    if (r.text) edit_.text = *r.text;
    edit_.caret = boundaryIn(edit_.text, r.caret ? *r.caret : rewritten ? (int)edit_.text.size() : edit_.caret);
    edit_.anchor = boundaryIn(edit_.text, r.anchor ? *r.anchor : r.caret || rewritten ? edit_.caret : edit_.anchor);
    edit_.upstream = false;
    edit_.goalX = -1;
    edit_.reveal = true;
    edit_.since = now_;
    if (rewritten) liveCommit();
}

void Core::snapshot()
{
    if (!edit_.active) return;
    edit_.undo.push_back({ edit_.text, edit_.caret, edit_.anchor });
    edit_.redo.clear();
    if (edit_.undo.size() > 200) edit_.undo.erase(edit_.undo.begin());
}

int Core::wordStep(int from, bool forward) const
{
    const std::string& t = edit_.text;
    const int n = (int)t.size();
    auto space = [&](int i) {
        const auto ch = (unsigned char)t[(size_t)i];
        return ch < 128 && std::isspace(ch) != 0;
    };
    int p = std::clamp(from, 0, n);
    if (forward) {
        while (p < n && !space(p)) p = utf8input::next(t, p);
        while (p < n && space(p)) p = utf8input::next(t, p);
    }   // (to the next word's start, as Windows' text boxes go)
    else {
        while (p > 0 && space(utf8input::previous(t, p))) p = utf8input::previous(t, p);
        while (p > 0 && !space(utf8input::previous(t, p))) p = utf8input::previous(t, p);
    }   // (to this word's start, or the one before's)
    return p;
}

// (the selection's text: its digits and literals - a mask's empty places left out -, free text as it is)
std::string Core::selectedText() const
{
    const int a = std::min(edit_.caret, edit_.anchor), b = std::max(edit_.caret, edit_.anchor);
    std::string s;
    for (int i = a; i < b; ++i)
        if (edit_.free || edit_.text[(size_t)i] != ' ') s += edit_.text[(size_t)i];
    return s;
}

// (the selection to the clipboard - cut: and taken out; nothing selected, nothing done)
bool Core::copySelection(bool cut)
{
    if (edit_.caret == edit_.anchor) return false;
    if (clipboardSet) clipboardSet(selectedText());
    if (cut) {
        snapshot();
        clearSelection();
        liveCommit();
    }
    return true;
}

bool Core::deleteSelection()
{
    if (edit_.caret == edit_.anchor) return false;
    snapshot();
    clearSelection();
    liveCommit();
    return true;
}

namespace {
// (free text pasted: its control characters left out but tabs - a multi-line input's line breaks kept, each CR LF or CR a LF)
std::string pastedText(const std::string& clip, bool multiline)
{
    std::string add;
    for (size_t i = 0; i < clip.size(); ++i) {
        const char ch = clip[i];
        if (multiline && ch == '\r') {
            add += '\n';
            if (i + 1 < clip.size() && clip[i + 1] == '\n') ++i;
        } else if ((unsigned char)ch >= 32 || ch == '\t' || (multiline && ch == '\n')) add += ch;
    }
    return add;
}
}

// (the clipboard's text in: free text over the selection, at once - one change, one undo -; a mask's typed, as keys)
bool Core::pasteClipboard(double nowMs)
{
    const std::string clip = clipboardGet ? clipboardGet() : std::string();
    if (clip.empty()) return false;
    if (edit_.free && !utf8input::valid(clip)) return false;
    if (edit_.free) {
        insertFree(pastedText(clip, edit_.multiline));
        return true;
    }
    snapshot();
    for (char ch : clip) character((wchar_t)(unsigned char)ch, nowMs);
    liveCommit();
    return true;
}

// (undo - or redo: the last change of its list put back, what it replaced onto the other)
bool Core::undoRedo(bool undo)
{
    auto& from = undo ? edit_.undo : edit_.redo;
    auto& to = undo ? edit_.redo : edit_.undo;
    if (from.empty()) return false;
    to.push_back({ edit_.text, edit_.caret, edit_.anchor });
    const Edit::Snap s = from.back();
    from.pop_back();
    edit_.text = s.text;
    edit_.caret = s.caret;
    edit_.anchor = s.anchor;
    liveCommit();
    return true;
}

bool Core::editCommand(const std::string& what, double nowMs)
{
    utf8input::reset(this);
    now_ = nowMs;
    if (!edit_.active) return what == "copy" ? copySelectionText() : what == "selectAll" && selectAllText();   // (the selection's, nothing edited)
    edit_.since = now_;
    edit_.goalX = -1;
    edit_.reveal = true;
    if (what == "selectAll") {
        edit_.placeX = -1;   // (all selected: a click still to be placed no longer is)
        edit_.anchor = 0;
        edit_.caret = (int)edit_.text.size();
        return true;
    }
    if (what == "copy" || what == "cut") return copySelection(what == "cut");
    if (what == "delete") return deleteSelection();
    if (what == "paste") return pasteClipboard(nowMs);
    if (what == "undo" || what == "redo") return undoRedo(what == "undo");
    return false;
}

Core::InputHit Core::inputOf(const Node& n) const
{
    return inputWhere(n, [](const json& l) { return !keyActivated(l); });
}

Core::InputHit Core::editableInputOf(const Node& n) const
{
    return inputWhere(n, [](const json&) { return true; });
}

// (of its input layers `takes` accepts, the first its view shows - a part of several kinds has an input for each, hidden
// but for its own -, or one with "activate": "key", which may be drawn only once it is asked for; else the first. None
// while it is disabled: a disabled field is not edited, by any way in)
Core::InputHit Core::inputWhere(const Node& n, bool (*takes)(const json& layer)) const
{
    if (flag(n.view(), "disabled")) return {};
    const auto ls = n.def->find("layers");   // (read where it is: no copy of a page's layers each time a press is placed)
    if (ls == n.def->end() || !ls->is_array()) return {};
    const auto accepted = [&](size_t i) {
        while (i < ls->size() && !((*ls)[i].contains("input") && takes((*ls)[i]))) ++i;
        return i;
    };
    const size_t first = accepted(0);
    if (first == ls->size()) return {};
    if (accepted(first + 1) == ls->size()) return { &n, first };   // (the only one, shown or not: nothing to ask the script)
    for (size_t i = first; i < ls->size(); i = accepted(i + 1))
        if (keyActivated((*ls)[i]) || !layerHidden(n, i)) return { &n, i };
    return { &n, first };
}

// a free-text input with "live": its text committed at each change (a filter, a search), not only at Enter
void Core::liveCommit()
{
    if (!edit_.active || !edit_.free) return;
    const Node* n = find(edit_.path);
    if (!n) return;
    const json& l = (*n->def)["layers"][edit_.layer];
    if (!flag(l["input"], "live")) return;
    const std::string r = inputCommit(*n, edit_.layer, edit_.text);
    const json j = json::parse(r.empty() ? "null" : r, nullptr, false);
    if (j.is_object()) applyResult(*n, j);
}

bool Core::character(wchar_t ch, double nowMs)
{
    now_ = nowMs;
    if (!edit_.active) {
        utf8input::reset(this);
        return false;
    }
    if (edit_.free) {   // (free text: typed at the caret, over the selection)
        const auto encoded = utf8input::character(ch, this, edit_.path, edit_.since, edit_.caret, edit_.anchor);
        if (encoded.empty()) return true;
        edit_.since = now_;
        insertFree(encoded);
        return true;
    }
    if (ch >= L'0' && ch <= L'9') {
        typeDigit((char)ch);
        return true;
    }
    if (ch < 32) return true;   // (control characters: the keys did them)
    if (ch < 128 && edit_.mask.find((char)ch) != std::string::npos) {   // (a literal typed: the caret just past it)
        const size_t p = edit_.mask.find((char)ch, (size_t)std::max(0, edit_.caret - 1));
        if (p != std::string::npos) edit_.caret = edit_.anchor = (int)p + 1;
    }
    return true;
}

// (a wheel over an edited text area that keeps its own scroll - it names no state member for it: scrolled by lines,
// within its text at the next frame. False: none here)
bool Core::wheelEdit(float x, float y, float notches)
{
    Wrapped* w = editWrap();
    if (!w || !w->scrollKey.empty() || !w->box.contains(x, y)) return false;
    w->scroll -= notches * kWheelLines * w->pitch;
    return true;
}

bool Core::wheel(float x, float y, float notches, double nowMs)
{
    now_ = nowMs;
    menu_.close();   // (the text under the context menu may move: it closes)
    if (wheelEdit(x, y, notches)) return true;
    const Node* n = at(x, y);
    if (!n) return false;
    // (turned down, it goes across to the right; a part that declines it leaves the wheel what it was)
    if (shiftTurnsWheelAcross(n) && wheelToHandler(n, x, y, -notches, "wheelAcross").value_or(false)) return true;
    if (const auto handled = wheelToHandler(n, x, y, notches)) return *handled;
    return wheelToScroll(n, notches);
}

// (Shift alone turns the wheel across, for a mouse with no horizontal wheel - where the nearest part that takes a wheel
// of any kind takes one across. Any other keeps Shift for itself: a knob's fine steps)
bool Core::shiftTurnsWheelAcross(const Node* n) const
{
    if (!shiftHeld || ctrlHeld || altHeld) return false;
    for (const Node* p = n; p; p = enclosing(*p)) {
        if (p->def->contains("wheelScroll")) return false;
        if (script_->has(p->scriptKey, "wheelAcross")) return true;
        if (script_->has(p->scriptKey, "wheel")) return false;
    }
    return false;
}

const Core::Node* Core::enclosing(const Node& n) const
{
    if (n.path.empty()) return nullptr;
    const Node* parent = find(parentOf(n.path));
    return parent ? parent : &root_;
}

// (a horizontal wheel or swipe: the same walk up from the part under it, to the nearest with a `wheelAcross` handler of its own; a part
// with none leaves it unused - nothing scrolls across by it)
bool Core::wheelAcross(float x, float y, float notches, double nowMs)
{
    now_ = nowMs;
    menu_.close();   // (as the wheel's: the text under the context menu may move)
    const Node* n = at(x, y);
    return n && wheelToHandler(n, x, y, notches, "wheelAcross").value_or(false);
}

// (the wheel to the nearest with a wheel of its own, short of one that scrolls by "wheelScroll"; none: nullopt)
std::optional<bool> Core::wheelToHandler(const Node* n, float x, float y, float notches, const char* handler)
{
    for (const Node* p = n; p; p = enclosing(*p)) {
        if (p->def->contains("wheelScroll")) break;
        if (script_->has(p->scriptKey, handler)) {
            json u = ui(*p);
            if (!u.contains("px")) {
                u["px"] = u["x"] = (x - p->r.x) / p->z;
                u["py"] = u["y"] = (y - p->r.y) / p->z;
            }
            return call(*p, handler, json::array({ viewOf(*p), notches, u }));
        }
    }
    return std::nullopt;
}

// (no wheel of its own: the nearest one that scrolls - "wheelScroll": { "y": "scrollY" } - by its content past its size)
bool Core::wheelToScroll(const Node* n, float notches)
{
    for (const Node* p = n; p; p = enclosing(*p)) {
        const json ws = p->def->value("wheelScroll", json());
        if (!ws.is_object()) continue;
        if (scrollOn(*p, ws, ws.contains("y"), -notches * ws.value("step", 48.0))) return true;   // (else at its boundary: an enclosing one's)
    }
    return false;
}

bool Core::scrollOn(const Node& p, const json& ws, bool vertical, double by)
{
    const std::string key = ws.value(vertical ? "y" : "x", std::string());
    if (key.empty()) return false;
    const double cur = viewOf(p).value(key, 0.0);
    const double room = vertical ? p.contentH - p.r.h / p.z : p.contentW - p.r.w / p.z;
    const double to = std::clamp(cur + by, 0.0, std::max(0.0, room));
    if (to == cur) return false;
    write(p, { { key, to } });
    return true;
}

// (an edit whose part has left the tree - a find bar closed by a key it passed - is over: there is nothing to commit to,
// and the keys are the parts' again)
void Core::dropGoneEdit()
{
    if (!edit_.active || focusThere(edit_.path)) return;
    utf8input::reset(this);
    edit_ = Edit{};
}

// (what the frame's multi-line inputs write to their state, and the places they were given: both drawn by the next frame)
void Core::takeViewWrites()
{
    for (auto& [path, patch] : std::exchange(viewWrites_, {}))
        if (const Node* n = path.empty() ? &root_ : find(path)) {
            write(*n, patch);
            animating_ = true;
        }
    for (const GoTo& g : std::exchange(goTos_, {})) {
        goTo(g);
        animating_ = true;
    }
}

Frame Core::evaluate()
{
    OOIDGET_UI_TRACE("core.evaluate");
    animating_ = false;   // (set again by any motion still on its way: the app draws another frame)
    light_ = 270;   // (lit from the top, unless the widget says otherwise)
    overlays_.clear();
    highlightedBefore_ = std::exchange(highlighted_, {});   // (drawn with part of the selection: drawn again, with what it has of it now)
    settleSelection();
    frameHash_ = hashJson(styles, hashMix(kHashSeed, (uint64_t)clearText | (uint64_t)joinContours << 1 | (uint64_t)retainLayers << 2));
    // (what every node's evaluation reads of the frame, the same for all: a node's last evaluation reused only under the same.
    // None while a part glides, a layer is viewed alone, nothing is retained or a state is forced - evaluated as they come)
    evalFrame_ = 0;
    if (retain && onlyLayer < 0 && glideFrom_.empty() && (force.is_null() || force.empty())) {
        uint64_t k = hashMix(frameHash_, defHash_);
        k = hashMix(k, envHash_);
        k = hashMix(k, tokensHash_);
        k = hashMix(k, evalEpoch_);
        k = hashMix(k, (uint64_t)compiled | (uint64_t)reducedMotion << 1 | (uint64_t)slotFallbacks << 2);
        k = hashMix(k, svgHasText_.size());   // (a computed fragment's text gone live: every instance of its component planned again)
        for (const float v : { pixelScale_, root_.r.x, root_.r.y, root_.r.w, root_.r.h, root_.z }) k = hashMix(k, hashFloat(v));
        for (const void* p : { (const void*)extensions, (const void*)extension, (const void*)measure, (const void*)outlines.get() }) k = hashMix(k, reinterpret_cast<uintptr_t>(p));
        evalFrame_ = k ? k : 1;
    }
    Frame f;
    evalNode(root_, f.roots);
    if (!glideFrom_.empty()) animating_ = true;
    for (size_t k = 0; k < overlays_.size(); ++k) {
        Node& o = const_cast<Node&>(*overlays_[k]);
        o.overlay = false;
        evalNode(o, f.roots);
        o.overlay = true;
    }   // (over everything, in order)
    if (menu_.isOpen()) f.roots.push_back(menuNode());   // (the context menu over the text: over them all)
    dropGoneEdit();
    takeViewWrites();
    pruneWrapped();
    relistSelectables();   // (its paragraphs pruned: no listing left pointing at one)
    f.animating = animating_;
    return f;
}

Frame Core::frame(const json& widget, Rect area, const Resolve& resolve, float zoom, float pixelScale, double nowMs)
{
    if (extensions != declared_) {   // (the runtime's extensions: their functions callable from expressions, each by its extension's name)
        declared_ = extensions;
        script_->extensionCall = [this](const std::string& name, const std::string& args) -> std::optional<std::string> {
            if (!extensions) return std::nullopt;
            const json a = json::parse(args, nullptr, false);
            const auto r = extensions->function(name, a.is_discarded() ? json::array() : a);
            return r ? std::optional<std::string>(r->dump()) : std::nullopt;
        };
        if (extensions) script_->declareExtensions(extensions->names());
    }
    layoutAt(widget, area, resolve, zoom, pixelScale, nowMs);
    return evaluate();
}

bool Core::menuChosen(const std::string& path, const json& id, double nowMs)
{
    now_ = nowMs;
    const Node* n = find(path);
    if (!n) return false;
    return call(*n, "menu", json::array({ viewOf(*n), id, ui(*n) }));
}

bool Core::callMethod(const std::string& modules, const std::string& source, const std::string& handler, const json& args, double nowMs)
{
    now_ = nowMs;
    if (source.empty()) return call(root_, handler.c_str(), json::array({ viewOf(root_), args }));
    const std::string src = "(() => { " + modules + "\nreturn { f: (" + source + ") } })()", key = "method" + std::to_string(hashText(src));
    if (!usesEnv_ && readsEnv(src)) {
        usesEnv_ = true;
        pushEnv();
    }
    if (!script_->loaded(key) && !script_->load(key, src)) {
        error = script_->lastError;
        return false;
    }
    const std::string r = script_->call(key, "f", json::array({ viewOf(root_), args }).dump());
    if (r.empty()) {
        if (!script_->lastError.empty()) error = script_->lastError;
        return !script_->overBudget() && script_->lastError.empty();
    }
    return applyResult(root_, json::parse(r, nullptr, false)), true;
}

std::string Core::runPainterScript(const std::string& key, const std::string& source, const std::string& args, const std::string& slot)
{
    std::string& good = goodPaints_[slot];   // (past the budget, or failing: the last calls that worked, drawn again)
    if (!script_->loaded(key) && !script_->load(key, source)) {
        error = script_->lastError;
        return good;
    }
    std::string r = script_->call(key, "paint", args);
    if (r.empty() && !script_->lastError.empty()) {
        error = script_->lastError;
        return good;
    }
    return good = std::move(r);
}

const Core::EdgeCode& Core::edgeCodeOf(const json& edge)
{
    static const EdgeCode none;
    if (!edge.is_string()) return none;
    const std::string& src = edge.get_ref<const std::string&>();
    const auto it = edgeCode_.find(src);
    if (it != edgeCode_.end()) return it->second;
    EdgeCode code;
    const json reads = json::parse(edgeReadsOf(src));
    if (reads.is_array())
        if (auto program = wexpr::compileProgram(src, { "t", "a", "x", "y" })) {
            code.program = std::move(program);
            code.reads = reads.get<std::vector<std::string>>();
        }
    return edgeCode_.emplace(src, std::move(code)).first->second;
}

// (whether a source names one of letters - s, m: the state, the motions - as a name of its own: not a member, not in a longer name)
static bool namesScope(const std::string& src, std::string_view letters)
{
    const auto id = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || ch == '$'; };
    for (size_t k = 0; k < src.size(); ++k)
        if (letters.find(src[k]) != std::string_view::npos && (k == 0 || (!id(src[k - 1]) && src[k - 1] != '.')) && (k + 1 >= src.size() || !id(src[k + 1]))) return true;
    return false;
}

// (a path's contours, each drawn as a shape of its own, joined into one where the renderer draws several contours as one
// path and nothing here needs each alone - flat fills, centred strokes, no edge, no operations: the same geometry in one
// element, as the web reference writes it. False: one contour, drawn as any shape)
bool Core::evalContours(const std::string& scriptKey, const std::string& path, float z, size_t index, const json& l, Rect box, const json& s, const ShapeOp& shell, const DrawOp& head, DrawOps& out)
{
    const std::string d = l.value("d", std::string());
    std::vector<size_t> at;
    for (size_t i = 0; i < d.size(); ++i)
        if (d[i] == 'M' || d[i] == 'm') at.push_back(i);
    if (at.size() <= 1) return false;
    const bool join = contoursJoin(l);
    const size_t first = out.size();
    for (size_t k = 0; k < at.size(); ++k) {
        json L = l;
        L["d"] = d.substr(at[k], (k + 1 < at.size() ? at[k + 1] : d.size()) - at[k]);
        evalShape(scriptKey, path, z, index, L, box, s, shell, head, out);
    }
    if (join && out.size() > first + 1) mergeContours(out, first);
    return true;
}

// (a path's contours drawn as one: where the renderer joins them and nothing here needs each alone)
bool Core::contoursJoin(const json& l) const
{
    if (!joinContours || l.contains("edge") || !l.value("ops", json::array()).empty()) return false;
    const json effects = l.value("effects", json::array());
    return std::all_of(effects.begin(), effects.end(), [](const json& e) {
        const std::string ty = e.value("type", std::string());
        return (ty == "fill" || (ty == "stroke" && e.value("position", std::string("inside")) == "center")) && !e.contains("linear") && !e.contains("radial") && !e.contains("conic") &&
               !e.contains("field") && !e.contains("inset");
    });
}

// (the shapes from first on as one, when all of them are shapes, all closed or all open: their outlines one after another)
void Core::mergeContours(DrawOps& out, size_t first)
{
    for (size_t k = first; k < out.size(); ++k)
        if (!std::holds_alternative<ShapeOp>(out[k].as)) return;
    const bool closed = std::get<ShapeOp>(out[first].as).closed;
    for (size_t k = first + 1; k < out.size(); ++k)
        if (std::get<ShapeOp>(out[k].as).closed != closed) return;
    auto& one = std::get<ShapeOp>(out[first].as);
    for (size_t k = first + 1; k < out.size(); ++k) {
        const auto& more = std::get<ShapeOp>(out[k].as).outline;
        one.contours.push_back((uint32_t)one.outline.size());
        one.outline.insert(one.outline.end(), more.begin(), more.end());
    }
    out.erase(out.begin() + (std::ptrdiff_t)first + 1, out.end());
}

// a shape layer: its outline (the primitive, its edge formula applied) and its effects, resolved
// (a layer's member that is a string, read where it is - no JSON made to compare it with, no copy a frame; "" when it is
// none)
static std::string_view stringAt(const json& l, const char* key)
{
    const auto at = l.find(key);
    return at != l.end() && at->is_string() ? std::string_view(at->get_ref<const std::string&>()) : std::string_view();
}

// (a layer's opacity as drawn, its opacityExpr's written in: 0 to 1, layers.md's clamp; 1 when it gives none)
static float layerOpacity(const json& l)
{
    const auto o = l.find("opacity");
    return o != l.end() && o->is_number() ? std::clamp(o->get<float>(), 0.f, 1.f) : 1.f;
}

void Core::evalShape(const std::string& scriptKey, const std::string& path, float z, size_t index, const json& l, Rect box, const json& s, const ShapeOp& shell, DrawOp head, DrawOps& out)
{
    // (path data of several contours - M ... M ...: each drawn as a shape of its own)
    if (l.value("shape", std::string()) == "path" && evalContours(scriptKey, path, z, index, l, box, s, shell, head, out)) return;
    const float w = box.w / z, h = box.h / z;   // (its size: the box it is drawn in - a computed one's too, not the layer's own)
    Pts P = primitive(l, w, h);
    for (const auto& op : l.value("ops", json::array())) P = applyOp(P, op);   // (its vector operations, in order)
    if (l.contains("edge") && P.size() >= 6) applyEdge(P, scriptKey, path, index, l, s);
    for (size_t i = 0; i < P.size(); i += 2) {
        P[i] = box.x + P[i] * z;
        P[i + 1] = box.y + P[i + 1] * z;
    }   // (to the screen)
    const bool closed = l.value("shape", std::string()) != "path" || pathClosed(l.value("d", std::string()));
    if (P.size() < (l.value("shape", std::string()) == "path" ? 4u : 6u)) return;   // (no outline - an empty path, an expression that failed: nothing to draw, nothing to blur)
    for (float v : P)
        if (!std::isfinite(v)) return;
    ShapeOp op = shell;
    op.closed = closed;
    op.box = box;
    op.outline = std::move(P);
    op.zoom = z;
    op.index = index;
    op.opacity = layerOpacity(l);
    resolveEffects(op, l, scriptKey, s);
    head.as = std::move(op);
    out.push_back(std::move(head));
}

// (the edge: each point moved out along its normal by the formula - evenly round it. Memoised as signals are: the result
// kept with the outline it moved and the values the formula read - reused, no script called, while they are the same)
void Core::applyEdge(Pts& P, const std::string& scriptKey, const std::string& path, size_t index, const json& l, const json& s)
{
    P = resample(P, std::clamp(l.value("edgeSamples", 256), 16, 4096));
    uint64_t inHash = kHashSeed;
    for (const float v : P) inHash = hashMix(inHash, (uint64_t)std::llround(v * 64));
    auto& memo = edgeMemo_[path + "|" + std::to_string(index)];
    if (memo.inHash == inHash && edgeReadsSame(memo.deps, s)) {
        P = memo.out;
        return;
    }
    const Pts nm = normals(P);
    const size_t m = P.size() / 2;
    std::vector<double> rows;
    rows.reserve(m * 4);
    // (a: t's turn, from the top clockwise - as the web passes it; an angle from the right, as atan2 has it, turned a
    // circle's lobes a quarter turn from where the formula puts them)
    for (size_t i = 0; i < m; ++i) rows.insert(rows.end(), { (double)((float)i / m), 6.283185307179586 * i / m, (double)P[2 * i], (double)P[2 * i + 1] });
    std::vector<double> d;
    json depsNow;
    const bool ran = runEdge(scriptKey, index, l["edge"], rows, s, d, depsNow);
    if (ran && d.size() == m) {
        for (size_t i = 0; i < m; ++i) {
            const float k = (float)d[i];
            P[2 * i] += nm[2 * i] * k;
            P[2 * i + 1] += nm[2 * i + 1] * k;
        }
        memo.inHash = inHash;
        memo.deps = std::move(depsNow);
        memo.out = P;
    } else if (!ran && !script_->lastError.empty()) {
        error = script_->lastError;
        if (memo.out.size() == P.size()) P = memo.out;
    }   // (the last good outline)
}

// (the values an edge formula read - "s.key" of the state, "m.key" of the motions - as they are now)
bool Core::edgeReadsSame(const json& deps, const json& s) const
{
    if (!deps.is_object()) return false;
    for (const auto& [k, v] : deps.items()) {
        const json& src = k[0] == 's' ? s : motion_;
        const std::string key = k.substr(2);
        if (!src.contains(key) ? !v.is_null() : src[key] != v) return false;
    }
    return true;
}

// (an edge formula's distance at each row - t, a, x, y - and what it read (deps): a formula the compiler knows, with no
// script, no crossing; else the script's. False: it did not run)
bool Core::runEdge(const std::string& scriptKey, size_t index, const json& edge, const std::vector<double>& rows, const json& s, std::vector<double>& d, json& deps)
{
    const size_t m = rows.size() / 4;
    const EdgeCode& code = edgeCodeOf(edge);
    if (compiled && code.program) {
        std::vector<wexpr::Val> frame((size_t)code.program->slots);
        const wexpr::Scope sc{ &s, nullptr, &motion_, &frame };
        d.resize(m);
        for (size_t i = 0; i < m; ++i) {
            for (size_t k = 0; k < 4; ++k) frame[k] = wexpr::Val::num(rows[i * 4 + k]);
            const double v = code.program->fn(sc).toNumber();
            d[i] = std::isfinite(v) ? v : 0;
        }
        deps = json::object();
        for (const auto& k : code.reads) {
            const json& src = k[0] == 's' ? s : motion_;
            const auto it = src.find(k.substr(2));
            deps[k] = it != src.end() ? *it : json();
        }
        return true;
    }
    const double t0 = clockMs();
    std::string read;
    const bool ran = script_->callEdges(scriptKey, (int)index, rows, json::array({ s, motion_ }).dump(), d, read);
    jsMs += (float)(clockMs() - t0);
    jsCalls["__edges"]++;
    if (ran) deps = json::parse(read.empty() ? "{}" : read, nullptr, false);
    return ran;
}

// (a colour written "$name" is the state's - a param: resolved through the effect, its stops and colors too)
static void resolveStateRefs(json& j, const json& s)
{
    if (j.is_string()) {
        const std::string v = j.get<std::string>();
        if (v.size() > 1 && v[0] == '$' && s.contains(v.substr(1))) j = s[v.substr(1)];
    } else if (j.is_array() || j.is_object())
        for (auto& x : j) resolveStateRefs(x, s);
}

// (a shape's effects as drawn: only flat colours filling it - most shapes - as they are; else each resolved - its "$name"s
// the state's, lit by the component's light, a gradient by a function sampled, a bevel its shadows)
void Core::resolveEffects(ShapeOp& op, const json& l, const std::string& scriptKey, const json& s)
{
    static const json none = json::array();
    const json& effs = l.contains("effects") ? l["effects"] : none;
    if (flatFills(effs)) {
        op.effects = effs;
        return;
    }
    op.effects = json::array();
    for (const auto& e0 : effs) {
        json e = e0;
        resolveStateRefs(e, s);
        litByLight(e);
        for (const char* g : { "conic", "radial", "linear" })
            if (e.contains(g) && e[g].contains("fn")) sampleGradient(e[g], g, scriptKey, s);
        if (e.value("type", std::string()) == "bevel") ooidget_ui::bevel::expand(e, op.effects);   // (its two shadows, or four: drawn as shadows are)
        else op.effects.push_back(std::move(e));
    }
}

// (lit by the component's light: a shadow's "distance" falls away from it; a gradient "relative" turns with it - as drawn
// for light from the top, 270)
void Core::litByLight(json& e) const
{
    const float L = light_ * std::numbers::pi_v<float> / 180;
    if (e.contains("distance")) {
        const float d = e["distance"].get<float>();
        e["x"] = -std::cos(L) * d;
        e["y"] = -std::sin(L) * d;
    }
    if (e.contains("linear") && flag(e["linear"], "relative")) e["linear"]["angle"] = e["linear"].value("angle", 180.f) + light_ - 270;
    if (e.contains("conic") && flag(e["conic"], "relative")) e["conic"]["from"] = e["conic"].value("from", 0.f) + light_ - 270;
    if (e.contains("radial") && flag(e["radial"], "relative")) {   // (its centre moved toward the light by its offset)
        auto& g = e["radial"];
        const float off = g.value("offset", 0.f);
        g["cx"] = g.value("cx", .5f) + std::cos(L) * off;
        g["cy"] = g.value("cy", .5f) + std::sin(L) * off;
    }
}

// (a function's samples, 0..1 each, as stops mixing its two colours - [hex, alpha?] each - evenly over one period)
static json mixedStops(const json& samples, const json& colors)
{
    const auto part = [](const json& c, int i) { return c.is_array() ? (i == 0 ? c[0] : c.size() > 1 ? c[1] : json(1)) : (i == 0 ? c : json(1)); };
    const uint32_t c0 = colourOf(part(colors[0], 0), 0), c1 = colourOf(part(colors[1], 0), 0xffffff);
    const float a0 = part(colors[0], 1).get<float>() * alphaOf(part(colors[0], 0)), a1 = part(colors[1], 1).get<float>() * alphaOf(part(colors[1], 0));
    json stops = json::array();
    char hex[8];
    for (size_t i = 0; samples.is_array() && i < samples.size(); ++i) {
        const float w2 = samples[i].get<float>();
        auto mix = [&](int sh) { return (uint32_t)std::lround(((c0 >> sh) & 255) * (1 - w2) + ((c1 >> sh) & 255) * w2) << sh; };
        std::snprintf(hex, sizeof hex, "#%06x", (unsigned)(mix(16) | mix(8) | mix(0)));
        stops.push_back({ (float)i / std::max<size_t>(1, samples.size() - 1), hex, a0 * (1 - w2) + a1 * w2 });
    }
    return stops;
}

// (a gradient by a function: "fn" of u - round a conic, out along a radial, along a linear - 0..1 mixing its two "colors";
// sampled into stops, one period, so it is drawn - and exported - as any gradient. fn sees u, and s - the state, its params:
// its samples kept by the function, their number and the state - only as far as it names s - not asked of the script at
// every draw of a layer that turns)
void Core::sampleGradient(json& g, const char* kind, const std::string& scriptKey, const json& s)
{
    const json cs = g.value("colors", json::array({ "#000000", "#ffffff" }));
    const int reps = std::max(1, g.value("repeat", 1));   // (fn one period of it, repeated: SVG spreadMethod="repeat")
    const int ns = g.value("samples", reps > 1 ? 16 : std::string(kind) == "conic" ? 72 : 256);
    const std::string fnText = g["fn"].is_string() ? g["fn"].get<std::string>() : g["fn"].dump();
    const bool readsState = namesScope(fnText, "s") || !g["fn"].is_string();
    uint64_t sampleKey = hashMix(hashText(scriptKey), hashText(fnText));
    sampleKey = hashMix(sampleKey, (uint64_t)ns);
    if (readsState) sampleKey = hashJson(s, sampleKey);
    auto memo = sampleMemo_.find(sampleKey);
    if (memo == sampleMemo_.end()) {
        const std::string r = js(scriptKey, "__sample", json::array({ ns, s }).dump(), { "u, s", fnText });
        if (sampleMemo_.size() > 4096) sampleMemo_.clear();
        memo = sampleMemo_.emplace(sampleKey, json::parse(r.empty() ? "[]" : r, nullptr, false)).first;
    }
    g["stops"] = mixedStops(memo->second, cs);
}

// whether something in a node blends with what the node drew under it: a blended op of its own, a blended child, or a
// pass-through child (or use) with blending in it - what makes an isolated node a group of its own
static bool kidsBlend(const DrawNode& d);
static bool blendsWithin(const DrawNode& d)
{
    const auto inSegments = [](const DrawSegments& ss) {
        for (const auto& s : ss)
            if (s.ops)
                for (const auto& o : *s.ops) {
                    if (o.blend && !ooidget_ui::blackMultiplySourceOver(o)) return true;
                    if (const auto* g = std::get_if<GroupOp>(&o.as); g && g->node && (g->node->blend || (!g->node->isolated && blendsWithin(*g->node)))) return true;
                }
        return false;
    };
    if ((d.body && inSegments(*d.body)) || inSegments(d.text)) return true;
    return !d.kidsGroup && kidsBlend(d);   // (clipped children with blending in them: a group of their own, which holds it)
}
// whether a node's children blend with what is under them: a blended child, or a pass-through one with blending in it
static bool kidsBlend(const DrawNode& d)
{
    for (const auto& k : d.kids)
        if (k.blend || (!k.isolated && blendsWithin(k))) return true;
    return false;
}

void Core::evalNode(const Node& n, std::vector<DrawNode>& out)
{
    try {
        evalNodeBody(n, out);
    } catch (const std::exception& e) {   // (the innermost component's name and place added, once: the error says where)
        const std::string what = e.what();
        if (what.find(" [in component ") != std::string::npos) throw;
        const std::string use = n.entry && n.entry->is_object() ? n.entry->value("use", std::string()) : std::string();
        throw std::runtime_error(what + " [in component '" + use + "' at '" + n.path + "']");
    }
}

// A node as evalNodeBody evaluates it: its box on the device's pixels and its size in its own units, its view and motions,
// its layers and what each reads, its light, the view its plan made or holds, and whether anything in it is on its way
struct Core::NodeEval {
    Core& core;
    const Node& n;
    const json& def;
    const Rect drawn;
    const float w, h;   // (its size as laid out - a grown component's)
    const json& nv;
    const std::shared_ptr<const json> nvShared;
    const float lightIn;
    const size_t drawnFrom;
    const json& layers;
    const detail::DefExprs* dx = nullptr;
    const std::vector<LayerReads>* kinds = nullptr;
    json view = json::object();
    json m;   // (its motions; m.light, the light its expressions see)
    float nodeLight = 0;
    int layerPart = 0;   // (its text in ClearType: never in a picture - drawn live onto what is under it; 0 plans all its layers, 1 all but that text, 2 that text alone)
    bool readsPlace = true;   // (as its view was made: Retained::readsPlace)
    bool haveView = false, madeView = false;   // (its view: made in its plan, or last frame's when nothing it reads changed)
    const json* heldView = nullptr;
    bool settled = true;   // (nothing on its way: no body or text planned, no motion moving, no script asked again next frame)
    bool hasText = false, textOnTop = true;   // (its text live: over its picture when all of it is above the rest - most labels; else the node by its runs)
    size_t svgTexts = 0;

    static const json& layersOf(const json& def)
    {
        static const json noLayers = json::array();
        const auto it = def.find("layers");
        return it != def.end() ? *it : noLayers;
    }
    NodeEval(Core& c, const Node& node, Rect onPixels)
        : core(c), n(node), def(*node.def), drawn(onPixels), w(onPixels.w / node.z), h(onPixels.h / node.z), nv(node.viewP ? *node.viewP : c.state),
          nvShared(node.viewP ? node.viewP : std::shared_ptr<const json>(std::shared_ptr<const json>(), &c.state)), lightIn(c.light_), drawnFrom(c.drawn_.size()), layers(layersOf(*node.def))
    {}
    const LayerReads& reads(size_t k) const { return (*kinds)[k]; }
    bool textOnly(size_t k) const { return core.clearText && reads(k).text; }
    bool svgText(size_t k) const   // (a computed fragment that wrote text: its drawing kept, its text live)
    {
        if (!core.clearText || !reads(k).svgExpr) return false;
        const auto f = core.svgHasText_.find(n.scriptKey + "#" + std::to_string(k));
        return f != core.svgHasText_.end() && f->second;
    }
    bool liveText(size_t k) const { return textOnly(k) || svgText(k); }
    bool inPart(size_t k) const { return layerPart == 0 || (layerPart == 1 ? !textOnly(k) : liveText(k)); }
    // (its text live, and whether all of it is over the rest; its fragments' texts gone live)
    void scanTexts()
    {
        for (size_t k = 0; k < layers.size(); ++k) {
            if (svgText(k)) ++svgTexts;
            if (liveText(k)) hasText = true;
            else if (hasText) textOnTop = false;
        }
    }
    // (blending or faint: isolated regardless, as CSS; the root always - else, its entry's isolate false, passing its children's blending through)
    bool passesThrough(uint8_t blend) const { return n.entry->value("isolate", true) == false && !blend && n.opacity >= 1 && !n.path.empty(); }
    Rect boxOf(const json& b) const { return Rect{ drawn.x + b[0].get<float>() * n.z, drawn.y + b[1].get<float>() * n.z, b[2].get<float>() * n.z, b[3].get<float>() * n.z }; }
    DrawNode drawNode() const
    {
        DrawNode d;
        d.path = n.path;
        d.rect = drawn;
        d.zoom = n.z;
        d.margin = dx->margin;
        d.opacity = n.opacity;
        return d;
    }
};

// What planning a node's layers reads of its view, each time it plans: which show, their texts, its defs and computed
// fragments - their tokens in - and the ui its layers' frames read; the segments it plans into
struct Core::LayerPlan {
    NodeEval& e;
    DrawSegments& segs;
    const json& show;
    const json& text;
    const std::string defs;
    json svgv;
    const json uiN;
};

// (a part of a node's view, read where it is: the paths in it can be long)
static const json& viewPart(const json& view, const char* key)
{
    static const json noPart = json::array();
    const auto it = view.find(key);
    return it != view.end() ? *it : noPart;
}

// (an instance's blend: its entry's - the parent's child entry, or a use layer)
static uint8_t blendOf(const json& entry) { return entry.contains("blend") && entry["blend"].is_string() ? (uint8_t)ooidget_ui::blend::modeOf(entry["blend"].get_ref<const std::string&>()) : 0; }

// (a layer blended with what is under it)
static bool layerBlends(const json& l)
{
    if (ooidget_ui::blackMultiplyLayer(l)) return false;
    return l.contains("blendExpr") || (l.contains("blend") && l["blend"].is_string() && l["blend"] != "normal");
}

// (a layer with a backdrop shows what is painted under it: drawn onto it every frame, never into a picture, as a blended one)
static bool layerBackdrop(const json& l)
{
    const auto e = l.find("effects");
    if (e == l.end() || !e->is_array()) return false;
    return std::any_of(e->begin(), e->end(), [](const json& x) { return x.is_object() && x.value("type", std::string()) == "backdrop"; });
}

void Core::evalNodeBody(const Node& n, std::vector<DrawNode>& out)
{
    OOIDGET_UI_TRACE("core.evalNode");
    diagnostics::CorePhaseScope phaseTrace("core.instance.evaluate", n.path);
    if (n.hidden) return;
    if (n.overlay) {
        overlays_.push_back(&n);
        return;
    }   // (an overlay: drawn after the tree, over it)
    ++nodesEvaluated;
    if (reuseEvaluated(n, out)) return;
    const_cast<Node&>(n).evaluated.built = 0;
    // (drawn on the device's pixels - layout.md: its box's edges rounded to them, so neighbours meet on a whole pixel, no
    // seam between them; the box as laid out stays what layout reports)
    // (half up, not half to even: an edge half a pixel off rounds the same way wherever the widget sits - moved by whole pixels,
    // the same picture; the epsilon keeps float error at an exact half from deciding it)
    const auto px = [s = pixelScale_](float v) { return std::floor(v * s + 0.5f + 1e-4f) / s; };
    NodeEval e(*this, n, { px(n.r.x), px(n.r.y), px(n.r.x + n.r.w) - px(n.r.x), px(n.r.y + n.r.h) - px(n.r.y) });
    evalLight(e);
    evalMotions(e);
    e.dx = &exprsOf(n);
    if (e.layers.empty()) evalGroup(e, out);
    else evalLayered(e, out);
}

// (nothing it reads changed since its last evaluation, which had nothing on its way: that evaluation as it was - its light
// passed on, its layers' places, its draw node - and its children each as they come)
bool Core::reuseEvaluated(const Node& n, std::vector<DrawNode>& out)
{
    const Node::Evaluated& E = n.evaluated;
    if (!evalFrame_ || !n.built || E.built != n.built || E.frame != evalFrame_ || E.lightIn != light_ || E.ui != uiStamp(n, E.uiReads) || drawnLive(n)) return false;
    ++nodesReused;
    light_ = E.lightOut;
    drawn_.insert(drawn_.end(), E.drawn.begin(), E.drawn.end());
    DrawNode d = E.d;
    evalKids(n, d, E.passThrough, true);
    out.push_back(std::move(d));
    return true;
}

// (its evaluation kept for the next frame, when nothing in it was on its way: what it read, its light, its draw node and places)
void Core::keepEvaluated(const NodeEval& e, const DrawNode& d, bool passThrough, uint32_t uiReads)
{
    if (!e.settled || !evalFrame_ || !e.n.built) return;
    Node::Evaluated& E = const_cast<Node&>(e.n).evaluated;
    E.built = e.n.built;
    E.frame = evalFrame_;
    E.uiReads = uiReads;
    E.ui = uiStamp(e.n, uiReads);
    E.lightIn = e.lightIn;
    E.lightOut = light_;
    E.passThrough = passThrough;
    E.d = d;
    E.drawn.assign(drawn_.begin() + (std::ptrdiff_t)e.drawnFrom, drawn_.end());
}

// (its children evaluated - or theirs reused - in it, unless it is shown alone; and whether what they draw blends through it)
void Core::evalKids(const Node& n, DrawNode& d, bool passThrough, bool withKids)
{
    if (withKids) {
        const_cast<Node&>(n).stack = stackOf(n);   // (as drawn: the pointer takes them so till it is built again)
        for (size_t j = 0; j < n.kids.size(); ++j) evalNode(stackedKid(n, n.stack, j), d.kids);
    }
    d.kidsGroup = d.clip && kidsBlend(d);
    d.isolated = !passThrough && blendsWithin(d);
}

// (its children's stack - document.md's zIndex, CSS's z-index among siblings: a stable sort, so equals keep the order they
// are listed in; a value that is no number, 0. Empty - nothing made - while none of them has one: the order listed)
std::vector<uint32_t> Core::stackOf(const Node& n) const
{
    std::vector<uint32_t> stack;
    if (std::none_of(n.kids.begin(), n.kids.end(), [](const Node& k) { return k.def && k.def->contains("zIndex"); })) return stack;
    const auto zOf = [&](const Node& k) {
        if (!k.def || k.hidden) return 0.0;
        const auto z = k.def->find("zIndex");
        const double v = z != k.def->end() ? numberOf(k, *z) : 0;
        return std::isfinite(v) ? v : 0.0;
    };
    std::vector<double> z(n.kids.size());
    stack.resize(n.kids.size());
    for (uint32_t k = 0; k < (uint32_t)n.kids.size(); ++k) {
        z[k] = zOf(n.kids[k]);
        stack[k] = k;
    }
    std::stable_sort(stack.begin(), stack.end(), [&](uint32_t a, uint32_t b) { return z[a] < z[b]; });
    return stack;
}

// (its jth child in a stack's order: the order listed when the stack is empty, or does not fit its children)
const Core::Node& Core::stackedKid(const Node& n, const std::vector<uint32_t>& stack, size_t j) { return stack.size() == n.kids.size() ? n.kids[stack[j]] : n.kids[j]; }

// (where its light comes from - screen degrees, 270 from the top; inner widgets keep their parent's: its script asked again
// only when what it reads changed)
void Core::evalLight(NodeEval& e)
{
    if (e.def.contains("light")) {
        const uint64_t asked = askedKey(e.n, exprsOf(e.n).uiAside);
        AskedOf& memo = lights_[e.n.path];
        if (!memo.key || memo.key != asked) {
            const std::string r = js(e.n.scriptKey, "__light", json::array({ e.nv, ui(e.n) }).dump());
            memo.value = json::parse(r.empty() ? "270" : r, nullptr, false);
            memo.key = script_->lastError.empty() ? asked : 0;
        }
        if (!memo.key) e.settled = false;
        if (memo.value.is_number()) light_ = memo.value.get<float>();
    }
    e.nodeLight = light_;
}

// (its motions stepped: one moving, or its targets not yet known, keeps it unsettled)
void Core::evalMotions(NodeEval& e)
{
    const bool animatingBefore = std::exchange(animating_, false);
    e.m = stepMotions(e.n, e.nv);
    if (animating_) e.settled = false;
    animating_ |= animatingBefore;
    if (e.def.contains("motions") || e.def.contains("motion"))
        if (const auto t = motionTargets_.find(e.n.path); t == motionTargets_.end() || !t->second.key) e.settled = false;
}

// A group still steps its motions and carries clipping/blending, but
// has no layer view, retention key or layer classification to prepare.
void Core::evalGroup(NodeEval& e, std::vector<DrawNode>& out)
{
    DrawNode d = e.drawNode();
    static const auto nothing = std::make_shared<const DrawSegments>();
    d.body = nothing;
    d.clip = flag(e.def, "clip");
    d.blend = blendOf(*e.n.entry);
    const bool pass = e.passesThrough(d.blend);
    keepEvaluated(e, d, pass, e.dx->uiAside);
    evalKids(e.n, d, pass, !(onlyLayer >= 0 && e.n.path.empty() && onlyLayer != 0));
    out.push_back(std::move(d));
}

// A node with layers: what each reads, its retention key - its body and its live text reused while it holds, else planned -
// and how far its effects reach past its box; then its children
void Core::evalLayered(NodeEval& e, std::vector<DrawNode>& out)
{
    const Node& n = e.n;
    e.m["light"] = e.nodeLight;   // (expressions see it as m.light; its shapes' edges see it as motion_, set as they are drawn)
    e.kinds = &layerKindsOf(n, e.layers);
    const uint8_t nodeBlend = blendOf(*n.entry);
    const bool passThrough = e.passesThrough(nodeBlend);
    out.emplace_back();
    const size_t self = out.size() - 1;
    DrawNode d = e.drawNode();
    e.scanTexts();
    // (what it reads, as one key - for a node drawn live too: its view and its body as they were while the key holds, nothing
    // evaluated; its ops are the same, the renderer still draws a live node's every frame - its slots the host's)
    const bool tracked = retain && onlyLayer < 0 && !drawnLive(n);
    const bool keepable = tracked && keepableNode(e, passThrough);
    const uint64_t hk = tracked ? retentionKey(e, keepable) : 0;
    Retained* R = tracked ? &retained_[n.path] : nullptr;
    if (R) holdRetained(e, *R, hk);
    planBody(e, d, R, hk, keepable);
    if (e.dx->dynamicEffectReach && d.body) widenEffectReach(e, d);
    if (R && e.madeView) {
        R->view = e.view;
        R->readsPlace = e.readsPlace;
    }
    d.clip = flag(e.def, "clip");
    d.blend = nodeBlend;
    keepEvaluated(e, d, passThrough, layerUiReads(e) | e.dx->uiAside);
    evalKids(n, d, passThrough, !(onlyLayer >= 0 && n.path.empty() && onlyLayer != (int)e.layers.size()));   // (layer "count": its children alone)
    out[self] = std::move(d);
}

// (what a retained node kept, planned where it was (at), moved to where it is drawn now: a body, a text, their parts' boxes)
void Core::Retained::At::move(const Rect& drawn, std::shared_ptr<const DrawSegments>* body, DrawSegments* text, std::vector<Drawn>* parts)
{
    const float dx = drawn.x - x, dy = drawn.y - y;
    x = drawn.x;
    y = drawn.y;
    if (dx == 0 && dy == 0) return;
    if (body && *body) *body = std::make_shared<const DrawSegments>(movedSegments(**body, dx, dy));
    if (text) *text = movedSegments(*text, dx, dy);
    if (parts)
        for (auto& d : *parts) moveRect(d.r, dx, dy);
}

// (kept: its picture while what its layers read is the same as the frame before - a hash of its state as it sees it, the
// pointer, motion, light, box and zoom; drawn anew while that changes, so a moving part costs no picture a frame. Never with
// its live text under the rest, a pass-through instance's blended layers - they blend with what is under it - or a backdrop)
bool Core::keepableNode(const NodeEval& e, bool passThrough) const
{
    bool layersBlend = false, layersBackdrop = false;
    for (size_t k = 0; k < e.layers.size(); ++k) {
        layersBlend |= layerBlends(e.layers[k]);
        layersBackdrop |= layerBackdrop(e.layers[k]);
    }
    return e.dx->keepable && (!e.hasText || e.textOnTop) && !(passThrough && layersBlend) && !layersBackdrop;
}

// (what a node's layers read of ui: where it is in the root not, when its script's view - all that reads it - did not read
// it the last time it was made: the same for the same state, so made again only once something else it reads changes)
uint32_t Core::layerUiReads(const NodeEval& e) const
{
    if (!e.dx->placeWatched) return e.dx->uiLayers;
    const auto kept = retained_.find(e.n.path);
    return kept == retained_.end() || kept->second.readsPlace ? e.dx->uiLayers : e.dx->uiLayers & ~(uint32_t)detail::UiRootBox;
}

// (its retention key: the keys its layers read - or all of its view, when what it reads is unknown or the host's to read, a
// slot's state - what it is, how the host has the core draw, the ui, motions and forcing it reads, its fragments' live text,
// its box and zoom)
uint64_t Core::retentionKey(const NodeEval& e, bool keepable)
{
    OOIDGET_UI_TRACE("core.evalNode.retentionKey");
    const Node& n = e.n;
    uint64_t hk = hashText(n.scriptKey);
    if (e.dx->readsAll || !n.keyHash || !keepable) hk = hashMix(hk, n.viewHash);
    else
        for (const auto& k : e.dx->reads) {   // (only the keys its layers read: a change elsewhere leaves its picture as it is)
            const auto it = n.keyHash->find(k);
            hk = hashMix(hk, hashText(k));
            hk = hashMix(hk, it != n.keyHash->end() ? it->second : 0);
        }
    if (envHash_) hk = hashMix(hk, envHash_);
    if (std::any_of(e.layers.begin(), e.layers.end(), decoratedLayer)) hk = hashMix(hk, boxes_.version());   // (the host's drawings it may show)
    hk = hashMix(hk, n.defKey);   // (what it is - its own definition, not the whole widget's: another definition at the same path never takes this picture, a change elsewhere in the widget leaves it)
    hk = hashMix(hk, tokensHash_);   // (and the tokens it may be drawn with: a theme swapped, made again)
    hk = hashMix(hk, frameHash_);   // (how the host has the core draw: styles, text, contours)
    hk = hashMix(hk, uiHash(n, layerUiReads(e)));
    hk = hashJson(e.m, hk);
    hk = hashJson(force, hk);
    hk = hashMix(hk, e.svgTexts);   // (a fragment's text gone live: made again)
    // (of its place, its fraction of a device pixel alone: moved whole pixels - scrolled - it is the same, its view held,
    // its body and its picture moved with it - Retained::At - nothing evaluated or drawn again; a view that reads where
    // it is reads ui.rootBox, which uiHash holds)
    for (const float v : { devicePhase(e.drawn.x, pixelScale_), devicePhase(e.drawn.y, pixelScale_), e.drawn.w, e.drawn.h, n.z }) hk = hashMix(hk, hashFloat(v));
    return hk;
}

// (how long its key has held; unchanged: last frame's view - nothing evaluated)
void Core::holdRetained(NodeEval& e, Retained& R, uint64_t hk)
{
    if (R.hash == hk) ++R.stable;
    else {
        R.hash = hk;
        R.stable = 0;
    }
    if (R.stable >= 1 && R.view.is_object()) e.heldView = &R.view;
}

// (a layer's "when" as JS reads it: truthy - null, false, 0 and "" hide it)
static bool shownValue(const json& v) { return !(v.is_null() || (v.is_boolean() && !v.get<bool>()) || (v.is_number() && v.get<double>() == 0) || (v.is_string() && v.get<std::string>().empty())); }

// (a layer its view hides: it draws nothing, whatever it is)
static bool hiddenInView(const json& view, size_t layer)
{
    const json& show = viewPart(view, "show");
    return layer < show.size() && !shownValue(show[layer]);
}

// (its motions as last stepped, as a frame's expressions read them)
json Core::motionsOf(const Node& n) const
{
    json m = json::object();
    if (const auto stepped = tweens_.find(n.path); stepped != tweens_.end())
        for (const auto& [name, tween] : stepped->second) m[name] = tween.shown;
    return m;
}

json Core::layerNow(const Node& n, size_t i) const
{
    if (!script_->has(n.scriptKey, "__layer")) return json::object();
    const json& s = n.path.empty() ? state : n.view();
    const std::string r = script_->call(n.scriptKey, "__layer", json::array({ i, s, ui(n), motionsOf(n) }).dump());
    const json now = json::parse(r, nullptr, false);
    return now.is_object() ? now : json::object();
}

bool Core::layerHidden(const Node& n, size_t i) const { return (*n.def)["layers"][i].contains("when") && !layerNow(n, i).value("show", true); }

// (its body: a keepable node's picture while its key holds, its live text over it; a live one reused only when planning it
// again makes the same - no layer the host draws into a run's picture, which a changing run makes again every frame)
void Core::planBody(NodeEval& e, DrawNode& d, Retained* R, uint64_t hk, bool keepable)
{
    if (!keepable) {
        bool same = R && R->stable >= 1;
        for (size_t k = 0; k < e.layers.size() && same; ++k) same = e.reads(k).kind != 0 || e.reads(k).slot || e.liveText(k) || hiddenInView(R->view, k);
        keepBody(e, d, R, hk, same);
        return;
    }
    d.keepable = true;
    d.keep = R->stable >= 1;
    d.hash = hk;
    e.layerPart = e.hasText ? 1 : 0;
    keepBody(e, d, R, hk, d.keep);
    if (e.hasText) planLiveText(e, d, *R, hk);
}

// (its body as it was, while the key holds; else planned and kept for the next frame)
void Core::keepBody(NodeEval& e, DrawNode& d, Retained* R, uint64_t hk, bool reuse)
{
    if (reuse && R->pictureHash == hk && R->body) {
        R->bodyAt.move(e.drawn, &R->body, nullptr, nullptr);   // (scrolled: the same body, moved)
        R->drawnAt.move(e.drawn, nullptr, nullptr, &R->drawn);
        d.body = R->body;
        drawn_.insert(drawn_.end(), R->drawn.begin(), R->drawn.end());
        return;
    }
    const size_t d0 = drawn_.size();
    e.settled = false;
    auto body = std::make_shared<DrawSegments>();
    planLayers(e, *body);
    d.body = body;
    ++nodesPlanned;
    if (!R) return;
    R->drawn.assign(drawn_.begin() + (long long)d0, drawn_.end());
    R->drawnAt = { e.drawn.x, e.drawn.y };
    if (reuse) {
        R->pictureHash = hk;
        R->body = std::move(body);
        R->bodyAt = { e.drawn.x, e.drawn.y };
    }
}

// (its text over its picture, live - as it was, while the key holds)
void Core::planLiveText(NodeEval& e, DrawNode& d, Retained& R, uint64_t hk)
{
    e.layerPart = 2;
    if (d.keep && R.textHash == hk) {
        R.textAt.move(e.drawn, nullptr, &R.text, &R.textDrawn);   // (scrolled: the same text, moved)
        d.text = R.text;
        drawn_.insert(drawn_.end(), R.textDrawn.begin(), R.textDrawn.end());
    } else {
        const size_t d0 = drawn_.size();
        planLayers(e, d.text);
        e.settled = false;
        if (d.keep) {
            R.textHash = hk;
            R.text = d.text;
            R.textAt = { e.drawn.x, e.drawn.y };
            R.textDrawn.assign(drawn_.begin() + (long long)d0, drawn_.end());
        }
    }
    e.layerPart = 0;
}

// (its margin grown to all its shapes' effects reach past its box: blur, spread, offset, a stroke's width)
void Core::widenEffectReach(const NodeEval& e, DrawNode& d)
{
    OOIDGET_UI_TRACE("core.evalNode.effectReach");
    const Rect& drawn = e.drawn;
    const float zoom = std::max(1e-6f, e.n.z);
    for (const auto& segment : *d.body)
        if (segment.ops)
            for (const auto& op : *segment.ops)
                if (const auto* shape = std::get_if<ShapeOp>(&op.as)) {
                    const float past = std::max({ 0.f, (drawn.x - shape->box.x) / zoom, (drawn.y - shape->box.y) / zoom, (shape->box.x + shape->box.w - drawn.x - drawn.w) / zoom,
                                                  (shape->box.y + shape->box.h - drawn.y - drawn.h) / zoom });
                    for (const auto& effect : shape->effects) {
                        const auto amount = [&](const char* key) {
                            const auto value = effect.find(key);
                            return value != effect.end() && value->is_number() ? value->get<float>() : 0.f;
                        };
                        d.margin = std::max(d.margin, 4 + past + amount("blur") * 1.5f + std::abs(amount("spread")) + std::abs(amount("x")) + std::abs(amount("y")) + std::abs(amount("distance")) +
                                                          amount("width"));
                    }
                }
}

// (a layer whose drawing reads all of the state: a gradient's function of s or m - one of u alone reads nothing of it -, a
// turn or a frame computed - expressions over the whole state - or its edge, a formula of the state and the motion)
static bool readsWholeState(const json& layer)
{
    for (const auto& ef : layer.value("effects", json::array()))
        for (const char* g : { "conic", "radial", "linear" })
            if (ef.contains(g) && ef[g].contains("fn") && (!ef[g]["fn"].is_string() || namesScope(ef[g]["fn"].get<std::string>(), "sm"))) return true;
    if (layer.contains("rotate") && layer["rotate"].is_string()) return true;
    if (layer.contains("edge")) return true;
    if (const auto f = layer.find("frame"); f != layer.end())
        for (const auto& [fk, fv] : f->items())
            if (fv.is_string()) return true;
    return false;
}

// What a layer reads besides its view: kept never (0) - the host's, an image, an input, another component; else by its view (1), the
// "$key"s of the state it names, the light (relative, distance), or all of it (2)
Core::LayerReads Core::layerReadsOf(const json& layer)
{
    const std::string d = layer.dump();
    LayerReads r;
    r.slot = layer.contains("slot");
    r.text = layer.contains("text");
    r.svgExpr = layer.contains("svgExpr");
    r.textColourRef = (r.text || layer.contains("runs") || layer.contains("input")) && d.find("\"$") != std::string::npos;   // (a text colour "$key", maybe: resolved as drawn)
    for (const char* never : { "\"input\"", "\"paint\"", "\"primitive\"", "\"slot\"", "\"use\"", "\"image\"" })
        if (d.find(never) != std::string::npos) r.kind = 0;
    if (!r.kind) return r;
    if (readsWholeState(layer)) r.kind = 2;
    r.light = d.find("\"relative\"") != std::string::npos || d.find("\"distance\"") != std::string::npos;
    for (size_t at = d.find("\"$"); at != std::string::npos; at = d.find("\"$", at + 2)) {   // ("$key": a state value named)
        const size_t e = d.find('"', at + 2);
        if (e == std::string::npos) break;
        const std::string key = d.substr(at + 2, e - at - 2);
        if (!key.empty() && std::find(r.keys.begin(), r.keys.end(), key) == r.keys.end()) r.keys.push_back(key);
    }
    return r;
}

// (what each of a definition's layers reads, made once a definition: by its Node::defKey)
const std::vector<Core::LayerReads>& Core::layerKindsOf(const Node& n, const json& layers)
{
    if (const auto kit = layerKinds_.find(n.defKey); kit != layerKinds_.end()) return kit->second;
    std::vector<LayerReads> k;
    k.reserve(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) k.push_back(layerReadsOf(layers[i]));
    return layerKinds_.emplace(n.defKey, std::move(k)).first->second;
}

// A node's layers planned into segments: each drawn directly - all of them, when layers are not retained, or its live text
// alone - or by runs (planRuns)
void Core::planLayers(NodeEval& e, DrawSegments& segs)
{
    OOIDGET_UI_TRACE("core.evalNode.plan");
    ensureView(e);
    std::string defs = svgSubset(tokenMarkup(e.def.value("defs", std::string()), tokensFor(e.n)));
    json svgv = viewPart(e.view, "svg");
    for (auto& f : svgv)   // (references in what it drew, its defs other layers see too; then held to the subset)
        if (f.is_string()) f = svgSubset(tokenMarkup(f.get_ref<const std::string&>(), tokensFor(e.n)));
    LayerPlan p{ e, segs, viewPart(e.view, "show"), viewPart(e.view, "text"), std::move(defs), std::move(svgv), { { "w", e.w }, { "h", e.h } } };
    if (!retainLayers || !retain || onlyLayer >= 0) {
        for (size_t i = 0; i < e.layers.size(); ++i)
            if (e.inPart(i)) directSegment(p, i, false);
        return;
    }
    if (e.layerPart == 2) {
        for (size_t i = 0; i < e.layers.size(); ++i)
            if (e.liveText(i)) directSegment(p, i, true);
        return;
    }
    planRuns(p);
}

// (its view: last frame's, held while nothing it reads changed; else made - natively, its expressions compiled once: no
// script call, no JSON text - or by its script)
void Core::ensureView(NodeEval& e)
{
    if (!e.haveView && e.heldView) {
        OOIDGET_UI_TRACE("core.evalNode.heldView");
        e.view = *e.heldView;
        e.haveView = true;
    }
    if (e.haveView) return;
    e.haveView = e.madeView = true;
    const double tv = clockMs();
    if (e.dx->ok && compiled) {
        OOIDGET_UI_TRACE("core.evalNode.nativeView");
        e.view = nativeView(*e.dx, e.nv, ui(e.n), e.m);
        ++nativeViews;
    } else scriptView(e);
    parts_.view += clockMs() - tv;
}

// (its view by its script - failing, past the budget too: the view it last made)
void Core::scriptView(NodeEval& e)
{
    const Node& n = e.n;
    ooidget_ui::trace::Scope scriptTrace("core.evalNode.scriptView", &n.path);
    json viewUi;
    {
        OOIDGET_UI_TRACE("core.evalNode.scriptView.prepareValues");
        viewUi = ui(n);
    }
    std::string r;
    {
        OOIDGET_UI_TRACE("core.evalNode.scriptView.invoke");
        if (!script_->hasOwnDataFunction(n.scriptKey, "__view")) {
            r = js(n.scriptKey, "__view", json::array({ e.nv, viewUi, e.m }).dump());
        } else if (script_->has(n.scriptKey, "__view")) {
            const double t0 = clockMs();
            size_t transportedTextBytes = 0;
            r = script_->callValues(n.scriptKey, "__view", { &e.nv, &viewUi, &e.m }, &transportedTextBytes);
            jsMs += (float)(clockMs() - t0);
            ++jsCalls["__view"];
            jsBytes += transportedTextBytes + r.size();
        } else {
            (void)json::array({ e.nv, viewUi, e.m }).dump();
        }
    }
    if (r.empty() && !script_->lastError.empty()) {
        error = script_->lastError;
        const auto good = goodViews_.find(n.path);
        e.view = good != goodViews_.end() ? good->second : json::object();
    } else {
        e.view = json::parse(r.empty() ? "{}" : r, nullptr, false);
        if (const auto place = e.view.find("place"); place != e.view.end()) {
            e.readsPlace = *place != json(false);
            e.view.erase(place);
        }
        goodViews_[n.path] = e.view;
    }
    ++scriptViews;
}

// (a layer drawn on its own, a segment of its own)
void Core::directSegment(LayerPlan& p, size_t i, bool countLive)
{
    auto ops = std::make_shared<DrawOps>();
    evalLayer(p, i, *ops);
    DrawSegment seg;
    seg.countLive = countLive;
    seg.first = i;
    seg.count = 1;
    seg.ops = std::move(ops);
    p.segs.push_back(std::move(seg));
}

// (layer by layer: a run of layers unchanged since the frame before kept as one picture, the ones that change drawn anew -
// a knob turned redraws its arc and its pointer, not its bezel, its shadows and its scale. Live text, a slot - the host's
// to draw every frame it is shown (host.md), straight onto the frame, never into a picture, where its drawing would be the
// frame's it was made in -, a blended layer and one showing its backdrop each drawn onto what is under it, never into a run)
void Core::planRuns(LayerPlan& p)
{
    NodeEval& e = p.e;
    LayerRuns& LS = layerRuns_[e.n.path];
    if (LS.hash.size() != e.layers.size()) {
        LS.hash.assign(e.layers.size(), 0);
        LS.same.assign(e.layers.size(), 0);
        LS.runs.clear();
    }
    layerKeys(e, LS);
    // (each run a picture, as the whole node's was: the unchanged ones reused, the changing ones made again in place -
    // so its parts, its text among them, look the same moving and still)
    ++liveTick_;
    for (size_t i = 0; i < e.layers.size();) {
        if (e.liveText(i)) {   // (in the picture: a fragment's drawing, not its text)
            if (e.layerPart == 0 || (e.layerPart == 1 && !e.textOnly(i))) directSegment(p, i, true);
            ++i;
        } else if (e.reads(i).slot) {
            directSegment(p, i, true);
            ++i;
        } else if (layerBlends(e.layers[i]) || layerBackdrop(e.layers[i])) {
            if (e.layerPart != 2) directSegment(p, i, true);
            ++i;
        } else i = keptRun(p, LS, i);
    }
}

// (a shown layer's key, from h: its computed values - va, the view's by kind -, what it reads of the state, where it is)
template <class Eval> static uint64_t shownLayerKey(const Eval& e, size_t i, const json* const (&va)[7], uint64_t h)
{
    for (const json* a : va)
        if (a && i < a->size()) h = hashJson((*a)[i], h);
    const auto& rd = e.reads(i);
    if (rd.kind == 2) {
        h = hashMix(h, e.n.viewHash);
        h = hashJson(e.m, h);
    } else {
        for (const auto& key : rd.keys) {
            const auto it = e.nv.find(key);
            h = it != e.nv.end() ? hashJson(*it, h) : hashMix(h, 7);
        }
        if (rd.light) h = hashMix(h, hashFloat(e.nodeLight));
    }
    for (const float v : { e.drawn.x, e.drawn.y, e.drawn.w, e.drawn.h, e.n.z }) h = hashMix(h, hashFloat(v));
    return h;
}

// (each layer's inputs: its definition, its computed values, where it is - its state when it reads it - and for how many
// frames they have been the same. A hidden one draws nothing: its key its definition's, whatever it reads)
void Core::layerKeys(const NodeEval& e, LayerRuns& LS)
{
    const json* va[7] = {};
    {
        int k = 0;
        for (const char* key : { "show", "text", "path", "box", "opacity", "svg", "props" }) {
            const auto it = e.view.find(key);
            va[k++] = it != e.view.end() && it->is_array() ? &*it : nullptr;
        }
    }
    OOIDGET_UI_TRACE("core.evalNode.layerKeys");
    const Node& n = e.n;
    for (size_t i = 0; i < e.layers.size(); ++i) {
        uint64_t h2 = hashMix(n.defKey, tokensHash_);   // (its own definition and script, the tokens: a change elsewhere in the widget leaves its layers)
        h2 = hashMix(h2, reinterpret_cast<uintptr_t>(n.def));
        h2 = hashMix(h2, i);   // (its definition too: drawn components with no script of their own share a key, another one in a use layer's place is not the last one's picture)
        if (!va[0] || i >= va[0]->size() || shownValue((*va[0])[i])) h2 = shownLayerKey(e, i, va, h2);
        if (selectableLayer(e.layers[i])) h2 = hashMix(h2, selectionKey(n.path, i));   // (its highlight: drawn again as it changes)
        if (LS.hash[i] == h2) ++LS.same[i];
        else {
            LS.hash[i] = h2;
            LS.same[i] = 0;
        }
    }
}

// (a run from i: the layers after it, kept or changing as it is, up to one drawn live; its picture reused while its layers'
// keys are the same, a changing run's made again. Where the next run starts. A layer never kept - an input, the host's, a
// component - kept while it is hidden: it draws nothing)
size_t Core::keptRun(LayerPlan& p, LayerRuns& LS, size_t i)
{
    const NodeEval& e = p.e;
    const auto kept = [&](size_t k) { return (e.reads(k).kind != 0 || !layerShown(p, k)) && LS.same[k] >= 1; };
    const bool still = kept(i);
    size_t j = i;
    uint64_t rh = kHashSeed;
    while (j < e.layers.size() && !e.liveText(j) && !e.reads(j).slot && !layerBlends(e.layers[j]) && !layerBackdrop(e.layers[j]) && kept(j) == still) {
        rh = hashMix(rh, LS.hash[j]);
        ++j;
    }
    rh = hashMix(rh, j);
    if (!still) rh = hashMix(rh, liveTick_);   // (a changing run: its picture made again)
    auto& run = LS.runs[i];
    if (run.hash != rh || !run.ops) {
        const size_t d0 = drawn_.size();
        auto ops = std::make_shared<DrawOps>();
        for (size_t k = i; k < j; ++k) evalLayer(p, k, *ops);
        run.hash = rh;
        run.ops = std::move(ops);
        run.drawn.assign(drawn_.begin() + (long long)d0, drawn_.end());
    } else drawn_.insert(drawn_.end(), run.drawn.begin(), run.drawn.end());
    DrawSegment seg;
    seg.keep = true;
    seg.countLive = true;
    seg.hash = rh;
    seg.first = i;
    seg.count = j - i;
    seg.ops = run.ops;
    p.segs.push_back(std::move(seg));
    return j;
}

// (what composites each op a layer gives as the layer, its computed properties in it, says: its blend mode - a blendExpr's
// too - on every op, an image's, a host's and a group's as a shape's; its opacity on a group, which draws its component as
// one picture; its strokes on the device's pixels when it snaps them, a turned shape's left as they are)
static void compositeAsLayer(const json& l, DrawOps& ops, size_t from)
{
    if (!l.is_object()) return;
    const uint8_t blend = blendOf(l);
    const bool hairline = stringAt(l, "snap") == "hairline";
    for (size_t k = from; k < ops.size(); ++k) {
        if (blend) ops[k].blend = blend;
        if (auto* g = std::get_if<GroupOp>(&ops[k].as); g && g->node) g->node->opacity *= layerOpacity(l);
        if (!hairline) continue;
        if (auto* s = std::get_if<ShapeOp>(&ops[k].as)) s->hairline = s->turn == 0;
        else if (auto* v = std::get_if<SvgOp>(&ops[k].as)) v->hairline = true;
    }
}

// (a layer shown: its ops, as the layer resolves - unless something is written into it, the layer itself - composited as it says)
void Core::evalLayer(LayerPlan& p, size_t i, DrawOps& ops)
{
    OOIDGET_UI_TRACE("core.evalNode.layerOps");
    if (!layerShown(p, i)) return;
    const json lres = resolvedLayer(p, i);
    const json& l = lres.is_null() ? p.e.layers[i] : lres;
    const size_t from = ops.size();
    evalLayerOps(p, i, l, ops);
    compositeAsLayer(l, ops, from);
}

// (a layer shown: the authoring tool's one layer, when it shows one; its "when" as JS reads it - truthy: null, 0, "" hide)
bool Core::layerShown(const LayerPlan& p, size_t i) const
{
    if (onlyLayer >= 0 && p.e.n.path.empty() && (int)i != onlyLayer) return false;
    return i >= p.show.size() || shownValue(p.show[i]);
}

// A layer's ops: the layer as resolved, by its kind - placed by the host or by another drawing (placedLayer), else drawn here
void Core::evalLayerOps(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    NodeEval& e = p.e;
    DrawOp head;
    head.layerIndex = i;
    head.rect = e.drawn;
    const std::string antialias = l.value("textAntialias", std::string("auto"));
    if (antialias != "auto" && antialias != "grayscale" && antialias != "cleartype") throw std::runtime_error("textAntialias must be auto, grayscale or cleartype");
    head.clearText = clearText && antialias != "grayscale" && (e.layers[i].contains("text") || e.layers[i].contains("svgExpr"));
    if (placedLayer(p, i, l, head, ops)) return;
    if (l.contains("shape") || l.contains("pathExpr")) evalShapeLayer(p, i, l, head, ops);
    else if (l.contains("svg")) evalSvgLayer(p, i, l, head, ops);
    else if (l.contains("runs")) evalRunsLayer(p, i, l, head, ops);
    else if (l.contains("text")) evalTextLayer(p, i, l, head, ops);
}

// (a layer the host or another drawing places in its box: an extension's kind, a computed fragment, a painter's, the host's
// primitive, an image, a slot, another component. False: none of those)
bool Core::placedLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    if (l.contains("kind") && l["kind"].is_string()) evalKindLayer(p, i, l, ops);
    else if (l.contains("svgExpr")) evalSvgExprLayer(p, i, l, head, ops);
    else if (l.contains("paint") && l["paint"].is_string()) evalPaintLayer(p, i, l, ops);
    else if (l.contains("primitive")) evalPrimitiveLayer(p, i, l, ops);
    else if (l.contains("image")) evalImageLayer(p, i, l, head, ops);
    else if (l.contains("slot")) evalSlotLayer(p, i, l, ops);
    else if (l.contains("use")) evalUseLayer(p, i, l, ops);
    else return false;
    return true;
}

// (a text's colours written "$key" are the view's member key, as an effect's are: its colour, its runs', its input's)
static void stateColour(json& c, const json& nv)
{
    if (!c.is_string()) return;
    const auto& t = c.get_ref<const std::string&>();
    if (t.size() < 2 || t[0] != '$') return;
    if (const auto v = nv.find(t.substr(1)); v != nv.end()) c = *v;
}

static void textColours(json& l, const json& nv)
{
    if (l.contains("color")) stateColour(l["color"], nv);
    if (l.contains("runs") && l["runs"].is_array())
        for (auto& r : l["runs"])
            if (r.is_object() && r.contains("color")) stateColour(r["color"], nv);
    if (l.contains("input") && l["input"].is_object())
        for (const char* k : { "caret", "placeholder", "selectionText", "selection" })
            if (l["input"].contains(k)) stateColour(l["input"][k], nv);
}

// (a layer's computed properties written in: each [JSON pointer, value]; one that does not fit it left out)
static void writeProps(json& l, const json& props)
{
    for (const auto& kv : props)
        if (kv.is_array() && kv.size() == 2 && kv[0].is_string()) {
            try {
                l[json::json_pointer(kv[0].get<std::string>())] = kv[1];
            } catch (...) {}
        }
}

// (its look: the style's radius and effects, then its own)
static void applyStyle(json& l, const json& style)
{
    json eff = style.value("effects", json::array());
    for (const auto& e : l.value("effects", json::array())) eff.push_back(e);
    if (!l.contains("shape")) l["shape"] = "rect";
    if (!l.contains("radius")) l["radius"] = style.value("radius", json(0));   // (a number, or each corner's)
    l["effects"] = eff;
}

// (a layer as drawn: its text colours' "$key"s the view's, its computed properties written in, its style's look, its box
// anchored - from the node's edges, as it grows. Null: the layer itself, nothing written into it)
json Core::resolvedLayer(const LayerPlan& p, size_t i)
{
    const NodeEval& e = p.e;
    const json& layer = e.layers[i];
    const json& pv = viewPart(e.view, "props");
    const bool itsProps = i < pv.size() && pv[i].is_array(), itsStyle = layer.contains("style") && styles.contains(layer["style"].get<std::string>());
    const json& opacities = viewPart(e.view, "opacity");
    const bool itsOpacity = layer.contains("opacityExpr") && i < opacities.size() && opacities[i].is_number();   // (any layer's: a text's, a use's)
    json lres;
    if (itsProps || itsStyle || itsOpacity || layer.contains("frame")) lres = layer;
    if (e.reads(i).textColourRef) {
        if (lres.is_null()) lres = layer;
        textColours(lres, e.nv);
    }
    if (itsOpacity) lres["opacity"] = opacities[i];
    if (itsProps) writeProps(lres, pv[i]);
    if (itsStyle) applyStyle(lres, styles[lres["style"].get<std::string>()]);
    if (layer.contains("frame")) {
        const auto fb = frameBox(lres["frame"], e.w, e.h, [&](const json& v) { return num(v, e.nv, p.uiN, 0, &e.m); });
        lres["box"] = json::array({ fb[0], fb[1], fb[2], fb[3] });
    }
    return lres;
}

// (the host's to draw in its box: a painter, a primitive, a slot, a component it knows - with the state it reads)
void Core::hostOp(const NodeEval& e, size_t i, const json& l, DrawOps& ops, const char* kind, std::string name, const Rect& at, std::string source)
{
    DrawOp o;
    o.layerIndex = i;
    o.rect = at;
    o.layer = l;
    o.as = HostOp{ kind, std::move(name), std::move(source), e.nvShared, e.n.z };
    ops.push_back(std::move(o));
}

// (another drawing in a layer's box - an extension kind's, a component's: drawn as a node of its own, one group op)
void Core::evalInner(const json& def, std::string path, Rect r, float z, uint64_t viewHash, std::shared_ptr<const json> view, size_t i, const std::string& name, DrawOps& ops)
{
    Node inner;
    inner.def = &def;
    inner.path = std::move(path);
    inner.z = z;
    inner.r = r;
    inner.scriptKey = ensureScript(def);
    inner.defKey = defKeyOf(def, inner.scriptKey);
    inner.viewHash = viewHash;
    inner.viewP = std::move(view);
    std::vector<DrawNode> one;
    evalNode(inner, one);
    if (one.empty()) return;
    DrawOp o;
    o.layerIndex = i;
    o.rect = inner.r;
    o.as = GroupOp{ name, std::make_shared<DrawNode>(std::move(one.front())) };
    ops.push_back(std::move(o));
}

// (an extension's layer kind's drawing, as the spec's layers - else its fallback, filling its box - or none)
std::optional<json> Core::kindDrawing(const json& l, float bw, float bh, const json& nv)
{
    std::optional<json> drawn = extensions && bw > 0 && bh > 0 ? extensions->layer(l["kind"].get<std::string>(), l, bw, bh, nv) : std::nullopt;
    if (drawn && drawn->is_array()) return drawn;
    if (!l.contains("fallback") || !l["fallback"].is_object()) return std::nullopt;
    json f = l["fallback"];
    if (!f.contains("box") && !f.contains("frame")) f["box"] = json::array({ 0, 0, bw, bh });
    return json::array({ std::move(f) });
}

// (a layer's box: computed - a thumb, a meter - when it has a boxExpr; else its own, else the node's)
static json givenBox(const json& view, size_t i, const json& l)
{
    const json& boxes = viewPart(view, "box");
    if (l.contains("boxExpr") && i < boxes.size()) {
        const json& b = boxes[i];
        if (isBox(b)) return b;
    }
    return l.value("box", json());
}

static json layerBox(const json& view, size_t i, const json& l, float w, float h)
{
    json b = givenBox(view, i, l);
    if (b.is_null()) b = json::array({ 0, 0, w, h });
    return b;
}

// (an extension's layer kind: its drawing - else its fallback - drawn as a node in its box)
void Core::evalKindLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const json box = layerBox(e.view, i, l, e.w, e.h);
    const Rect at = e.boxOf(box);
    const bool sized = box.is_array() && box.size() == 4;
    const float bw = sized ? box[2].get<float>() : e.w, bh = sized ? box[3].get<float>() : e.h;
    std::optional<json> drawing = kindDrawing(l, bw, bh, e.nv);
    if (drawing && bw > 0 && bh > 0) {
        auto& def = kindDefs_[e.n.path + "#" + std::to_string(i)];
        json wd = { { "size", json::array({ bw, bh }) }, { "layers", std::move(*drawing) } };
        if (!def || *def != wd) def = std::make_shared<const json>(std::move(wd));
        evalInner(*def, e.n.path + "#" + std::to_string(i), at, at.w / bw, hashJson(*def), std::make_shared<const json>(json::object()), i, l["kind"].get<std::string>(), ops);
    }
    drawn_.push_back({ e.n.path, (int)i, at, "kind " + l["kind"].get<std::string>() });
}

// (layers.md's SVG: a fragment's origin the corner of its box - the widget's when it has none - moved there in the node's
// document, as the web moves a computed one)
static std::string inLayerBox(const json& b, std::string frag)
{
    if (!b.is_array() || b.size() != 4 || !b[0].is_number() || !b[1].is_number()) return frag;
    char g[96];
    std::snprintf(g, sizeof g, "<g transform=\"translate(%g %g)\">", b[0].get<double>(), b[1].get<double>());
    return g + frag + "</g>";
}

// (an SVG document's head, the widget's size)
static void svgHeadOf(char (&head)[200], float w, float h)
{ std::snprintf(head, sizeof head, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%g\" height=\"%g\" viewBox=\"0 0 %g %g\">", w, h, w, h); }

// (a fragment turned by its layer's rotate, degrees clockwise about its box's centre - the widget's box when it has none -
// as a given fragment and a computed one both are)
static std::string turnedFragment(std::string fragment, double turn, const json& given, float w, float h)
{
    if (turn == 0 || !std::isfinite(turn)) return fragment;
    const auto middle = [&](size_t axis, float whole) { return given.is_null() ? whole / 2.0 : given[axis].get<double>() + given[axis + 2].get<double>() / 2; };
    char transform[240];
    std::snprintf(transform, sizeof transform, "<g transform=\"rotate(%.12g %.12g %.12g)\">", turn, middle(0, w), middle(1, h));
    return std::string(transform) + fragment + "</g>";
}

// (the widget's defs, which every SVG layer of it sees - layers.md's SVG -, as an SVG document holds them)
static std::string widgetDefs(const std::string& defs) { return defs.empty() ? std::string() : "<defs>" + defs + "</defs>"; }

// (a fragment computed - a ruler, a grid, a scale: in its box's coordinates, turned as its layer says, its <use>s expanded
// first - Direct2D has none, Skia's drops a use's opacity - its texts taken out, drawn by the canvas where the turn puts
// them; the widget's defs with it, as a given fragment's, and the other computed layers' defs: one document on the web)
void Core::evalSvgExprLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    const NodeEval& e = p.e;
    if (i >= p.svgv.size() || !p.svgv[i].is_string() || p.svgv[i].get<std::string>().empty()) return;
    std::string frag;
    {
        OOIDGET_UI_TRACE("core.svg.expandUses");
        const double turn = l.contains("rotate") ? num(l["rotate"], e.nv, p.uiN, 0, &e.m) : 0;
        const json b = givenBox(e.view, i, l);
        frag = turnedFragment(inLayerBox(b, expandUses(p.svgv[i].get<std::string>())), turn, b, e.w, e.h);
    }
    const auto texts = [&] {
        OOIDGET_UI_TRACE("core.svg.takeTexts");
        return takeTexts(frag);
    }();
    char svgHead[200];
    svgHeadOf(svgHead, e.w, e.h);
    if (!texts.empty()) svgHasText_[e.n.scriptKey + "#" + std::to_string(i)] = true;   // (its text live from the next frame: the node's picture made again without it)
    SvgOp op;
    op.w = e.w;
    op.h = e.h;
    op.opacity = layerOpacity(l);
    op.zoom = e.n.z;
    op.computed = true;
    if (!frag.empty() && e.layerPart != 2) op.doc = std::string(svgHead) + widgetDefs(p.defs) + otherDefs(p.svgv, i) + frag + "</svg>";
    if (e.layerPart != 1) op.texts = texts;
    head.as = std::move(op);
    ops.push_back(std::move(head));
}

// (a painter's: JS with the Canvas's calls, in the layer's box - Paint.h. Its program in the painters of the widget the layer
// is in, host.md's - a used component's own, not its user's)
void Core::evalPaintLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const Rect at = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    const std::string name = l["paint"].get<std::string>();
    const auto painters = e.def.find("painters");
    if (painters != e.def.end() && painters->is_object())
        if (const auto source = painters->find(name); source != painters->end() && source->is_string()) hostOp(e, i, l, ops, "paint", name, at, source->get<std::string>());
    drawn_.push_back({ e.n.path, (int)i, at, "paint " + name });
}

// (the host's drawing: a front's LCD - the layer and the state it reads)
void Core::evalPrimitiveLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const Rect at = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    if (!extension || !extension->emit(l.value("primitive", std::string()), l, at, e.nv, ops)) hostOp(e, i, l, ops, "primitive", l.value("primitive", std::string()), at);
    drawn_.push_back({ e.n.path, (int)i, at, "primitive " + l.value("primitive", std::string()) });
}

// (a name - a component, an image, a slot - or "$key": the one the view's key names; none when it names no string)
static std::string stateNamed(const json& nv, std::string name)
{
    if (name.empty() || name[0] != '$') return name;
    const json u = nv.value(name.substr(1), json());
    return u.is_string() ? u.get<std::string>() : std::string();
}

// (a box's corners rounded as a rect's are, on screen - the box of at zoom z, its radii in design units; empty when every
// corner is square)
static Pts roundedBox(const Rect& at, float z, const json& radius)
{
    namespace corners = ooidget_ui::corners;
    const auto radii = corners::radiiOf(radius);
    if (std::all_of(radii.begin(), radii.end(), [](float r) { return r <= 0; })) return {};
    Pts p = corners::outline(at.w / z, at.h / z, radii, corners::Kind::Round, 0);
    for (size_t i = 0; i + 1 < p.size(); i += 2) {
        p[i] = at.x + p[i] * z;
        p[i + 1] = at.y + p[i + 1] * z;
    }
    return p;
}

// (an asset's picture in its box: a front's plate, a part's frame - its name, or the state's "$key"; a filmstrip's the frame
// its "frameBy" key's value 0..1 picks, the nearest)
void Core::evalImageLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const Rect at = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    const std::string name = stateNamed(e.nv, l["image"].is_string() ? l["image"].get<std::string>() : std::string());
    const int frames = std::max(1, l.value("frames", 1));
    int frame = 0;
    if (frames > 1 && l.contains("frameBy")) {
        const json fv = e.nv.value(l["frameBy"].get<std::string>(), json());
        if (fv.is_number()) frame = std::clamp((int)std::lround(fv.get<double>() * (frames - 1)), 0, frames - 1);
    }
    head.rect = at;
    const std::string_view fit = stringAt(l, "fit");   // (layers.md's three; any other, the default)
    const json radius = l.value("radius", json(0));
    head.as = ImageOp{ name, frame, frames, layerOpacity(l), std::string(fit == "contain" || fit == "cover" ? fit : "fill"), radius, roundedBox(at, e.n.z, radius) };
    ops.push_back(std::move(head));
    drawn_.push_back({ e.n.path, (int)i, at, "image " + name });
}

// (the host's to draw: an authoring tool's stage, a code pane - its pointer the host's too; its name, or the state's "$key"; its
// corners - its placeholder's, a host's - as a number or each corner's: "$key" the view's, an expression computed)
void Core::evalSlotLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    NodeEval& e = p.e;
    const Rect at = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    const std::string name = stateNamed(e.nv, l["slot"].is_string() ? l["slot"].get<std::string>() : std::string());
    if (name.empty()) return;
    hostOp(e, i, l, ops, "slot", name, at);
    if (const auto rv = l.find("radius"); rv != l.end() && !rv->is_number()) {
        const auto one = [&](const json& v) -> json {
            if (!v.is_string()) return v;
            const auto& t = v.get_ref<const std::string&>();
            if (t.size() > 1 && t[0] == '$') return e.nv.value(t.substr(1), json(0));
            return num(v, e.nv, p.uiN, 0, &e.m);
        };
        json r = one(*rv);
        if (r.is_array())
            for (auto& c : r) c = one(c);
        ops.back().layer["radius"] = std::move(r);
    }
    drawn_.push_back({ e.n.path, (int)i, at, "slot " + name });
}

// (a used component's view: its state, with the layer's props - "$key" its user's view's)
static json usedView(const json& def, const json& l, const json& nv)
{
    json iv = def.value("state", json::object());
    const json lp = l.value("props", json::object());   // (kept: items() of a temporary dangles)
    for (const auto& [k, v] : lp.items()) {
        if (v.is_string() && !v.get<std::string>().empty() && v.get<std::string>()[0] == '$') iv[k] = nv.value(v.get<std::string>().substr(1), json());
        else iv[k] = v;
    }
    return iv;
}

// (another component: a widget's - its layers drawn here, as it starts, fitted whole, centred, its aspect kept, as the web
// runtime fits it in a box of another shape - or the app's own drawing - 2D, 2.5D - in the box; "$key": the component its
// state names - an icon asset)
void Core::evalUseLayer(LayerPlan& p, size_t i, const json& l, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const Rect at = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    const std::string use = stateNamed(e.nv, l["use"].get<std::string>());
    const json* wd = resolveIn_ && !use.empty() ? resolveIn_(use, scopeOf(*e.n.def), l.contains("tokenOverrides") ? &l["tokenOverrides"] : nullptr) : nullptr;
    if (wd) {
        const json sz2 = wd->value("size", json::array({ e.w, e.h }));
        const float sw = sz2[0].get<float>(), sh = sz2[1].get<float>(), zf = std::min(at.w / sw, at.h / sh);
        json iv = usedView(*wd, l, e.nv);
        const uint64_t viewHash = hashJson(iv) ^ std::hash<std::string>{}(use);
        // (another component in the same place, as a tool's icon changes: not the picture kept of the last)
        evalInner(*wd, e.n.path + "#" + std::to_string(i), { at.x + (at.w - sw * zf) / 2, at.y + (at.h - sh * zf) / 2, sw * zf, sh * zf }, zf, viewHash, std::make_shared<const json>(std::move(iv)), i,
                  use, ops);
    } else if (!use.empty()) hostOp(e, i, l, ops, "use", use, at);
    drawn_.push_back({ e.n.path, (int)i, at, "use " + use });
}

// (a shape layer with its outline computed - from the state, the motion: the layer with it written in; null when it is not.
// A computed opacity is in the layer already, as resolvedLayer writes it into every layer)
static json computedShape(const json& view, size_t i, const json& l)
{
    const json& paths = viewPart(view, "path");
    if (!l.contains("pathExpr") || i >= paths.size() || !paths[i].is_string()) return json();
    json L = l;
    L["shape"] = "path";
    L["d"] = paths[i];
    return L;
}

// (a shape: the CSS box model's - radius, gradients, border, shadows; an outline computed is a path. Clipped as CSS clip-path
// inset() has it - only this part of it drawn: its own box (layers.md's clip true), or the box its clip gives - and turned:
// "rotate", degrees - a number or an expression - about its box's centre, as the web turns it)
void Core::evalShapeLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    NodeEval& e = p.e;
    const json b = layerBox(e.view, i, l, e.w, e.h);
    head.rect = e.boxOf(b);
    ShapeOp shell;
    const json cl = l.value("clip", json());
    const bool clipBox = cl.is_array() && cl.size() == 4;
    shell.clipped = clipBox || (!cl.is_array() && flag(l, "clip"));
    if (shell.clipped) shell.clip = clipBox ? e.boxOf(cl) : head.rect;
    motion_ = e.m;
    light_ = e.nodeLight;
    shell.turnRadians = l.contains("rotate") ? (float)num(l["rotate"], e.nv, p.uiN, 0) * std::numbers::pi_v<float> / 180 : 0.f;
    shell.turn = shell.turnRadians * 180 / std::numbers::pi_v<float>;
    const json computed = computedShape(e.view, i, l);
    const json& shape = computed.is_null() ? l : computed;
    head.layer = shape;
    evalShape(e.n.scriptKey, e.n.path, e.n.z, i, shape, head.rect, e.nv, shell, head, ops);
    const json& layer = e.layers[i];
    drawn_.push_back({ e.n.path, (int)i, e.boxOf(b), layer.contains("style") ? "style " + layer["style"].get<std::string>() : "shape " + l.value("shape", std::string()) });
}

// (a drawing: its fragment, in its box, in a document of the widget's size, its defs with it; turned about its box's centre;
// currentColor in it its ink - an icon asset tinted by its user. Its layer: its snap, its blend, read from it)
void Core::evalSvgLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    NodeEval& e = p.e;
    char svgHead[200];
    svgHeadOf(svgHead, e.w, e.h);
    const double turn = l.contains("rotate") ? num(l["rotate"], e.nv, p.uiN, 0, &e.m) : 0;
    const json b = givenBox(e.view, i, l);
    std::string body = widgetDefs(p.defs) + turnedFragment(inLayerBox(b, tokenMarkup(l["svg"].get<std::string>(), tokensFor(e.n))), turn, b, e.w, e.h);
    if (const json ink = e.nv.value("ink", json()); ink.is_string())
        for (size_t k = body.find("currentColor"); k != std::string::npos; k = body.find("currentColor", k)) {
            body.replace(k, 12, ink.get<std::string>());
            k += ink.get<std::string>().size();
        }
    SvgOp op;
    op.doc = std::string(svgHead) + svgSubset(body) + "</svg>";   // (the whole, its ink in: a token or an ink writes markup too)
    op.w = e.w;
    op.h = e.h;
    op.opacity = layerOpacity(l);
    op.zoom = e.n.z;
    head.layer = l;
    head.as = std::move(op);
    ops.push_back(std::move(head));
}

// (computed runs - runsExpr: as many as the expression gives, each its style and its text, a string, as it is; the
// definition's runs, written as expressions, are compiled with the script and so are fixed in number)
static json computedRunTexts(const json& l)
{
    json texts = json::array();
    for (const auto& r : l.value("runs", json::array())) {
        const auto t = r.is_object() ? r.find("text") : r.end();
        texts.push_back(r.is_object() && t != r.end() && t->is_string() ? *t : json(""));
    }
    return texts;
}

// (spans on a line, in its box - or the one its boxExpr computes, as a text's: evalRuns)
void Core::evalRunsLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    const NodeEval& e = p.e;
    head.rect = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    json texts = l.contains("runsExpr") ? computedRunTexts(l) : i < p.text.size() && p.text[i].is_array() ? p.text[i] : json::array();
    std::string drawing;
    head.as = evalRuns(e.n, i, l, head.rect, std::move(texts), drawing);
    head.layer = l;
    ops.push_back(std::move(head));
    pushDrawing(p.e, i, l, std::move(drawing), ops);
}

// (a decorated input's drawing's texts - which the renderers draw themselves, past the drawing's clip - kept only where
// their places are in the input's box: its layer's, in the node's units)
void Core::dropTextsOutside(SvgOp& op, const Node& n, const Rect& box)
{
    const float left = (box.x - n.r.x) / n.z, top = (box.y - n.r.y) / n.z, right = left + box.w / n.z, bottom = top + box.h / n.z;
    std::erase_if(op.texts, [&](const SvgOp::Text& t) { return t.x < left || t.x > right || t.y < top || t.y > bottom; });
}

// (a paragraph's inline boxes: one drawing over its runs, a document of the node's size, its texts taken out for the
// canvas as a computed fragment's are)
void Core::pushDrawing(const NodeEval& e, size_t i, const json& l, std::string drawing, DrawOps& ops)
{
    if (drawing.empty()) return;
    SvgOp op;
    op.w = e.w;
    op.h = e.h;
    op.opacity = layerOpacity(l);
    op.zoom = e.n.z;
    op.texts = takeTexts(drawing);
    char svgHead[200];
    svgHeadOf(svgHead, e.w, e.h);
    op.doc = std::string(svgHead) + drawing + "</svg>";
    DrawOp o;
    o.layerIndex = i;
    o.rect = e.drawn;
    o.layer = l;
    if (wrapsInput(l)) dropTextsOutside(op, e.n, ops.back().rect);
    o.as = std::move(op);
    ops.push_back(std::move(o));
}

// (a text's label in the drawn list: its first characters, as bytes)
static std::string textLabel(const std::wstring& t)
{
    std::string s(t.size(), ' ');
    for (size_t k = 0; k < t.size(); ++k) s[k] = (char)t[k];
    if (s.size() > 18) s = s.substr(0, 18) + "...";
    return s;
}

// (a text's line across its box, layers.md's valign: "top", "middle" or "bottom" - "center" the middle, as runs read it -
// else a single line's in the middle, a wrapped text's lines from the top)
static TextOp::VAlign textVAlign(const json& l)
{
    const std::string_view v = stringAt(l, "valign");
    if (v == "top") return TextOp::VAlign::Top;
    if (v == "bottom") return TextOp::VAlign::Bottom;
    if (v == "middle" || v == "center") return TextOp::VAlign::Middle;
    return flag(l, "wrap") ? TextOp::VAlign::Top : TextOp::VAlign::Middle;
}

// (an input's caret: its own colour, else its text's)
static uint32_t caretInkOf(const json& l) { return colourOf(l.contains("input") ? l["input"].value("caret", l.value("color", json("#151a33"))) : json("#151a33"), 0x151a33); }

// (a text: in its box - or the one its boxExpr computes - aligned)
void Core::evalTextLayer(LayerPlan& p, size_t i, const json& l, DrawOp& head, DrawOps& ops)
{
    const NodeEval& e = p.e;
    const Rect box = e.boxOf(layerBox(e.view, i, l, e.w, e.h));
    if (wrapsInput(l) || paragraphLayer(l)) return evalWrappedText(p, i, l, box, head, ops);
    const bool edited = edit_.active && edit_.path == e.n.path && edit_.layer == i;   // (its text the edit's)
    const std::wstring t = edited ? wide(editRunTexts(1)[0].get<std::string>()) : i < p.text.size() ? wide(p.text[i].get<std::string>()) : std::wstring();
    TextOp op;
    op.box = box;
    op.text = t;
    op.size = l.value("size", 12.f) * e.n.z;
    op.bold = flag(l, "bold");
    op.wrap = flag(l, "wrap");
    op.clip = flag(l, "clip");
    op.ink = colourOf(l.value("color", json()), defaultTextInk);
    const std::string align = l.value("align", std::string("left"));
    op.align = align == "center" ? TextOp::Align::Center : align == "right" ? TextOp::Align::Right : TextOp::Align::Left;
    op.valign = textVAlign(l);
    op.opacity = layerOpacity(l);
    if (edited)
        if (auto marks = textEditMarks(e, l, op)) {   // (under the text: the selection, the caret)
            DrawOp under;
            under.layerIndex = i;
            under.rect = box;
            under.layer = l;
            under.as = std::move(*marks);
            ops.push_back(std::move(under));
        }
    head.rect = box;
    head.layer = l;
    head.as = std::move(op);
    ops.push_back(std::move(head));
    drawn_.push_back({ e.n.path, (int)i, box, "text '" + textLabel(t) + "'" });
}

// (where a text op's whole line starts across its box, as a renderer aligns it (DrawList.h's TextOp): left from the box's
// left, centred, or ending at its right - a line too wide for the box, unless clipped, from its left, as trimmed)
static float textOrigin(const TextOp& t, float width)
{
    const bool fits = width <= t.box.w || t.clip;
    if (t.align == TextOp::Align::Center && width <= t.box.w) return t.box.x + (t.box.w - width) / 2;
    if (t.align == TextOp::Align::Right && fits) return t.box.x + t.box.w - width;
    return t.box.x;
}

// (the top of a text op's single line in its box, its line `height` high, as its valign puts it: a renderer centres it
// unless it is set at the box's top or bottom - and centres one taller than the box)
static float textLineTop(const TextOp& t, float height)
{
    if (height < t.box.h && t.valign == TextOp::VAlign::Top) return t.box.y;
    if (height < t.box.h && t.valign == TextOp::VAlign::Bottom) return t.box.y + t.box.h - height;
    return t.box.y + (t.box.h - height) / 2;
}

// An edited single-line text layer's marks - its selection, else its caret -, as fills under its text op, which stays as
// it is unedited: each character's place the x the renderer lays it out at (TextMeasure::stops: one layout of the whole
// line, asked once a frame) on the line's box. Its places kept for clicks and drags (edit_.glyphs: each character from its
// place to the next's). None for a wrapped one ("wrap": true), fitting or not: a renderer lays a wrapped text out as a
// paragraph, its lines and their alignment its own (native: left, in the regular weight), which the core does not know -
// it is edited with no caret drawn, its caret nowhere for an input method (caretRect)
std::optional<RunsOp> Core::textEditMarks(const NodeEval& e, const json& l, const TextOp& t)
{
    edit_.glyphs.clear();
    edit_.line = t.box;
    edit_.scrollX = 0;
    if (t.wrap) {
        edit_.caretBox.reset();
        edit_.placeX = edit_.placeY = -1;   // (a click's place: none to find)
        return std::nullopt;
    }
    FallbackMeasure fallback;
    TextMeasure& M = measure ? *measure : fallback;
    M.style(&l);
    std::vector<float> at = M.stops(t.text, t.size, t.bold);
    const float height = M.line(t.size, t.bold).height;
    M.style(nullptr);
    at.resize(t.text.size() + 1, at.empty() ? 0.f : at.back());   // (a port's answer of another length: its last x held)
    const float width = at.back();
    const float x0 = textOrigin(t, width), top = textLineTop(t, height);
    for (size_t k = 0; k + 1 < at.size(); ++k) edit_.glyphs.push_back({ x0 + at[k], x0 + at[k + 1] });
    edit_.emptyX = x0;
    if (edit_.placeX >= 0) {   // (a click's place, now its characters are placed)
        edit_.caret = edit_.anchor = placeAt(edit_.placeX);
        edit_.placeX = edit_.placeY = -1;
    }
    // (a place's x, kept in the box: a text running past it - clipped, or trimmed - has its caret at the edge)
    const auto xOf = [&](int byte) {
        const int k = std::clamp(edit_.free ? utf8input::byteToGlyph(edit_.text, byte) : byte, 0, (int)t.text.size());
        return std::clamp(x0 + at[(size_t)k], t.box.x, t.box.x + t.box.w);
    };
    RunsOp marks;
    marks.zoom = e.n.z;
    marks.opacity = t.opacity;
    marks.clip = true;
    marks.clipBox = { t.box.x - e.n.z, t.box.y, t.box.w + 2 * e.n.z, t.box.h };   // (the box and a caret's width each side: a caret at an edge - a right-aligned text's end - shows whole)
    const json& input = l["input"];
    const int a = std::min(edit_.caret, edit_.anchor), b = std::max(edit_.caret, edit_.anchor);
    edit_.caretBox = Rect{ xOf(edit_.caret) - .5f * e.n.z, top, 1.f * e.n.z, height };
    if (a != b)
        marks.fills.push_back(
            { { xOf(a), top, xOf(b) - xOf(a), height }, colourOf(input.value("selection", json(kSelectionColour)), kSelectionRgb), input.value("selectionAlpha", kSelectionAlpha), 0 });
    else if (caretShown()) marks.fills.push_back({ *edit_.caretBox, caretInkOf(l), 1, 0 });
    return marks;
}

// (a text area - a text layer whose input is multi-line - or a paragraph: its text laid out as one run in the layer's
// style, in lines, edited or not, as a layer with runs would be)
void Core::evalWrappedText(LayerPlan& p, size_t i, const json& l, Rect box, DrawOp& head, DrawOps& ops)
{
    json runs = l;
    runs.erase("text");
    runs["runs"] = json::array({ json::object() });
    if (selectableLayer(l) && !runs.contains("align")) runs["align"] = "left";   // (a text's default, which a runs layer's is not)
    if (selectableLayer(l) && !runs.contains("alignBy")) runs["alignBy"] = "advance";   // (a text is placed by its advances, a line of runs by its ink)
    const json texts = json::array({ i < p.text.size() && p.text[i].is_string() ? p.text[i] : json("") });
    head.rect = box;
    std::string drawing;   // (a decorated input's boxes')
    head.as = evalRuns(p.e.n, i, runs, box, texts, drawing);
    head.layer = std::move(runs);
    ops.push_back(std::move(head));
    pushDrawing(p.e, i, l, std::move(drawing), ops);
    drawn_.push_back({ p.e.n.path, (int)i, box, "text '" + textLabel(wide(texts[0].get<std::string>())) + "'" });
}

// An inline box - a paragraph run's (layers.md's "Inline boxes"), or one of the host's drawn in a decorated input -: its
// size in device units (none: width below 0), and what it is drawn as, which outlives the pass
struct Core::InlineBox {
    float width = -1, ascent = 0, descent = 0;
    const json* given = nullptr;
    static InlineBox of(const json& run, float z);
};

namespace {
// evalRuns' runs and glyphs: each run's style as measured, each glyph's ink and its place along the line
struct RunStyle {
    float size;
    bool bold;
    TextMeasure::Line m;
    float spacing, gap;
    bool optical;
};
struct RunGlyph {
    wchar_t ch;
    size_t run;
    TextMeasure::Ink ink;
    float x = 0;
};
constexpr float kBoxBaseline = .3f;   // (a line holds a box this many of its size below its pitch's middle: where its baseline is taken to be)
constexpr double kMostBoxSide = 1e5;   // (design units: a box's width, ascent and descent at most, as a decorated span's sizes)
}

// (a run's "inlineBox" at zoom z; none when it is not one: no object, a side missing, not finite or below 0, or no room)
Core::InlineBox Core::InlineBox::of(const json& run, float z)
{
    const auto it = run.is_object() ? run.find("inlineBox") : run.end();
    if (it == run.end() || !it->is_object()) return {};
    const auto side = [&](const char* k) {
        const auto v = it->find(k);
        const double d = v != it->end() && v->is_number() ? v->get<double>() : -1;
        return std::isfinite(d) && d >= 0 ? (float)std::min(d, kMostBoxSide) : -1.f;
    };
    const float width = side("width"), ascent = side("ascent"), descent = side("descent");
    if (width < 0 || ascent < 0 || descent < 0 || ascent + descent <= 0) return {};
    return { width * z, ascent * z, descent * z, &*it };
}

// evalRuns' shared state: the layer, its op as it is made, its runs and glyphs, where the line sits
struct Core::RunsPass {
    const Node& n;
    const json& l;
    Rect box, in;   // (its box, and inside its padding)
    bool editing;   // (this layer being edited)
    RunsOp op;
    std::vector<RunStyle> runs;
    std::vector<RunGlyph> glyphs;
    float cap = 0;   // (the runs' tallest capitals)
    uint32_t caretInk = 0;
    float shift = 0, base = 0;   // (how far the glyphs move along the line, and its baseline)
    size_t layer = 0;   // (its index in its node's layers)
    // (a paragraph's: each run's inline box; where its lines start, and each line's top from there, and after them their
    // end; and its boxes' drawings, an SVG fragment in the node's design units)
    std::vector<InlineBox> boxes;
    float top = 0;
    std::vector<float> lineTops;
    std::string drawing;
};

// (being edited: the masked text, split into the runs at its literals - "130" / ".000")
json Core::editRunTexts(size_t nr) const
{
    json texts = json::array();
    std::string cur;
    for (size_t k = 0; k < edit_.text.size(); ++k) {
        if (!edit_.free && edit_.mask[k] != '_' && !cur.empty() && texts.size() + 1 < nr) {
            texts.push_back(cur);
            cur.clear();
        }
        cur += edit_.text[k] == ' ' && !edit_.free ? '_' : edit_.text[k];
    }
    texts.push_back(cur);
    return texts;
}

// each glyph placed on its own: by its advance (plus CSS letter-spacing), or - "kern": "optical" - so the gap
// between its ink and the previous glyph's is the font's own gap between two zeros at that size (every gap
// looks the same, whatever the pair); the line's ink, not its advances, centred in the padded box
// (each run's style - the layer's, the run's own over it - and its line's metrics; an optical run's gap)
void Core::runStyles(RunsPass& p)
{
    const json& l = p.l;
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    json base = json::object();   // (the layer's members but its runs, copied once: a run may carry a drawing)
    for (const auto& [key, value] : l.items())
        if (key != "runs") base[key] = value;
    for (size_t k = 0; k < l["runs"].size(); ++k) {
        json st = base;
        for (const auto& [rk, rv] : l["runs"][k].items()) st[rk] = rv;
        RunStyle r{ st.value("size", 12.f) * p.n.z, flag(st, "bold"), {}, st.value("letterSpacing", 0.f) * p.n.z, 0, st.value("kern", std::string()) == "optical" };
        M.style(&st);
        r.m = M.line(r.size, r.bold);
        if (r.optical) {
            const auto z = M.ink(L"0", r.size, r.bold);
            r.gap = z.advance - (z.right - z.left);
        }   // (a zero's two side bearings)
        M.style(nullptr);
        p.cap = std::max(p.cap, r.m.cap);
        p.runs.push_back(r);
        p.op.styles.push_back(std::move(st));
    }
}

void Core::measureRuns(RunsPass& p, const json& texts)
{
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    runStyles(p);
    for (size_t k = 0; k < p.runs.size(); ++k) {
        const RunStyle& r = p.runs[k];
        M.style(&p.op.styles[k]);
        const std::wstring t = k < texts.size() ? wide(texts[k].get<std::string>()) : std::wstring();
        for (wchar_t ch : t) p.glyphs.push_back({ ch, k, typeset::unbrokenHidden(ch) ? TextMeasure::Ink{} : M.ink(std::wstring_view(&ch, 1), r.size, r.bold) });
        M.style(nullptr);
    }
    // (each glyph placed after the last one drawn before it - a soft hyphen, drawn nowhere, at the end of that one's advance,
    // moving nothing: as TextLayout.h places a paragraph's units)
    size_t last = 0;
    for (size_t g = 1; g < p.glyphs.size(); ++g) {
        const RunGlyph& a = p.glyphs[last];
        RunGlyph& q = p.glyphs[g];
        const RunStyle& r = p.runs[q.run];
        if (typeset::unbrokenHidden(q.ch)) {
            q.x = a.x + a.ink.advance;
            continue;
        }
        q.x = r.optical ? a.x + a.ink.right + r.gap - q.ink.left : a.x + a.ink.advance + p.runs[a.run].spacing;
        last = g;
    }
}

// (the caret blinks - on, off, the system's time each - from its last key or click; while it does, frames are wanted)
bool Core::caretShown()
{
    animating_ = true;
    const unsigned b = caretBlinkMs ? caretBlinkMs : blinkDefaultMs;
    if (!b) return true;
    return ((long long)(now_ - edit_.since) / b) % 2 == 0;
}

Rect Core::caretBoxAt(const RunsPass& p, float x, float top, float height) const { return { x - .5f * p.n.z, top, 1.f * p.n.z, height }; }

// (1 wide - the system's caret width -, kept for caretRect while it blinks off too)
void Core::drawCaret(RunsPass& p, float x, float top, float height)
{
    edit_.caretBox = caretBoxAt(p, x, top, height);
    if (caretShown()) p.op.fills.push_back({ *edit_.caretBox, p.caretInk, 1, 0 });
}

// (a line's baseline in its box as aligned: centred, the capitals' middle on the box's)
static float baselineIn(const Rect& in, float cap, const std::string& valign) { return valign == "top" ? in.y + cap : valign == "bottom" ? in.y + in.h : in.y + (in.h + cap) / 2; }

// (an empty field: its caret where its text would start, as aligned)
void Core::emptyFieldCaret(RunsPass& p)
{
    const json& l = p.l;
    const Rect& in = p.in;
    const std::string align = l.value("align", std::string("center")), valign = l.value("valign", std::string("center"));
    const float rawX = align == "left" ? in.x : align == "right" ? in.x + in.w : in.x + in.w / 2;
    const float cx = p.op.clip ? std::clamp(rawX, in.x + 1, std::max(in.x + 1, in.x + in.w - 1)) : rawX;
    edit_.scrollX = 0;
    const float base = baselineIn(in, p.cap, valign);
    edit_.glyphs.clear();
    edit_.line = p.box;
    edit_.caret = edit_.anchor = 0;
    edit_.placeX = -1;
    edit_.emptyX = cx;
    const bool line = l["input"].value("selectionBox", std::string()) == "line" && !p.runs.empty();   // (a text box's: the line's whole height)
    const float ct = line ? base - p.runs.front().m.baseline : base - p.cap * 1.25f, ch = line ? std::ceil(p.runs.front().m.height) : p.cap * 1.5f;
    drawCaret(p, cx, ct, ch);
}

// (how far the glyphs move to sit in the padded box as aligned: their ink - or, "alignBy": "advance" - a text box's - their
// origins and advances, its first glyph's side bearing showing, as a text box draws it; an edited clipped field's text
// too wide for it from its scroll)
// (how far a line moves to sit in the padded box as aligned: its ink, from x0 to x1 - or, by advance, its origins and
// advances, from a0 to a1 -, left, right or centred)
static float alignedShift(const Rect& in, std::string_view align, bool byAdvance, float x0, float x1, float a0, float a1)
{
    const float from = byAdvance ? a0 : x0, width = byAdvance ? a1 - a0 : x1 - x0;
    return (align == "left" ? in.x : align == "right" ? in.x + in.w - width : in.x + (in.w - width) / 2) - from;
}

float Core::lineShift(const RunsPass& p)
{
    const auto& glyphs = p.glyphs;
    const Rect& in = p.in;
    const float x0 = glyphs.front().x + glyphs.front().ink.left, x1 = glyphs.back().x + glyphs.back().ink.right;
    const float a0 = glyphs.front().x, a1 = glyphs.back().x + glyphs.back().ink.advance;
    float shift = alignedShift(in, p.l.value("align", std::string("center")), p.l.value("alignBy", std::string()) == "advance", x0, x1, a0, a1);
    if (p.editing && p.op.clip) {
        const float extent = a1 - a0;
        if (extent > std::max(0.f, in.w - 2)) {
            shift = in.x + 1 - a0;
            edit_.scrollX = std::clamp(edit_.scrollX, 0.f, std::max(0.f, extent - in.w + 2));
            shift -= edit_.scrollX;
        } else edit_.scrollX = 0;
    }
    return shift;
}

// (a clipped field scrolled so its caret shows inside it, each place's glyph with it)
void Core::scrollToCaret(RunsPass& p)
{
    const auto& glyphs = p.glyphs;
    const Rect& in = p.in;
    const int k = std::clamp(edit_.free ? utf8input::byteToGlyph(edit_.text, edit_.caret) : edit_.caret, 0, (int)glyphs.size());
    const float caretX = k == (int)glyphs.size() ? glyphs.back().x + p.shift + glyphs.back().ink.advance : glyphs[(size_t)k].x + p.shift;
    const float left = in.x + 1, right = std::max(left, in.x + in.w - 1);
    const float delta = caretX < left ? caretX - left : caretX > right ? caretX - right : 0;
    const float next = std::max(0.f, edit_.scrollX + delta), moved = next - edit_.scrollX;
    edit_.scrollX = next;
    p.shift -= moved;
    for (auto& g : edit_.glyphs) {
        g.first -= moved;
        g.second -= moved;
    }
}

// (where the caret stands before place k: at the glyphs' advances for a line box, else between their ink - a little out at the ends)
float Core::caretXAt(const RunsPass& p, int k, bool line) const
{
    const auto& G = edit_.glyphs;
    const auto& glyphs = p.glyphs;
    if (edit_.free) k = utf8input::byteToGlyph(edit_.text, k);
    if (line) return k >= (int)glyphs.size() ? glyphs.back().x + p.shift + glyphs.back().ink.advance : glyphs[(size_t)std::max(0, k)].x + p.shift;
    return k <= 0 ? G.front().first - 1 * p.n.z : k >= (int)G.size() ? G.back().second + 1 * p.n.z : (G[k - 1].second + G[k].first) / 2;
}

// (the active place - where the next digit lands: the digit before the caret when there is one - the one delete takes -
// else the place typing fills; free text: none, the caret alone)
int Core::activePlace() const
{
    if (edit_.free) return -1;
    if (edit_.caret > 0 && edit_.mask[edit_.caret - 1] == '_' && edit_.text[edit_.caret - 1] != ' ') return edit_.caret - 1;
    for (int p = edit_.caret; p < (int)edit_.mask.size(); ++p)
        if (edit_.mask[p] == '_') return p;
    return -1;
}

// ("selectionBox": "line" - a text box's: the caret and the selection at the glyphs' advances, the text line's whole
// height; else between their ink, the capitals' height and a little) the selection, or the active place tinted and the caret
void Core::editFills(RunsPass& p)
{
    const json in2 = p.l["input"];
    const bool line = in2.value("selectionBox", std::string()) == "line";
    const float top = line ? p.base - p.runs.front().m.baseline : p.base - p.cap * 1.25f,
                bottom = line ? top + std::ceil(p.runs.front().m.height) : p.base + p.cap * .25f;   // (the line box, as layout rounds it)
    const int a = std::min(edit_.caret, edit_.anchor), b2 = std::max(edit_.caret, edit_.anchor);
    if (a != b2) {
        edit_.caretBox = caretBoxAt(p, caretXAt(p, edit_.caret, line), top, bottom - top);
        p.op.fills.push_back({ { caretXAt(p, a, line), top, caretXAt(p, b2, line) - caretXAt(p, a, line), bottom - top },
                               colourOf(in2.value("selection", json(kSelectionColour)), kSelectionRgb),
                               in2.value("selectionAlpha", kSelectionAlpha),
                               0 });   // (a text box's: the accent, solid - its text then selectionText)
        return;
    }
    const int act = activePlace();
    const auto& G = edit_.glyphs;
    if (act >= 0 && act < (int)G.size())
        p.op.fills.push_back({ { G[act].first - .6f * p.n.z, top, G[act].second - G[act].first + 1.2f * p.n.z, bottom - top },
                               colourOf(in2.value("selection", json(kSelectionColour)), kSelectionRgb),
                               .3f,
                               1 * p.n.z });
    drawCaret(p, caretXAt(p, edit_.caret, line), top, bottom - top);
}

// (each place's glyph across - for the caret, the selection, the pointer - and the line; a click's place, now its glyphs
// are known; a clipped field's scroll; the selection and caret)
void Core::editGlyphs(RunsPass& p)
{
    edit_.glyphs.clear();
    for (const auto& g : p.glyphs) edit_.glyphs.push_back({ g.x + p.shift + g.ink.left, g.x + p.shift + g.ink.right });
    edit_.line = p.box;
    if (edit_.placeX >= 0) {
        edit_.caret = edit_.anchor = placeAt(edit_.placeX);
        edit_.placeX = -1;
    }
    if (p.op.clip) scrollToCaret(p);
    editFills(p);
}

// (each glyph's op: in its run's colour - an empty place, the mask's _, faint; a selected glyph in its own colour)
void Core::glyphOps(RunsPass& p)
{
    const json& l = p.l;
    const bool editing = p.editing;
    // (the selection's glyphs: found once - a free text's bytes counted as its glyphs from its start)
    const int sa = editing ? (edit_.free ? utf8input::byteToGlyph(edit_.text, std::min(edit_.caret, edit_.anchor)) : std::min(edit_.caret, edit_.anchor)) : 0,
              sb = editing ? (edit_.free ? utf8input::byteToGlyph(edit_.text, std::max(edit_.caret, edit_.anchor)) : std::max(edit_.caret, edit_.anchor)) : 0;
    for (size_t gi = 0; gi < p.glyphs.size(); ++gi) {
        const auto& g = p.glyphs[gi];
        if (typeset::unbrokenHidden(g.ch)) continue;   // (a line of runs breaks nowhere)
        const RunStyle& r = p.runs[g.run];
        const json& st = p.op.styles[g.run];
        const bool empty = editing && !edit_.free && gi < edit_.text.size() && edit_.text[gi] == ' ';
        const bool picked = editing && l["input"].contains("selectionText") && (int)gi >= sa && (int)gi < sb;
        const uint32_t ink = picked ? colourOf(l["input"]["selectionText"], 0xffffff) :
                             empty  ? colourOf(l["input"].value("placeholder", json("#9fb0ba")), 0x9fb0ba) :
                                      colourOf(st.value("color", json()), defaultTextInk);
        p.op.glyphs.push_back({ g.ch, { g.x + p.shift, p.base - r.m.baseline, g.ink.advance + 2, r.m.height }, r.size, r.bold, ink, g.run, p.base });
    }
}

// spans on one baseline - CSS inline spans - the line centred in its padded box; each glyph placed, the caret and the
// selection of an edit under them
RunsOp Core::evalRuns(const Node& n, size_t i, const json& l, Rect box, json texts, std::string& drawing)
{
    RunsPass p{ n, l, box, padded(box, l.value("padding", json()), n.z), edit_.active && edit_.path == n.path && edit_.layer == i };
    p.layer = i;
    p.op.zoom = n.z;
    p.op.clip = flag(l, "clip");
    p.op.opacity = layerOpacity(l);
    p.op.clipBox = box;
    p.caretInk = caretInkOf(l);
    if (wrapsInput(l)) {
        RunsOp op = evalWrapped(p, texts);
        drawing = std::move(p.drawing);
        return op;
    }
    if (paragraphLayer(l)) {
        RunsOp op = evalParagraph(p, texts);
        drawing = std::move(p.drawing);
        return op;
    }
    if (p.editing) texts = editRunTexts(l["runs"].size());
    measureRuns(p, texts);
    if (p.editing && p.glyphs.empty()) emptyFieldCaret(p);
    if (!p.glyphs.empty()) {
        p.shift = lineShift(p);
        p.base = baselineIn(p.in, p.cap, l.value("valign", std::string("center")));
        if (p.editing) editGlyphs(p);
        glyphOps(p);
    }
    return std::move(p.op);
}

// --- a multi-line input (layers.md: "multiline"): its text in lines at its padded box's width (EditWrap.h), the view
// scrolled - to the caret while edited -, each line in sight on its own baseline; an edit's selection and caret line by
// line. A decorated one (Decorate.h) in its decorate function's looks and blocks
RunsOp Core::evalWrapped(RunsPass& p, const json& texts)
{
    p.op.clip = true;   // (lines scrolled out of the box are not drawn past it)
    runStyles(p);
    if (p.runs.empty()) return std::move(p.op);
    Wrapped& w = wrapped_[wrapKey(p.n.path, p.layer)];
    wrapStyle(w, p);
    wrapDecorations(w, p);
    carryDecorations(w, p);
    std::string joined;   // (not edited: its runs' texts as one, in its first run's style - as an edit has them)
    if (!p.editing)
        for (const auto& t : texts)
            if (t.is_string()) joined += t.get_ref<const std::string&>();
    const std::string& text = p.editing ? edit_.text : joined;
    layOutWrapped(w, text, p.editing ? decorEnds(w) : Ends{});
    if (p.editing) {
        edit_.line = p.box;
        if (edit_.placeX >= 0) placePendingClick(w);   // (an edit begun by a click before its text was laid out)
    }
    keepDecorating(w);
    wrapScroll(w, p);
    wrapPlace(w, p, text);
    if (w.decorations) {
        decoratedStyles(p, w);
        wrappedPanels(p, w);
        wrappedBackgrounds(p, w);
    }
    wrappedGlyphs(p, w);
    if (p.editing) {
        wrappedFills(p, w);
        wrappedCaret(p, w);
    }
    return std::move(p.op);
}

// A decorated input with a state change still to carry goes on with it at this frame - not while the button is held on
// it: what is pointed at stays where it is seen. Edited, its caret's line in sight, the view follows the caret as the
// lines above it change
void Core::carryDecorations(Wrapped& w, const RunsPass& p)
{
    if (!w.decorations || !w.decorations->pending()) return;
    if ((p.editing && edit_.selecting) || (downSet_ && down_ == p.n.path)) return;
    w.stale = true;
    if (!p.editing || w.layout.lines().empty()) return;
    const wrap::Line& l = w.layout.lines()[w.layout.lineOf(caretOf())];
    const float top = l.top - scrollOf(w, p.n.view());
    if (top < w.in.h && top + l.height > 0) edit_.reveal = true;
}

// (while it is still being carried: another frame asked for, its node drawn live so that it is evaluated at it)
void Core::keepDecorating(const Wrapped& w)
{
    if (w.decorations && w.decorations->pending()) {
        decorating_.insert({ w.path, w.layer });
        animating_ = true;
    } else decorating_.erase({ w.path, w.layer });
}

// (the multi-line inputs' and paragraphs' layouts of nodes no longer in the tree, or whose layer is no longer one, dropped)
void Core::pruneWrapped()
{
    const auto gone = [&](const std::string& path, size_t layer, bool (*kind)(const json&)) {
        const Node* n = path.empty() ? &root_ : find(path);
        const auto layers = n ? n->def->find("layers") : json::const_iterator();
        return !n || layers == n->def->end() || !layers->is_array() || layer >= layers->size() || !kind((*layers)[layer]);
    };
    std::erase_if(wrapped_, [&](const auto& kv) {
        if (!gone(kv.second.path, kv.second.layer, wrapsInput)) return false;
        decorating_.erase({ kv.second.path, kv.second.layer });
        return true;
    });
    std::erase_if(paragraphs_, [&](const auto& kv) { return gone(kv.second.path, kv.second.layer, paragraphLayer); });
}

// (its style as measured: its first run's, at the node's zoom; its boxes, line pitch and alignment, the keys it writes)
void Core::wrapStyle(Wrapped& w, const RunsPass& p)
{
    const RunStyle& r = p.runs.front();
    w.path = p.n.path;
    w.layer = p.layer;
    w.style = p.op.styles.front();
    w.lineHeight = lineHeightOf(p.l);
    w.zoom = p.n.z;
    w.styleKey = hashMix(hashMix(hashJson(w.style), hashFloat(r.size)), hashFloat(w.lineHeight));
    w.size = r.size;
    w.bold = r.bold;
    w.spacing = r.spacing;
    w.gap = r.gap;
    w.optical = r.optical;
    w.metrics = r.m;
    w.box = p.box;
    w.in = p.in;
    w.pitch = r.size * w.lineHeight;
    w.align = p.l.value("align", std::string("left"));
    const json& in = p.l["input"];
    w.scrollKey = in.value("scroll", std::string());
    w.heightKey = in.value("contentHeight", std::string());
    w.goToKey = in.value("goTo", std::string());
    w.placeKey = in.value("place", std::string());
}

// (a decorated input's decorations: made when its layer has "decorate", and all forgotten when what the function can
// read changed - its definition and modules, the tokens, the env)
void Core::wrapDecorations(Wrapped& w, const RunsPass& p)
{
    if (!p.l["input"].contains("decorate")) {
        if (w.decorations) w.stale = true;
        w.decorations.reset();
        return;
    }
    // (the view member "decorateData" names, given to the function)
    const auto named = p.l["input"].find("decorateData");
    const json data = named != p.l["input"].end() && named->is_string() ? p.n.view().value(named->get<std::string>(), json()) : json();
    // (the env - its size changes at every step of a resize - only for a function that names it, in itself or a module)
    uint64_t key = hashMix(hashMix(hashMix(p.n.defKey, tokensHash_), hashJson(hostEnv)), hashJson(data));
    if (w.envDef != p.n.defKey) {   // (found once a definition: its modules are long)
        const json& def = *p.n.def;
        w.envDef = p.n.defKey;
        w.namesEnv = namesEnv(p.l["input"]["decorate"].dump()) || (def.contains("__modules") && namesEnv(def["__modules"].dump()));
    }
    if (w.namesEnv) key = hashMix(key, envHash_);
    if (w.decorations && w.decorKey == key) return;
    w.decorations = std::make_unique<decor::Decorations>();
    w.decorKey = key;
    w.data = data;
    w.script = p.n.scriptKey;
    w.stale = true;
}

float Core::Wrapped::lineLeft(const wrap::Line& l) const
{
    const float room = in.w - l.left - l.right - layout.extent(l);
    return in.x + l.left + (align == "center" || centredBox(l) ? room / 2 : align == "right" ? room : 0);
}

bool Core::Wrapped::centredBox(const wrap::Line& l) const
{
    if (!decorations) return false;
    const typeset::Paragraph& p = layout.para(l);
    bool found = false;
    for (uint32_t g = l.g0; g < l.g1; ++g) {
        const typeset::Glyph& q = p.glyphs[g];
        if (q.hidden || q.inner || (!q.boxed && (q.ch == L' ' || q.ch == L'\t'))) continue;
        if (!q.boxed || found || !boxes[q.run - kBoxRun].box->center) return false;
        found = true;
    }
    return found;
}

float Core::Wrapped::baseline(size_t i) const
{
    const wrap::Line& l = layout.lines()[i];
    return lineTop(i) + (l.height - l.ascent - l.descent) / 2 + l.ascent;
}

size_t Core::Wrapped::pageLines(size_t from, bool down) const
{
    const auto& lines = layout.lines();
    const float to = lines[from].top + (down ? in.h : -in.h);
    constexpr float kRounding = .01f;   // (the tops' float rounding)
    if (down) return to >= layout.contentHeight() - kRounding ? lines.size() : std::max<size_t>(1, layout.lineAt(to + kRounding) - from);
    if (to <= kRounding - lines.front().height) return from + 1;   // (a whole line past the text's start: to the start)
    size_t first = layout.lineAt(to + kRounding);   // (the first line wholly within the page)
    if (lines[first].top < to - kRounding) ++first;
    return first < from ? from - first : 1;
}

// (each look's style - the input's, the look's over it -, size and face metrics, as measured now)
void Core::measureFaces(Wrapped& w, TextMeasure& M) const
{
    const Face own{ {}, w.size, w.bold, w.metrics };
    w.faces.assign(1, own);
    if (!w.decorations) return;
    for (size_t k = 1; k < w.decorations->looks().size(); ++k) {
        const json& over = w.decorations->looks()[k].style;
        Face f = own;
        f.look = (uint32_t)k;
        f.style = w.style;
        f.style.update(over);
        if (over.contains("size")) f.size = over["size"].get<float>() * w.zoom;
        M.style(&f.style);
        f.metrics = M.line(f.size, f.bold);
        M.style(nullptr);
        w.faces.push_back(std::move(f));
    }
}

// A decorated input's layout in the making: its paragraphs' blocks as decorated, which paragraphs a fold takes (by its
// first one: its last), the colour of a failed fold's paragraphs, the coloured faces made past the looks', and the runs'
// styles and line boxes by their numbers
struct Core::Decorating {
    Wrapped& w;
    const decor::HostBoxes& boxes;
    TextMeasure& measure;
    std::string_view value;   // (the input's text)
    std::vector<wrap::Block> blocks;
    std::vector<size_t> foldedTo;
    std::vector<const json*> failed;
    std::map<std::pair<uint32_t, std::string>, uint32_t> coloureds;
    wrap::Source source;
    std::vector<typeset::Style> styles, boxStyles;   // (by face, by box slot)
    std::vector<wrap::RunBox> boxLines;   // (by box slot)
    bool full = false;   // (a box found no slot left: it is text)

    // (the slots start again once most are of boxes no longer asked for)
    void keepSlots(size_t asked)
    {
        constexpr size_t kSlack = 64;
        if (w.boxSlots.size() > kSlack + 2 * asked) w.boxSlots.clear();
        w.boxes.assign(w.boxSlots.size(), BoxFace{});
    }
    // (a face as TextLayout.h places its units and EditWrap.h sizes its lines)
    typeset::Style styleOf(const Face& f, wrap::RunBox& line) const
    {
        const decor::Look& look = w.decorations->looks()[f.look];
        uint64_t key = hashMix(w.styleKey, hashText(look.key));
        if (f.style.contains("color")) key = hashMix(key, hashJson(f.style["color"]));
        line = { f.size * w.lineHeight, f.metrics.baseline, f.metrics.height - f.metrics.baseline, look.hidden };
        return { key, w.spacing, w.gap, w.optical, 0, look.hidden };
    }
    void addFaces()
    {
        for (const Face& f : w.faces) {
            wrap::RunBox line;
            styles.push_back(styleOf(f, line));
            source.boxes.push_back(line);
        }
    }
    // (a box one unit, its line as much higher as it needs, with the leading the text's lines have)
    void setBox(uint32_t slot, const BoxFace& b)
    {
        const Face& f = w.faces[b.face];
        wrap::RunBox line;
        typeset::Style style = styleOf(f, line);
        style.boxed = true;
        style.boxWidth = b.width;
        for (const float v : { b.width, b.ascent, b.descent }) style.key = hashMix(style.key, hashFloat(v));
        if (slot >= boxStyles.size()) {
            boxStyles.resize(slot + 1);
            boxLines.resize(slot + 1);
        }
        boxStyles[slot] = style;
        boxLines[slot] = { std::max(line.pitch, b.ascent + b.descent + (w.lineHeight - 1) * f.size), b.ascent, b.descent, false, true };
    }
    bool strictlyInside(const std::optional<size_t>& at, size_t from, size_t to) const { return at && *at > from && *at < to; }
    // (how wide the text a fold leaves of its first paragraph is, on the box's line: each shown unit's advance in its
    // look's face, as the lines are measured)
    float leadWidth(const decor::Stretch& s) const
    {
        float total = 0;
        size_t at = s.start;
        for (const decor::Segment& part : w.decorations->paragraphs()[s.first]->segments) {
            const size_t to = std::min(s.start + part.end, s.from);
            if (to > at && !w.decorations->looks()[part.look].hidden) {
                const Face& f = w.faces[part.look];
                measure.style(part.look ? &f.style : &w.style);
                for (const wchar_t unit : wide(std::string(value.substr(at, to - at)))) total += measure.ink(std::wstring_view(&unit, 1), f.size, f.bold).advance + w.spacing;
            }
            at = std::max(at, to);
        }
        measure.style(nullptr);
        return total;
    }
    // (a fold is taken while its drawing can be shown, the caret is nowhere in it and the anchor not strictly inside - its
    // run's number then, else 0; one whose drawing failed colours its paragraphs)
    uint32_t fold(const decor::Stretch& s)
    {
        const auto box = boxes.find(s.box->name);
        if (box && box->error && !s.box->error.is_null())
            for (size_t i = s.first; i <= s.last; ++i) failed[i] = &s.box->error;
        const bool in = w.caret && *w.caret >= s.start && *w.caret <= s.to;
        if (!box || !box->sized() || in || strictlyInside(w.anchor, s.start, s.to)) return 0;
        // (one block: the last's inset - the first's where the fold leaves its beginning, on the box's line -, the first's
        // space above and the last's below, no panel - what the box has room in)
        const wrap::Block &end = blocks[s.last], &side = s.from > s.start ? blocks[s.first] : end;
        const wrap::Block one{ side.left - side.pad, 0, blocks[s.first].before, end.after, 0, 0, end.empty, true };
        const uint32_t run = boxed(s.look, s.box->name, box, w.in.w - one.left - leadWidth(s));
        if (!run) return 0;
        foldedTo[s.first] = s.last;
        blocks[s.first] = one;
        return run;
    }
    // (a box span's run number where it can be shown - not with an end of the selection strictly inside it -, else 0)
    uint32_t span(const decor::Stretch& s)
    {
        const auto box = boxes.find(s.box->name);
        if (!box || !box->sized() || strictlyInside(w.caret, s.from, s.to) || strictlyInside(w.anchor, s.from, s.to)) return 0;
        const uint32_t face = failed[s.first] ? coloured(s.look, *failed[s.first]) : s.look;
        return boxed(face, s.box->name, box, w.in.w - blocks[s.first].left - blocks[s.first].right);
    }
    // (the face of `base` in another colour; none left below the boxes' numbers, base)
    uint32_t coloured(uint32_t base, const json& colour)
    {
        if (w.faces.size() >= kBoxRun) return base;
        const auto [it, added] = coloureds.try_emplace({ base, colour.dump() }, (uint32_t)w.faces.size());
        if (added) {
            Face f = w.faces[base];
            f.style["color"] = colour;
            w.faces.push_back(std::move(f));
        }
        return it->second;
    }
    // (the run number of a box drawn in `face` on a line `room` wide - one wider scaled to fit it; 0: no slot is left)
    uint32_t boxed(uint32_t face, const std::string& name, std::shared_ptr<const decor::HostBox> box, float room)
    {
        const float size = w.faces[face].size, width = box->width * size;
        const float k = width > room && room > 0 ? room / width : 1;
        if (k < box->minScale) return 0;   // (too small to read: its text)
        const std::string key = std::to_string(face) + ' ' + (k < 1 ? std::to_string(room) : std::string()) + ' ' + name;
        auto it = w.boxSlots.find(key);
        if (it == w.boxSlots.end()) {
            full |= w.boxSlots.size() >= decor::kMostBoxes;
            if (w.boxSlots.size() >= decor::kMostBoxes) return 0;
            it = w.boxSlots.emplace(key, (uint32_t)w.boxSlots.size()).first;
        }
        const uint32_t slot = it->second;
        if (slot >= w.boxes.size()) w.boxes.resize(slot + 1);
        BoxFace& b = w.boxes[slot];
        b = { face, std::move(box), width * k, 0, 0 };
        b.ascent = b.box->ascent * size * k;
        b.descent = b.box->descent * size * k;
        setBox(slot, b);
        return kBoxRun + slot;
    }
    // (a stretch of text's face: its look's, in its error's colour where it - or its paragraphs' fold - failed)
    uint32_t text(const decor::Stretch& s)
    {
        const uint32_t face = failed[s.first] ? coloured(s.look, *failed[s.first]) : s.look;
        if (!s.box || s.box->error.is_null()) return face;
        const auto box = boxes.find(s.box->name);
        return box && box->error ? coloured(face, s.box->error) : face;
    }
};

// (what TextLayout.h and EditWrap.h lay out: the text as one run in the input's style, or - decorated, asked of its
// function now - decoratedSource's)
wrap::Source Core::wrappedSource(Wrapped& w, std::string_view text, TextMeasure& M)
{
    if (w.decorations) {
        w.decorations->update(text, w.caret, [&](const std::string& paragraph, const json& caret, const json& state, bool within) {
            const std::string args = json::array({ (int)w.layer, paragraph, caret, state, within, w.data }).dump(-1, ' ', false, json::error_handler_t::replace);
            decor::Answer a{ js(w.script, "__inputDecorate", args) };
            if (a.returned.empty() && !script_->lastError.empty()) {
                error = script_->lastError;
                a.overBudget = script_->overBudget();
            }
            return a;
        });
        if (!w.decorations->problem().empty()) error = w.decorations->problem();
    }
    measureFaces(w, M);
    if (w.decorations) return decoratedSource(w, text, M);
    const Face& own = w.faces.front();
    return { { { text, { w.styleKey, w.spacing, w.gap, w.optical } } }, { { own.size * w.lineHeight, own.metrics.baseline, own.metrics.height - own.metrics.baseline } }, {} };
}

// (a paragraph's block as decorated, in device units)
static wrap::Block blockOf(const decor::Paragraph& p, const std::vector<decor::Panel>& panels, float z)
{
    const decor::Block& b = p.block;
    const float pad = b.panel ? panels[b.panel - 1].pad * z : 0;
    return { b.indent * z + pad, pad, b.before * z, b.after * z, pad, b.panel, p.empty };
}

// (a decorated input's text as its stretches' runs, each in its face - a look's, a box's -, and each paragraph's block, a
// fold's paragraphs one: the last's, with the first's space above and no panel)
wrap::Source Core::decoratedSource(Wrapped& w, std::string_view text, TextMeasure& M)
{
    const auto& paragraphs = w.decorations->paragraphs();
    Decorating d{ w, boxes_, M, text, {}, std::vector<size_t>(paragraphs.size(), SIZE_MAX), std::vector<const json*>(paragraphs.size()), {}, {}, {}, {}, {} };
    size_t asked = 0;
    for (const decor::Paragraph* p : paragraphs) {
        d.blocks.push_back(blockOf(*p, w.decorations->panels(), w.zoom));
        asked += p->boxes.size() + !p->fold.box.name.empty();
    }
    d.keepSlots(asked);
    // (the folds asked first, then each paragraph's spans: a failed fold's colour is on its spans)
    const std::vector<decor::Stretch> stretches = w.decorations->stretches(text, [&](const decor::Stretch& s) { return s.fold ? d.fold(s) : d.span(s); });
    if (d.full) error = "decorate: more than " + std::to_string(decor::kMostBoxes) + " boxes drawn";
    std::vector<uint32_t> numbers;
    numbers.reserve(stretches.size());
    for (const decor::Stretch& s : stretches) numbers.push_back(s.run ? s.run : d.text(s));
    d.addFaces();
    wrap::Source& source = d.source;
    if (!w.boxes.empty()) {   // (the boxes' runs numbered past the faces')
        source.boxes.resize(kBoxRun);
        source.boxes.insert(source.boxes.end(), d.boxLines.begin(), d.boxLines.end());
    }
    source.runs.reserve(stretches.size());
    for (size_t k = 0; k < stretches.size(); ++k) {
        const uint32_t n = numbers[k];
        source.runs.push_back({ text.substr(stretches[k].from, stretches[k].to - stretches[k].from), n < kBoxRun ? d.styles[n] : d.boxStyles[n - kBoxRun], n });
    }
    for (size_t i = 0; i < paragraphs.size(); ++i) {
        source.blocks.push_back(d.blocks[i]);
        if (d.foldedTo[i] != SIZE_MAX) i = d.foldedTo[i];
    }
    return std::move(source);
}

// (its lines for text: laid out again only when its text, width, style or - decorated - caret changed - and then only its
// changed paragraphs, each UTF-16 unit - as the core draws text - measured in its look's face and placed by TextLayout.h)
void Core::layOutWrapped(Wrapped& w, std::string_view text, Ends ends)
{
    if (!w.decorations) ends = {};
    const uint64_t boxes = w.decorations ? boxes_.version() : 0;
    if (!w.stale && w.caret == ends.caret && w.anchor == ends.anchor && w.boxesSeen == boxes && w.layout.current(hashText(text), w.in.w, w.styleKey)) return;
    w.stale = false;
    w.caret = ends.caret;
    w.anchor = ends.anchor;
    w.boxesSeen = boxes;
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    const wrap::Source source = wrappedSource(w, text, M);
    size_t styled = SIZE_MAX;
    w.layout.update(text, w.in.w, w.styleKey, source, [&](uint32_t look, wchar_t ch) {
        const Face& f = w.faces[look];
        if (look != styled) {   // (the face set once for the units that follow one another in it)
            M.style(nullptr);
            M.style(look ? &f.style : &w.style);
            styled = look;
        }
        const TextMeasure::Ink i = M.ink(std::wstring_view(&ch, 1), f.size, f.bold);
        return typeset::Ink{ i.left, i.right, i.advance };
    });
    M.style(nullptr);
}

// (the edit's lines, for its text as it is now - keys typed since the frame laid it out too; null: never laid out)
Core::Wrapped* Core::editWrap()
{
    if (!edit_.active || !edit_.multiline) return nullptr;
    const auto it = wrapped_.find(wrapKey(edit_.path, edit_.layer));
    if (it == wrapped_.end() || it->second.pitch <= 0) return nullptr;
    layOutWrapped(it->second, edit_.text, decorEnds(it->second));
    return it->second.layout.lines().empty() ? nullptr : &it->second;
}

float Core::scrollOf(const Wrapped& w, const json& view)
{
    if (w.scrollKey.empty()) return w.scroll;
    const auto it = view.find(w.scrollKey);
    return it != view.end() && it->is_number() ? it->get<float>() * w.zoom : 0.f;
}

namespace {
// (a view's number under a key an input names; -1: none, or no key)
double numberAt(const json& view, const std::string& key)
{
    const auto it = key.empty() ? view.end() : view.find(key);
    return it != view.end() && it->is_number() ? it->get<double>() : -1;
}
}

// (its view's scroll: the state's, when it names a key for it, else its own; while edited, moved just enough to show the
// caret's line when the caret moved - to the top of the view after a "goTo" -; within its text. Its scroll and content height, in design units, written to the keys
// it names when they changed - after the frame)
void Core::wrapScroll(Wrapped& w, const RunsPass& p)
{
    const json& view = p.n.view();
    const auto stateOf = [&](const std::string& key) {
        const auto it = key.empty() ? view.end() : view.find(key);
        return it != view.end() && it->is_number() ? it->get<float>() : 0.f;
    };
    w.scroll = scrollOf(w, view);
    if (p.editing && (edit_.reveal || edit_.atTop)) {
        const wrap::Line& l = w.layout.lines()[w.layout.lineOf(caretOf())];
        w.scroll = edit_.atTop ? l.top : std::min(std::max(w.scroll, l.top + l.height - w.in.h), l.top);
        // (once: the view is then the user's to scroll, and a change still being carried keeps the caret in sight)
        edit_.reveal = edit_.atTop = false;
    }
    w.scroll = std::clamp(w.scroll, 0.f, std::max(0.f, w.layout.contentHeight() - w.in.h));
    json patch = json::object();
    constexpr float kChanged = 1e-3f;
    if (!w.scrollKey.empty() && std::abs(stateOf(w.scrollKey) - w.scroll / p.n.z) > kChanged) patch[w.scrollKey] = w.scroll / p.n.z;
    if (!w.heightKey.empty() && std::abs(stateOf(w.heightKey) - w.layout.contentHeight() / p.n.z) > kChanged) patch[w.heightKey] = w.layout.contentHeight() / p.n.z;
    if (!patch.empty()) viewWrites_.push_back({ p.n.path, std::move(patch) });
}

// (its "goTo", a place the host set - a UTF-16 offset in its text -, kept for after the frame; and its "place", where the
// view is: the caret's offset while edited and in sight, else - when the view has moved since, or the host forgot it -
// the offset of the first line in sight)
void Core::wrapPlace(Wrapped& w, const RunsPass& p, const std::string& text)
{
    const json& view = p.n.view();
    if (const double to = numberAt(view, w.goToKey); to >= 0 && !flag(view, "disabled")) {
        goTos_.push_back({ p.n.path, p.layer, to });
        return;
    }
    if (w.placeKey.empty() || w.layout.lines().empty()) return;
    const double kept = numberAt(view, w.placeKey);
    const bool moved = std::abs(w.scroll - w.placedScroll) > 1e-3f;
    w.placedScroll = w.scroll;
    std::optional<size_t> byte;
    if (p.editing) {
        const wrap::Line& l = w.layout.lines()[w.layout.lineOf(caretOf())];
        if (l.top + l.height > w.scroll && l.top < w.scroll + w.in.h) byte = (size_t)edit_.caret;
    }
    if (!byte && (moved || kept < 0)) byte = w.layout.lines()[w.layout.lineAt(w.scroll + 1e-2f)].byte0;
    if (!byte) return;
    const double units = (double)decor::unitsBefore(text, *byte);
    if (units != kept) viewWrites_.push_back({ p.n.path, { { w.placeKey, units } } });
}

// (a "goTo" taken: its input edited - an edit under way elsewhere committed first -, the caret at that place, its line to
// the top of the view; the member set to -1, to be given again)
void Core::goTo(const GoTo& g)
{
    const Node* n = g.path.empty() ? &root_ : find(g.path);
    if (!n) return;
    const auto it = wrapped_.find(wrapKey(g.path, g.layer));
    if (it == wrapped_.end()) return;
    write(*n, { { it->second.goToKey, -1 } });
    if (!(edit_.active && edit_.path == g.path && edit_.layer == g.layer)) {
        if (edit_.active) endEdit(true);
        beginEdit(*n, g.layer);
    }
    edit_.caret = edit_.anchor = (int)decor::byteAtUnit(edit_.text, g.units);
    edit_.placeX = edit_.goalX = -1;
    edit_.upstream = edit_.reveal = false;
    edit_.atTop = true;
    focus_ = g.path;
    focusSet_ = true;
    focusVisible_ = false;
}

namespace {
// (a multi-line input's lines its box shows: [first, last))
std::pair<size_t, size_t> linesInSight(const Rect& box, const std::vector<wrap::Line>& lines, float textTop)
{
    const float top = box.y - textTop, bottom = top + box.h;
    const auto first = std::partition_point(lines.begin(), lines.end(), [&](const wrap::Line& l) { return l.top + l.height <= top; });
    const auto last = std::partition_point(first, lines.end(), [&](const wrap::Line& l) { return l.top < bottom; });
    return { (size_t)(first - lines.begin()), (size_t)(last - lines.begin()) };
}
// (the lines a box shows of lines whose first's top is top, pitch apart: [first, last))
std::pair<size_t, size_t> linesInSight(const Rect& box, float top, float pitch, size_t count)
{
    const float first = std::floor((box.y - top) / pitch), last = std::ceil((box.y + box.h - top) / pitch);
    return { (size_t)std::clamp(first, 0.f, (float)count), (size_t)std::clamp(last, 0.f, (float)count) };
}
}

// (a decorated input's styles as its glyphs and a renderer read them: its looks', a colour written "$key" the view's)
void Core::decoratedStyles(RunsPass& p, const Wrapped& w)
{
    p.op.styles.clear();
    for (const Face& f : w.faces) {
        json st = &f == &w.faces.front() ? w.style : f.style;
        if (st.contains("color")) stateColour(st["color"], p.n.view());
        p.op.styles.push_back(std::move(st));
    }
}

// (the panels in sight, across the padded box)
void Core::wrappedPanels(RunsPass& p, const Wrapped& w)
{
    const Rect& clip = p.op.clipBox;
    for (const wrap::Panel& panel : w.layout.panels()) {
        const float top = w.in.y + panel.top - w.scroll, bottom = w.in.y + panel.bottom - w.scroll;
        if (bottom <= clip.y || top >= clip.y + clip.h) continue;
        const decor::Panel& look = w.decorations->panels()[panel.panel - 1];
        json colour = look.color;
        stateColour(colour, p.n.view());
        const Colour c = colourAndAlphaOf(colour, 0);
        p.op.fills.push_back({ { w.in.x, top, w.in.w, bottom - top }, c.rgb, hexOf(colour).empty() ? 0 : c.alpha, look.radius * p.n.z });
    }
}

// (the backgrounds of the looks that have one, line by line in sight: behind each stretch of runs in a row with the same
// background, as high as the tallest of their faces)
void Core::wrappedBackgrounds(RunsPass& p, const Wrapped& w)
{
    const auto& lines = w.layout.lines();
    const auto [first, last] = linesInSight(p.op.clipBox, lines, w.lineTop(0));
    for (size_t li = first; li < last; ++li) {
        const wrap::Line& l = lines[li];
        const typeset::Paragraph& para = w.layout.para(l);
        const float base = w.baseline(li), x = w.lineLeft(l);
        const decor::Look* open = nullptr;   // (the stretch being made: its look, and its fill)
        RunsOp::Fill fill{};
        const auto close = [&] {
            if (open && fill.r.w > 0) p.op.fills.push_back(fill);
            open = nullptr;
        };
        uint32_t at = 0;
        for (const typeset::Paragraph::Piece& piece : para.pieces) {
            const uint32_t from = std::max(at, para.bytes[l.g0]), to = std::min(piece.end, para.bytes[l.g1]);
            at = piece.end;
            const decor::Look& look = w.decorations->looks()[w.faceOf(piece.run).look];
            if (from >= to || look.hidden) continue;   // (a hidden stretch breaks none)
            if (look.background.is_null()) {
                close();
                continue;
            }
            const uint32_t start = w.layout.byteOf(l, l.g0) - para.bytes[l.g0];   // (the paragraph's first byte in the text)
            const float x0 = x + w.layout.xOf(l, start + from), x1 = x + w.layout.xOf(l, start + to);
            const TextMeasure::Line& m = w.faceOf(piece.run).metrics;
            const float top = base - m.baseline, bottom = top + m.height;
            if (open && open->background == look.background && open->radius == look.radius) {
                const float high = std::min(fill.r.y, top), low = std::max(fill.r.y + fill.r.h, bottom);
                fill.r = { fill.r.x, high, x1 - fill.r.x, low - high };
                continue;
            }
            close();
            json colour = look.background;
            stateColour(colour, p.n.view());
            if (hexOf(colour).empty()) continue;
            const Colour c = colourAndAlphaOf(colour, 0);
            open = &look;
            fill = { { x0, top, x1 - x0, m.height }, c.rgb, c.alpha, look.radius * p.n.z };
        }
        close();
    }
}

// (each look's colour as its glyphs are drawn: a decorated input's from the styles it made, else the input's own)
std::vector<uint32_t> Core::lookInks(const RunsPass& p, const Wrapped& w)
{
    std::vector<uint32_t> inks;
    for (size_t k = 0; k < w.faces.size(); ++k) inks.push_back(colourOf((w.decorations ? p.op.styles[k] : w.style).value("color", json()), defaultTextInk));
    return inks;
}

// (a multi-line input's glyphs' colours: each face's, and a selected one's own - between bytes a and b - when it has one)
struct Core::GlyphInks {
    std::vector<uint32_t> faces;
    bool recoloured = false;
    uint32_t picked = 0, a = 0, b = 0;
};

// (each line in sight's glyphs, on its baseline, in their faces and colours - hidden ones none - and its boxes' drawing)
void Core::wrappedGlyphs(RunsPass& p, const Wrapped& w)
{
    const json& in = p.l["input"];
    GlyphInks inks{ lookInks(p, w), in.contains("selectionText") };
    inks.picked = inks.recoloured ? colourOf(in["selectionText"], 0xffffff) : 0;
    if (p.editing) {
        inks.a = (uint32_t)std::min(edit_.caret, edit_.anchor);
        inks.b = (uint32_t)std::max(edit_.caret, edit_.anchor);
    }
    const auto [first, last] = linesInSight(p.op.clipBox, w.layout.lines(), w.lineTop(0));
    for (size_t li = first; li < last; ++li) wrappedLine(p, w, li, inks);
    clipDrawing(p);
}

void Core::wrappedLine(RunsPass& p, const Wrapped& w, size_t li, const GlyphInks& inks)
{
    const wrap::Line& l = w.layout.lines()[li];
    const typeset::Paragraph& para = w.layout.para(l);
    const float base = w.baseline(li), x = w.lineLeft(l) - para.origin(l.g0);
    for (uint32_t g = l.g0; g < l.g1; ++g) {
        const typeset::Glyph& q = para.glyphs[g];
        if (q.boxed) {   // (no unit of a box is drawn as text)
            const BoxFace& b = w.boxes[q.run - kBoxRun];
            if (!q.inner) drawBox(p, { b.width, b.ascent, b.descent, &b.box->given }, p.op.styles[b.face], { x + q.x, base });
            continue;
        }
        const bool hyphen = typeset::unbrokenHidden(q.ch);   // (shown only where its line breaks, as a hyphen-minus)
        if (q.hidden || (hyphen && !(g + 1 == l.g1 && l.hyphen > 0))) continue;
        const uint32_t at = w.layout.byteOf(l, g);
        const float advance = hyphen ? l.hyphen : q.advance;
        const Face& f = w.faces[q.run];
        p.op.glyphs.push_back({ hyphen ? L'-' : q.ch,
                                { x + q.x, base - f.metrics.baseline, advance + 2, f.metrics.height },
                                f.size,
                                f.bold,
                                inks.recoloured && at >= inks.a && at < inks.b ? inks.picked : inks.faces[q.run],
                                q.run,
                                base });
    }
}

// (the boxes' drawing held to the input's box, as its glyphs are: a viewport of its own, in the node's design units)
void Core::clipDrawing(RunsPass& p)
{
    if (p.drawing.empty()) return;
    const float z = p.n.z;
    const Rect& c = p.op.clipBox;
    const std::string x = svgNum((c.x - p.n.r.x) / z), y = svgNum((c.y - p.n.r.y) / z), w = svgNum(std::max(0.f, c.w) / z), h = svgNum(std::max(0.f, c.h) / z);
    p.drawing = "<svg x=\"" + x + "\" y=\"" + y + "\" width=\"" + w + "\" height=\"" + h + "\" viewBox=\"" + x + " " + y + " " + w + " " + h + "\" overflow=\"hidden\">" + p.drawing + "</svg>";
}

// (the selection, line by line in sight: from its start - or the line's - to its end - or the line's, a line break
// selected shown past it -, each the line's whole height)
void Core::wrappedFills(RunsPass& p, const Wrapped& w)
{
    if (edit_.caret == edit_.anchor) return;
    const auto& lines = w.layout.lines();
    const json& in = p.l["input"];
    const uint32_t colour = colourOf(in.value("selection", json(kSelectionColour)), kSelectionRgb);
    const float alpha = in.value("selectionAlpha", kSelectionAlpha);
    const uint32_t a = (uint32_t)std::min(edit_.caret, edit_.anchor), b = (uint32_t)std::max(edit_.caret, edit_.anchor);
    const auto [first, last] = linesInSight(p.op.clipBox, lines, w.lineTop(0));
    for (size_t li = first; li < last; ++li) {
        const wrap::Line& l = lines[li];
        const uint32_t next = li + 1 < lines.size() ? lines[li + 1].byte0 : (uint32_t)edit_.text.size() + 1;
        if (a >= next || b <= l.byte0) continue;
        const float x0 = w.layout.xOf(l, std::max(a, l.byte0));
        const float mark = l.end == wrap::End::Paragraph && !w.layout.lastParagraph(l) ? w.size * kNewlineMark : 0;
        const float x1 = b >= next ? w.layout.end(l) + mark : w.layout.xOf(l, b);
        p.op.fills.push_back({ { w.lineLeft(l) + x0, w.lineTop(li), x1 - x0, l.height }, colour, alpha, 0 });
    }
}

// (the caret, nothing selected: on its line - a word-broken line's end, when it was put there -, as high as the line's
// ascent and descent)
void Core::wrappedCaret(RunsPass& p, const Wrapped& w)
{
    const size_t li = w.layout.lineOf(caretOf());
    const wrap::Line& l = w.layout.lines()[li];
    const float h = std::ceil(l.ascent + l.descent), top = w.lineTop(li) + (l.height - h) / 2;
    const Rect& clip = p.op.clipBox;
    const float x = w.lineLeft(l) + w.layout.xOf(l, (uint32_t)edit_.caret);
    if (edit_.caret != edit_.anchor || top + h <= clip.y || top >= clip.y + clip.h) {
        edit_.caretBox = caretBoxAt(p, x, top, h);
        return;
    }
    drawCaret(p, x, top, h);
}

// --- a paragraph (layers.md: "Paragraph layout"): its runs prepared - each unit measured once, in its run's style - and
// broken in lines at its padded box's width, greedily or optimally, justified or aligned; the lines placed as one block
// (a selectable layer's "cell", the table and the row its text is a cell of, each a string or a number; null: no cell)
static json cellOf(const json& layer)
{
    const auto cell = layer.find("cell");
    if (cell == layer.end() || !cell->is_object()) return nullptr;
    for (const char* member : { "table", "row" })
        if (const auto v = cell->find(member); v == cell->end() || !(v->is_string() || v->is_number())) return nullptr;
    return { { "table", (*cell)["table"] }, { "row", (*cell)["row"] } };
}

RunsOp Core::evalParagraph(RunsPass& p, const json& texts)
{
    runStyles(p);
    const bool selectable = selectableLayer(p.l);
    if (p.runs.empty() && !selectable) return std::move(p.op);   // (selectable, empty: still a text, an empty cell's among them)
    const std::string key = wrapKey(p.n.path, p.layer);
    PreparedText& kept = paragraphs_[key];
    kept.path = p.n.path;
    kept.layer = p.layer;
    prepareParagraph(p, texts, kept.prepared);
    typeset::Options o;
    o.breaking = stringAt(p.l, "breaking") == "optimal" ? typeset::Breaking::Optimal : typeset::Breaking::Greedy;   // (any other: greedy, as an unknown align reads as its default)
    if (p.l.contains("breaks")) {
        o.breaking = typeset::Breaking::Given;
        o.starts = givenStarts(p.l);
    }
    o.justify = stringAt(p.l, "align") == "justify";
    kept.prepared.layout(breaksLines(p.l) ? p.in.w : std::numeric_limits<float>::infinity(), o);
    if (!p.runs.empty()) paragraphLines(p, kept.prepared);
    kept.selectable = selectable;
    kept.cell = cellOf(p.l);
    if (kept.selectable) {
        keepPlacement(p, kept);
        selectionFills(p, kept);
    }
    return std::move(p.op);
}

// (a selectable paragraph's placement as drawn, for the pointer: its box, its lines' top, pitch and x, its node's corner)
void Core::keepPlacement(RunsPass& p, PreparedText& t)
{
    t.box = p.box;
    t.nodeX = p.n.r.x;
    t.nodeY = p.n.r.y;
    t.top = p.top;
    t.lineTops = p.lineTops;
    t.lineX.clear();
    for (const RunsOp::Line& l : p.op.lines) t.lineX.push_back(l.x);
}

namespace {
// (where the units [a, b) of a text begin and end on its line l - the line's own ends where they go past it -, from the
// line's start; next: the next line's first unit, unit: l's paragraph's)
std::pair<float, float> lineSpan(const typeset::LineStops& s, const typeset::Line& l, uint32_t unit, uint32_t next, uint32_t a, uint32_t b)
{ return { s.x(std::max(a, l.start) - unit), b >= next ? s.x(s.next) : s.x(b - unit) }; }
}

// (the selection's part of a selectable paragraph, under its glyphs: on each line it covers, from its start - or the
// line's - to its end - or the line's, a selected line feed shown past it -, the line's height, in the `selection`
// token's colour - its own alpha, else the authoring tool's selection's)
void Core::selectionFills(RunsPass& p, const PreparedText& t)
{
    const typeset::Prepared& prepared = t.prepared;
    const auto part = selectedIn(t.path, t.layer, prepared.units());
    if (!part) return;
    const auto [a, b] = *part;
    const auto tok = tokens.find("selection");
    const json colour = tok != tokens.end() && tok->is_string() ? *tok : json(kSelectionColour);
    const auto ink = colourAndAlphaOf(colour, kSelectionRgb);
    const float alpha = ink.alpha < 1 ? ink.alpha : kSelectionAlpha;
    const auto& lines = prepared.lines();
    for (size_t li = 0; li < lines.size(); ++li) {
        const typeset::Line& l = lines[li];
        const uint32_t next = li + 1 < lines.size() ? lines[li + 1].start : prepared.units() + 1, unit = prepared.unitOf(l.para);
        if (a >= next || b <= l.start) continue;
        const typeset::LineStops s = typeset::stopsOf(prepared.paragraph(l.para), l, unit);
        const float mark = l.ending == typeset::End::Paragraph && l.para + 1 < prepared.size() ? p.runs.front().size * kNewlineMark : 0;
        const auto [x0, past] = lineSpan(s, l, unit, next, a, b);
        const float x1 = b >= next ? past + mark : past;
        p.op.fills.push_back({ { t.lineX[li] + x0, t.top + t.lineTops[li], x1 - x0, t.lineTops[li + 1] - t.lineTops[li] }, ink.rgb, alpha, 0 });
    }
    highlighted_.insert(t.path);
}

// (its runs as TextLayout.h takes them: each its text and style - hashed with its size, as an input's is -, measured in it)
void Core::prepareParagraph(RunsPass& p, const json& texts, typeset::Prepared& prepared)
{
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    // (a layer's tabSize: its tabs' stops that many of a run's spaces apart - a listing's columns -, else a tab's own glyph)
    const float tabSize = p.l.value("tabSize", 0.f);
    const auto tabOf = [&](size_t k) {
        if (!(tabSize > 0)) return 0.f;
        M.style(&p.op.styles[k]);
        const float space = M.ink(L" ", p.runs[k].size, p.runs[k].bold).advance;
        M.style(nullptr);
        return tabSize * space;
    };
    std::vector<typeset::Run> runs;
    for (size_t k = 0; k < p.runs.size(); ++k) {
        const RunStyle& r = p.runs[k];
        p.op.texts.push_back(k < texts.size() && texts[k].is_string() ? texts[k].get<std::string>() : std::string());
        p.boxes.push_back(InlineBox::of(p.l["runs"][k], p.n.z));
        // (the op's style says the box's size; what draws it goes in the layer's drawing, once)
        if (p.boxes[k].given) p.op.styles[k]["inlineBox"].erase("svg");
        else p.op.styles[k].erase("inlineBox");
        const float width = p.boxes[k].width;
        runs.push_back({ {}, { hashMix(hashJson(p.op.styles[k]), hashFloat(r.size)), r.spacing, r.gap, r.optical, tabOf(k), false, width >= 0, std::max(width, 0.f) } });
    }
    for (size_t k = 0; k < runs.size(); ++k) runs[k].text = p.op.texts[k];   // (views of the op's own texts, now they stay put)
    std::optional<uint32_t> styled;
    prepared.prepare(runs, [&](uint32_t run, wchar_t ch) {
        if (styled != run) M.style(&p.op.styles[run]);
        styled = run;
        const TextMeasure::Ink i = M.ink(std::wstring_view(&ch, 1), p.runs[run].size, p.runs[run].bold);
        return typeset::Ink{ i.left, i.right, i.advance };
    });
    M.style(nullptr);
}

// (a paragraph's lines' place in its box, as one block: "top" - the default -, "middle" - or "center" - or "bottom")
static std::string_view paragraphValign(const json& l)
{
    const std::string_view v = stringAt(l, "valign");
    if (v == "bottom" || v == "top") return v;
    return v == "middle" || v == "center" || !breaksLines(l) ? "middle" : "top";   // (by default a paragraph's from the top; a line's, selectable, in the middle)
}

// (its lines across its box: "left", "center", "right" - "justify" set to the width -; by default a paragraph's at the left,
// a selectable runs layer's line - neither wrapped, broken nor justified - centred, as Text has it; a text's is resolved to
// the left before: evalWrappedText)
static std::string_view paragraphAlign(const json& l)
{
    const std::string_view a = stringAt(l, "align");
    return !a.empty() ? a : breaksLines(l) ? "left" : "center";
}

// (where a paragraph's lines, pitch apart, start in its padded box: placed as one block by valign. A selectable layer's one
// line it does not break - the line it is without selectable - has its baseline where a line of runs has it (baselineIn):
// selectable moves nothing it draws)
float Core::paragraphTop(const RunsPass& p, size_t lines, float pitch, float height, float over)
{
    if (lines == 1 && !breaksLines(p.l)) {
        const RunStyle& first = p.runs.front();
        return baselineIn(p.in, p.cap, p.l.value("valign", std::string("center"))) - first.m.baseline - (pitch - first.m.height) / 2 - over;
    }
    const std::string_view valign = paragraphValign(p.l);
    return valign == "bottom" ? p.in.y + p.in.h - height : valign == "middle" ? p.in.y + (p.in.h - height) / 2 : p.in.y;
}

// (each line's top from the first's, and the last's end - `pitch` apart, a line whose boxes reach past it as much higher -,
// and into `over` how far each line's boxes reach above it: its baseline that much lower)
std::vector<float> Core::lineTops(const RunsPass& p, const typeset::Prepared& prepared, float pitch, std::vector<float>& over)
{
    const float below = pitch / 2 - kBoxBaseline * p.runs.front().size, above = pitch - below;
    std::vector<float> tops{ 0 };
    for (const typeset::Line& l : prepared.lines()) {
        float up = 0, down = 0;
        const typeset::Paragraph& para = prepared.paragraph(l.para);
        const uint32_t unit = prepared.unitOf(l.para);
        for (uint32_t g = l.start - unit; g < l.end - unit; ++g)
            if (const typeset::Glyph& q = para.glyphs[g]; q.boxed && !q.inner) {
                up = std::max(up, p.boxes[q.run].ascent - above);
                down = std::max(down, p.boxes[q.run].descent - below);
            }
        over.push_back(up);
        tops.push_back(tops.back() + up + pitch + down);
    }
    return tops;
}

// (a paragraph's own indentation: the advance of the spaces and tabs it begins with - a hung line starts past it, so a
// listing's continued line stays under its own code)
static float leadingSpace(const typeset::Paragraph& para)
{
    uint32_t k = 0;
    while (k < para.glyphs.size() && !para.glyphs[k].boxed && (para.glyphs[k].ch == L' ' || para.glyphs[k].ch == L'\t')) ++k;
    return para.right(k);
}

// (its lines lineHeight x the first run's size apart - one with taller boxes as much further -, placed in the box as one
// block by valign, each line box centred in its pitch; each line across the box by align, at its width as set - a
// paragraph's first line in by the layer's indent, a line that continues its paragraph past the hang)
void Core::paragraphLines(RunsPass& p, const typeset::Prepared& prepared)
{
    const auto& lines = prepared.lines();
    const RunStyle& first = p.runs.front();
    const float pitch = first.size * lineHeightOf(p.l);
    const std::string_view align = paragraphAlign(p.l);
    std::vector<float> over;
    p.lineTops = lineTops(p, prepared, pitch, over);
    p.top = paragraphTop(p, lines.size(), pitch, p.lineTops.back(), over.empty() ? 0 : over.front());
    const bool aLine = lines.size() == 1 && !breaksLines(p.l);   // (selectable, the one line it is without: placed as one)
    const float hang = p.l.value("hang", 0.f) * p.n.z, firstIndent = p.l.value("indent", 0.f) * p.n.z;
    for (size_t li = 0; li < lines.size(); ++li) {
        const typeset::Line& l = lines[li];
        const bool continues = li > 0 && lines[li - 1].para == l.para;   // (broken, not begun by a line feed: hung)
        // (a paragraph's first line in by its indent - CSS's text-indent -, a continuing one past the hang)
        const float indent = !continues ? firstIndent : hang ? hang + leadingSpace(prepared.paragraph(l.para)) : 0;
        const float room = p.in.w - indent - (l.width + l.delta * (float)l.spaces);
        const float x = aLine && l.next > l.start ? lineOfRunsX(p, prepared, l) : p.in.x + indent + (align == "center" ? room / 2 : align == "right" ? room : 0);
        const float base = p.top + p.lineTops[li] + over[li] + (pitch - first.m.height) / 2 + first.m.baseline;
        paragraphGlyphs(p, prepared.paragraph(l.para), l, x, base, prepared.unitOf(l.para));
        p.op.lines.push_back({ l.start, l.end, x, base, l.delta, l.ending == typeset::End::Hyphen });
    }
}

// (where a selectable layer's one line - all its units, the spaces at its end too - starts across its box: as a line of runs
// is placed (alignedShift), by its first glyph's ink and its last's, measured again here, or by their advances)
float Core::lineOfRunsX(const RunsPass& p, const typeset::Prepared& prepared, const typeset::Line& l)
{
    const typeset::Paragraph& para = prepared.paragraph(l.para);
    const uint32_t unit = prepared.unitOf(l.para), first = l.start - unit, last = l.next - unit - 1;
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    const auto inkOf = [&](uint32_t g) {
        const typeset::Glyph& q = para.glyphs[g];
        if (q.boxed) return TextMeasure::Ink{ 0, q.advance, q.advance };
        M.style(&p.op.styles[q.run]);
        const TextMeasure::Ink i = M.ink(std::wstring_view(&q.ch, 1), p.runs[q.run].size, p.runs[q.run].bold);
        M.style(nullptr);
        return i;
    };
    const float o = para.origin(first), x0 = inkOf(first).left, x1 = para.glyphs[last].x - o + inkOf(last).right, a1 = para.right(last + 1) - o;
    return alignedShift(p.in, paragraphAlign(p.l), stringAt(p.l, "alignBy") == "advance", x0, x1, 0, a1);
}

// (a box's drawing at x on a line's baseline, added to the layer's: its fragment held to the SVG subset, its
// currentColor the run's ink; its viewBox mapped onto the box, else its units the design's from the box's start on the
// baseline)
void Core::drawBox(RunsPass& p, const InlineBox& box, const json& style, BoxPlace at)
{
    const float x = at.x, base = at.baseline;
    const auto svg = box.given->find("svg");
    if (svg == box.given->end() || !svg->is_string()) return;
    const float z = p.n.z, left = (x - p.n.r.x) / z, baseline = (base - p.n.r.y) / z;
    std::string place = "translate(" + svgNum(left) + " " + svgNum(baseline) + ")";
    const json view = box.given->value("viewBox", json());
    const bool viewed =
        view.is_array() && view.size() == 4 && std::all_of(view.begin(), view.end(), [](const json& v) { return v.is_number(); }) && view[2].get<double>() > 0 && view[3].get<double>() > 0;
    if (viewed) {
        const double vx = view[0].get<double>(), vy = view[1].get<double>();
        const double sx = box.width / z / view[2].get<double>(), sy = (box.ascent + box.descent) / z / view[3].get<double>();
        char scales[64];   // (to six figures: a formula's viewBox is thousands of units wide)
        std::snprintf(scales, sizeof scales, "%.6g %.6g", sx, sy);
        place = "translate(" + svgNum(left) + " " + svgNum(baseline - box.ascent / z) + ") scale(" + scales + ") translate(" + svgNum(-vx) + " " + svgNum(-vy) + ")";
    }
    char ink[8];
    std::snprintf(ink, sizeof ink, "#%06x", (unsigned)(colourOf(style.value("color", json()), defaultTextInk) & 0xffffff));
    std::string body = svg->get<std::string>();
    for (size_t k = body.find("currentColor"); k != std::string::npos; k = body.find("currentColor", k + 7)) body.replace(k, 12, ink);
    p.drawing += "<g transform=\"" + place + "\" fill=\"" + ink + "\">" + svgSubset(body) + "</g>";
}

// (a line's glyphs from x on its baseline, each in its run's style and colour: each space before it adding the line's delta,
// its soft hyphens not drawn - but the one it ends at, as a hyphen-minus -, its hanging spaces neither)
void Core::paragraphGlyphs(RunsPass& p, const typeset::Paragraph& para, const typeset::Line& l, float x, float base, uint32_t unit)
{
    const uint32_t g0 = l.start - unit, g1 = l.end - unit;
    const float x0 = x - para.origin(g0);
    float shift = 0;
    std::vector<uint32_t> inks;   // (each run's colour: read once a line, not a glyph)
    for (const json& st : p.op.styles) inks.push_back(colourOf(st.value("color", json()), defaultTextInk));
    const auto glyph = [&](wchar_t ch, uint32_t run, float at, float advance) {
        const RunStyle& r = p.runs[run];
        p.op.glyphs.push_back({ ch, { at, base - r.m.baseline, advance + 2, r.m.height }, r.size, r.bold, inks[run], run, base });
    };
    for (uint32_t g = g0; g < g1; ++g) {
        const typeset::Glyph& q = para.glyphs[g];
        if (q.boxed) {   // (no unit of a box is drawn as text, nor a space of it justified)
            if (!q.inner) drawBox(p, p.boxes[q.run], p.op.styles[q.run], { x0 + q.x + shift, base });
            continue;
        }
        if (typeset::unbrokenHidden(q.ch)) continue;
        if (q.ch != L'\t') glyph(q.ch, q.run, x0 + q.x + shift, q.advance);   // (a tab draws nothing: its advance is the gap)
        if (q.ch == L' ' || q.ch == L'\t') shift += l.delta;
    }
    if (l.ending == typeset::End::Hyphen) {
        const float end = para.right(g1) - para.origin(g0);
        glyph(L'-', para.glyphs[g1 - 1].run, x + end + shift, l.width - end);
    }
}

// --- text selection (layers.md's "Text selection"): the root's one selection over its selectable layers, in their drawing
// order - an anchor and a focus, each a place in a layer's text -, made by the pointer and the keys, drawn under the
// glyphs (selectionFills), copied through the host's clipboard; and the context menu the core draws over it
namespace {
constexpr double kClickMs = 400;   // (a second press this soon after the first, this near it, is a double click: as Windows counts one)
constexpr float kClickNear = 4;
constexpr float kDragSlop = 2;   // (a press moved farther than this, in device units, is a drag)
// (a key, by its virtual key or its DOM name)
bool keyIs(const KeyEvent& e, int vk, std::string_view name)
{ return e.vk == vk || (e.vk == 0 && (e.key == name || (name.size() == 1 && e.key.size() == 1 && std::toupper((unsigned char)e.key[0]) == name[0]))); }
}

const Core::Node* Core::above(const Node& n) const { return n.path.empty() ? nullptr : nodeAt(parentOf(n.path)); }

json Core::selection() const
{
    if (!select_.on) return nullptr;
    const auto point = [](const TextPoint& t) { return json{ { "path", t.path }, { "layer", t.layer }, { "offset", t.offset } }; };
    return { { "anchor", point(select_.anchor) }, { "focus", point(select_.focus) } };
}

namespace {
// (a selection's layer or offset as a T: a whole number from 0 that T holds - get<T> alone would wrap or truncate another)
template <class T> T countOf(const json& point, const char* key)
{
    const json& v = point.at(key);
    if (!v.is_number_unsigned() || v.get<uint64_t>() > std::numeric_limits<T>::max()) throw std::invalid_argument(std::string("a selection's ") + key + " out of range: " + v.dump());
    return v.get<T>();
}
}

void Core::select(const json& range)
{
    if (range.is_null()) {
        dropSelection();
        menu_.close();
        return;
    }
    const auto point = [](const json& t) { return TextPoint{ t.at("path").get<std::string>(), countOf<size_t>(t, "layer"), countOf<uint32_t>(t, "offset") }; };
    setSelection(point(range.at("anchor")), point(range.at("focus")));
}

// (a selectable layer of an instance that is no control - one that takes a press itself: its text is the control's -, laid
// out and drawn - its "when" true -: its text as last laid out; else null)
const Core::PreparedText* Core::selectableText(const Node& n, size_t layer) const
{
    const auto layers = n.def->find("layers");
    if (layers == n.def->end() || !layers->is_array() || layer >= layers->size() || !selectableLayer((*layers)[layer]) || ownsInput(n)) return nullptr;
    if (layerHidden(n, layer)) return nullptr;
    const auto it = paragraphs_.find(wrapKey(n.path, layer));
    return it != paragraphs_.end() && it->second.selectable ? &it->second : nullptr;
}

// (the root's selectable layers in drawing order - each instance's in layer order, then its children's as they are
// stacked -, listed by each frame (while something is selected) or when next asked; a selection whose ends are no longer
// among them dropped, one whose text shrank kept to it)
const std::vector<Core::Selectable>& Core::selectables()
{
    if (!ordered_) listSelectables();
    return order_;
}

void Core::relistSelectables()
{
    unlistSelectables();
    if (select_.on) listSelectables();   // (at once while something is selected: its ends checked; else when next asked)
}

void Core::unlistSelectables()
{
    ordered_ = false;
    order_.clear();
    orderOf_.clear();
}

// (the selection and its menu as the tree is now, before a frame draws them: a selection ending in a layer no longer
// drawn dropped, its menu with it; a menu whose instance left the tree closed)
void Core::settleSelection()
{
    if (select_.on) listSelectables();
    const Node* from = menu_.isOpen() ? nodeAt(menu_.from()) : nullptr;
    if (menu_.isOpen() && (!from || from->hidden)) menu_.close();
}

void Core::listSelectables()
{
    unlistSelectables();
    ordered_ = true;
    const std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.hidden || !n.def) return;   // (no def: no tree yet - before the first frame, or after forget())
        const auto layers = n.def->find("layers");
        for (size_t i = 0; layers != n.def->end() && layers->is_array() && i < layers->size(); ++i)
            if (const PreparedText* t = selectableText(n, i)) {
                orderOf_[wrapKey(n.path, i)] = order_.size();
                order_.push_back({ n.path, i, t });
            }
        for (size_t j = 0; j < n.kids.size(); ++j) walk(stackedKid(n, n.stack, j));
    };
    walk(root_);
    if (!select_.on) return;
    const size_t a = orderOf(select_.anchor), f = orderOf(select_.focus);
    if (a == std::string::npos || f == std::string::npos) {
        dropSelection();
        menu_.close();   // (its Copy was this selection's)
        return;
    }
    select_.anchor.offset = std::min(select_.anchor.offset, order_[a].text->prepared.units());
    select_.focus.offset = std::min(select_.focus.offset, order_[f].text->prepared.units());
}

size_t Core::orderOf(const TextPoint& t) const
{
    const auto it = orderOf_.find(wrapKey(t.path, t.layer));
    return it == orderOf_.end() ? std::string::npos : it->second;
}

bool Core::before(const TextPoint& a, const TextPoint& b) const
{
    const size_t ia = orderOf(a), ib = orderOf(b);
    return ia != ib ? ia < ib : a.offset < b.offset;
}

std::pair<Core::TextPoint, Core::TextPoint> Core::selectionSpan() const
{ return before(select_.focus, select_.anchor) ? std::pair{ select_.focus, select_.anchor } : std::pair{ select_.anchor, select_.focus }; }

// (the units of a layer's text the selection covers: [a, b), none empty)
std::optional<std::pair<uint32_t, uint32_t>> Core::selectedIn(const std::string& path, size_t layer, uint32_t units) const
{
    if (!select_.on) return std::nullopt;
    const auto [start, end] = selectionSpan();
    const auto it = orderOf_.find(wrapKey(path, layer));
    const size_t si = orderOf(start), ei = orderOf(end);
    if (it == orderOf_.end() || si == std::string::npos || ei == std::string::npos || it->second < si || it->second > ei) return std::nullopt;
    const uint32_t a = it->second == si ? std::min(start.offset, units) : 0, b = it->second == ei ? std::min(end.offset, units) : units;
    if (a >= b) return std::nullopt;
    return std::pair{ a, b };
}

uint64_t Core::selectionKey(const std::string& path, size_t layer) const
{
    const auto it = paragraphs_.find(wrapKey(path, layer));
    const auto part = it == paragraphs_.end() ? std::nullopt : selectedIn(path, layer, it->second.prepared.units());
    return part ? hashMix(hashMix(kHashSeed, part->first), part->second) : 0;
}

// (the caret stop nearest a point in a selectable layer's text: on the line under it - the first above the lines, the last
// below them -, by TextLayout.h's stops, as the multi-line editor places its caret; the layer moved with its node since drawn)
uint32_t Core::offsetAt(const PreparedText& t, const Node& n, float x, float y) const
{
    const auto& lines = t.prepared.lines();
    if (!t.placed()) return 0;
    const float dx = n.r.x - t.nodeX, dy = n.r.y - t.nodeY;
    // (the last line that starts at or above y; the first for a y above them all)
    const auto below = std::upper_bound(t.lineTops.begin() + 1, t.lineTops.end() - 1, y - dy - t.top);
    const size_t li = (size_t)(below - t.lineTops.begin()) - 1;
    const typeset::Line& l = lines[li];
    const uint32_t unit = t.prepared.unitOf(l.para);
    return unit + typeset::stopsOf(t.prepared.paragraph(l.para), l, unit).nearest(x - dx - t.lineX[li]);
}

bool Core::overText(const PreparedText& t, const Node& n, uint32_t a, uint32_t b, float x, float y) const
{
    if (!t.placed()) return false;
    const float dx = n.r.x - t.nodeX, dy = n.r.y - t.nodeY;
    const auto& lines = t.prepared.lines();
    for (size_t li = 0; li < lines.size(); ++li) {
        const typeset::Line& l = lines[li];
        const uint32_t next = li + 1 < lines.size() ? lines[li + 1].start : t.prepared.units() + 1, unit = t.prepared.unitOf(l.para);
        if (a >= next || b <= l.start) continue;
        const auto [x0, x1] = lineSpan(typeset::stopsOf(t.prepared.paragraph(l.para), l, unit), l, unit, next, a, b);
        if (Rect{ t.lineX[li] + dx + x0, t.top + dy + t.lineTops[li], x1 - x0, t.lineTops[li + 1] - t.lineTops[li] }.contains(x, y)) return true;
    }
    return false;
}

// (a selectable layer of an instance whose box holds a point - the topmost -, and the place there)
std::optional<Core::TextPoint> Core::textIn(const Node& n, float x, float y) const
{
    const auto layers = n.def->find("layers");
    if (layers == n.def->end() || !layers->is_array()) return std::nullopt;
    for (size_t i = layers->size(); i-- > 0;)
        if (const PreparedText* t = selectableText(n, i)) {
            const Rect box{ t->box.x + n.r.x - t->nodeX, t->box.y + n.r.y - t->nodeY, t->box.w, t->box.h };
            if (box.contains(x, y)) return TextPoint{ n.path, i, offsetAt(*t, n, x, y) };
        }
    return std::nullopt;
}

// (the instance under a point and those above it, up to the first that takes a press itself - a control, whose text is
// its own -: the first selectable layer there)
std::optional<Core::TextPoint> Core::textUnder(float x, float y) const
{
    for (const Node* n = at(x, y); n; n = above(*n)) {
        if (ownsInput(*n)) return std::nullopt;
        if (const auto t = textIn(*n, x, y)) return t;
    }
    return std::nullopt;
}

// (a drag's place: in the selectable layer under the pointer; elsewhere in the last one in drawing order whose box starts
// above it - at its end when the pointer is below that box -, or the first one's start)
Core::TextPoint Core::textNear(float x, float y)
{
    if (const auto t = textUnder(x, y)) return *t;
    const Selectable* last = nullptr;
    const Node* lastNode = nullptr;
    for (const Selectable& s : selectables())
        if (const Node* n = nodeAt(s.path); n && s.text->box.y + n->r.y - s.text->nodeY <= y) {
            last = &s;
            lastNode = n;
        }
    if (!last) return order_.empty() ? select_.focus : TextPoint{ order_.front().path, order_.front().layer, 0 };
    const PreparedText& t = *last->text;
    if (y >= t.box.y + lastNode->r.y - t.nodeY + t.box.h) return { last->path, last->layer, t.prepared.units() };
    return { last->path, last->layer, offsetAt(t, *lastNode, x, y) };
}

// (where a place is drawn: its x on its line, and the line's bottom - the keyboard's menu opens there)
std::optional<std::pair<float, float>> Core::placeOf(const TextPoint& p) const
{
    const Node* n = nodeAt(p.path);
    const PreparedText* t = n ? selectableText(*n, p.layer) : nullptr;
    if (!t) return std::nullopt;
    if (!t->placed()) return std::pair{ t->box.x + n->r.x - t->nodeX, t->box.y + n->r.y - t->nodeY + t->box.h };
    const auto& lines = t->prepared.lines();
    const auto it = std::upper_bound(lines.begin(), lines.end(), p.offset, [](uint32_t u, const typeset::Line& l) { return u < l.start; });
    const size_t li = it == lines.begin() ? 0 : (size_t)(it - lines.begin()) - 1;
    const uint32_t unit = t->prepared.unitOf(lines[li].para);
    const float x = t->lineX[li] + n->r.x - t->nodeX + typeset::stopsOf(t->prepared.paragraph(lines[li].para), lines[li], unit).x(std::max(p.offset, unit) - unit);
    return std::pair{ x, t->top + n->r.y - t->nodeY + t->lineTops[li + 1] };
}

// (the selection from anchor to focus - none while they meet -, and the instances it covers, drawn again with it)
void Core::setSelection(TextPoint anchor, TextPoint focus)
{
    select_.on = !(anchor == focus);
    select_.anchor = std::move(anchor);
    select_.focus = std::move(focus);
    selectedPaths_.clear();
    if (!select_.on) return;
    const auto& list = selectables();
    const auto [start, end] = selectionSpan();
    for (size_t i = orderOf(start), last = orderOf(end); i <= last && i < list.size(); ++i) selectedPaths_.insert(list[i].path);
}

void Core::dropSelection()
{
    select_.on = false;
    select_.anchor = select_.focus = {};
    selectedPaths_.clear();
}

// (what a copy puts between two layers' parts, by their cells: a tab within a table's row, a line feed between its rows,
// else a blank line, as between paragraphs)
static const char* betweenParts(const json& before, const json& after)
{
    if (before.is_null() || after.is_null() || before["table"] != after["table"]) return "\n\n";
    return before["row"] == after["row"] ? "\t" : "\n";
}

std::string Core::selectionText()
{
    const auto& list = selectables();
    if (!select_.on) return {};
    const auto [start, end] = selectionSpan();
    std::string out;
    const json* before = nullptr;   // (the cell of the part before: none yet)
    for (size_t i = orderOf(start), first = i, last = orderOf(end); i <= last && i < list.size(); ++i) {
        const PreparedText& t = *list[i].text;
        const auto part = selectedIn(list[i].path, list[i].layer, t.prepared.units());
        // (a cell within the selection gives its part even empty: its row keeps its columns)
        if (!part && !(i > first && i < last && !t.cell.is_null() && t.prepared.units() == 0)) continue;
        if (before) out += betweenParts(*before, t.cell);
        if (part) out += t.prepared.text(part->first, part->second);
        before = &t.cell;
    }
    return out;
}

// (a press on selectable text: the selection begun there - with Shift, the one there is extended to it -, a word for a
// double click, the layer for a triple; a plain press held back from the parts. Elsewhere, the selection cleared)
bool Core::selectionPress(float x, float y)
{
    const auto at = textUnder(x, y);
    if (!at) {
        if (select_.on) dropSelection();
        return false;
    }
    select_.dragging = true;
    select_.moved = false;
    select_.pressX = x;
    select_.pressY = y;
    if (shiftHeld && select_.on) {
        select_.held = false;
        setSelection(select_.anchor, *at);
        return true;
    }
    selectionClicks(x, y, *at);
    return true;
}

void Core::selectionClicks(float x, float y, const TextPoint& at)
{
    const bool soon = now_ - select_.clickAt < kClickMs && std::abs(x - select_.clickX) <= kClickNear && std::abs(y - select_.clickY) <= kClickNear;
    select_.clicks = soon ? select_.clicks % 3 + 1 : 1;
    select_.clickAt = now_;
    select_.clickX = x;
    select_.clickY = y;
    select_.held = select_.clicks == 1;
    const Node* n = nodeAt(at.path);
    const PreparedText* t = n ? selectableText(*n, at.layer) : nullptr;
    if (select_.clicks == 1 || !t) return setSelection(at, at);
    const auto [a, b] = select_.clicks == 2 ? t->prepared.wordAt(at.offset) : std::pair{ 0u, t->prepared.units() };
    setSelection({ at.path, at.layer, a }, { at.path, at.layer, b });
}

// (a drag from a press on text: the focus where the pointer is, in drawing order - a scroller scrolled toward it first)
bool Core::selectionDrag(float x, float y)
{
    if (!select_.moved && std::abs(x - select_.pressX) + std::abs(y - select_.pressY) <= kDragSlop) return false;
    select_.moved = true;
    select_.held = false;
    autoScroll(x, y);
    const TextPoint was = select_.focus;
    setSelection(select_.anchor, textNear(x, y));
    return !(select_.focus == was);
}

std::optional<bool> Core::selectionRelease()
{
    select_.dragging = false;
    if (!std::exchange(select_.held, false)) return true;
    dropSelection();   // (a plain click: nothing selected, and the press it held back the parts' now)
    if (pressAt(select_.pressX, select_.pressY)) return std::nullopt;
    return true;
}

// (a drag past the edge of a scroller the anchor's text is in: it scrolled by as far past, the innermost that can)
void Core::autoScroll(float x, float y)
{
    for (const Node* p = nodeAt(select_.anchor.path); p; p = above(*p)) {
        const json ws = p->def->value("wheelScroll", json());
        if (!ws.is_object() || p->z <= 0) continue;
        const float down = y < p->r.y ? y - p->r.y : y > p->r.y + p->r.h ? y - p->r.y - p->r.h : 0;
        const float across = x < p->r.x ? x - p->r.x : x > p->r.x + p->r.w ? x - p->r.x - p->r.w : 0;
        bool moved = down != 0 && scrollOn(*p, ws, true, down / p->z);
        moved = (across != 0 && scrollOn(*p, ws, false, across / p->z)) || moved;
        if (moved) return;
    }
}

// (a key no part took: Ctrl or Command with A selects all the root's selectable text, with C copies; Escape clears; the
// menu key or Shift+F10 opens the menu at the selection's focus)
bool Core::selectionKey(const KeyEvent& e, bool ctrl)
{
    if (ctrl && !e.alt && keyIs(e, 'A', "A")) return selectAllText();
    if (ctrl && !e.alt && keyIs(e, 'C', "C")) return copySelectionText();
    if (!select_.on || ctrl || e.alt) return false;
    if (keyIs(e, 0x1B, "Escape")) {
        dropSelection();
        return true;
    }
    if (!keyIs(e, 0x5D, "ContextMenu") && !(e.shift && keyIs(e, 0x79, "F10"))) return false;
    const auto at = placeOf(select_.focus);
    return at && openTextMenu(at->first, at->second, select_.focus.path);
}

// (a key no part took, as a listbox gives it to its active option - ARIA's aria-activedescendant: on the focused part, the
// menu key or Shift+F10 opens the context menu of the shown descendant whose aria "selected" holds and that has one, at
// its centre; F2 edits the input of the selected one that has one - a rename, as F2 is in Finder's and Explorer's lists)
bool Core::selectedOptionKey(const KeyEvent& e, bool ctrl)
{
    const bool opensMenu = keyIs(e, 0x5D, "ContextMenu") || (e.shift && keyIs(e, 0x79, "F10"));
    const bool renames = !e.shift && keyIs(e, 0x71, "F2");
    if (ctrl || e.alt || !(opensMenu || renames) || !focusSet_) return false;
    const Node* focused = nodeAt(focus_);
    if (!focused) return false;
    if (opensMenu) {
        const Node* o = selectedOption(*focused, [&](const Node& k) { return script_->has(k.scriptKey, "context"); });
        return o && contextMenu(o->r.x + o->r.w / 2, o->r.y + o->r.h / 2, now_);
    }
    const Node* o = selectedOption(*focused, [&](const Node& k) { return editableInputOf(k).n != nullptr; });
    if (!o) return false;
    editRequested(*o, true);
    return true;
}

// (the first shown descendant, in drawing order, whose aria "selected" holds and that `takes` accepts)
const Core::Node* Core::selectedOption(const Node& n, const std::function<bool(const Node&)>& takes) const
{
    for (const Node& k : n.kids) {
        if (k.hidden) continue;
        const auto aria = k.def->find("aria");
        if (aria != k.def->end() && aria->is_object() && textOf(k, aria->value("selected", json())) == "true" && takes(k)) return &k;
        if (const Node* deeper = selectedOption(k, takes)) return deeper;
    }
    return nullptr;
}

bool Core::selectAllText()
{
    const auto& list = selectables();
    if (list.empty()) return false;
    setSelection({ list.front().path, list.front().layer, 0 }, { list.back().path, list.back().layer, list.back().text->prepared.units() });
    return true;
}

bool Core::copySelectionText()
{
    if (!select_.on) return false;
    if (clipboardSet) clipboardSet(selectionText());   // (the host's copy: interface.md's clipboard)
    return true;
}

// (as textUnder, for a view that asks for the word under a secondary press - "contextSelects": "word", on the text's
// instance or one above it -: a part with "textThrough", a link laid over its words, is not in the way)
std::optional<Core::TextPoint> Core::wordTextUnder(float x, float y) const
{
    for (const Node* n = at(x, y); n; n = above(*n)) {
        if (ownsInput(*n) && !flag(*n->def, "textThrough")) return std::nullopt;
        const auto t = textIn(*n, x, y);
        if (!t) continue;
        for (const Node* o = n; o; o = above(*o))
            if (o->def->value("contextSelects", std::string()) == "word") return t;
        return std::nullopt;
    }
    return std::nullopt;
}

// (the word drawn under the point selected, as a double click selects it - unless the selection is there already; on no
// word, the selection as it was)
void Core::selectWordUnder(const TextPoint& t, float x, float y)
{
    const Node* n = nodeAt(t.path);
    const PreparedText* text = n ? selectableText(*n, t.layer) : nullptr;
    if (!text) return;
    const auto [a, b] = text->prepared.wordAt(t.offset);
    if (a >= b || !overText(*text, *n, a, b, x, y)) return;
    if (const auto part = selectedIn(t.path, t.layer, text->prepared.units()); part && overText(*text, *n, part->first, part->second, x, y)) return;
    setSelection({ t.path, t.layer, a }, { t.path, t.layer, b });
}

// (a secondary press on selectable text: the runtime's menu over it - Copy enabled on the selection; elsewhere on the text
// the selection cleared first, Copy disabled. Elsewhere, nothing: the press is the parts', as before. In a view that
// asks for the word: the word under the press selected - an edit under way done first -, and nothing cleared)
bool Core::textMenuAt(float x, float y)
{
    if (const auto t = wordTextUnder(x, y)) {
        if (edit_.active) endEdit(true);
        selectWordUnder(*t, x, y);
        return openTextMenu(x, y, t->path);
    }
    const auto t = edit_.active ? std::nullopt : textUnder(x, y);
    if (!t) return false;
    if (const auto [start, end] = selectionSpan(); select_.on && (before(*t, start) || !before(*t, end))) dropSelection();
    return openTextMenu(x, y, t->path);
}

// (the menu over text: Copy - while something is selected -, Select All, then the items the instance's components and
// those above them add, each group after a separator; at the pointer, in the window, in the theme's look)
bool Core::openTextMenu(float x, float y, const std::string& path)
{
    const std::string platform(stringAt(hostEnv, "platform"));
    const menu::Item separator{ {}, {}, {}, false, true };
    std::vector<menu::Item> items{ { "Copy", menu::shortcutLabel('C', platform), "copy", select_.on, false },
                                   separator,
                                   { "Select All", menu::shortcutLabel('A', platform), "selectAll", true, false } };
    for (const Node* n = nodeAt(path); n; n = above(*n)) {
        const std::vector<menu::Item> more = menu::itemsOf(n->def->value("contextItems", json()), "command", select_.on);
        if (more.empty()) continue;
        items.push_back(separator);
        items.insert(items.end(), more.begin(), more.end());
    }
    openMenu(std::move(items), x, y, path, false);
    return true;
}

// (a part's $menu - [{ id, label, shortcut?, enabled?, separator? }] - drawn as the text menu is: at the pointer while it
// is in the window, else at the part's centre - a key's menu)
void Core::openPartMenu(const json& items, const Node& n)
{
    const bool atPointer = area_.contains(pointerX_, pointerY_);
    openMenu(menu::itemsOf(items, "id"), atPointer ? pointerX_ : n.r.x + n.r.w / 2, atPointer ? pointerY_ : n.r.y + n.r.h / 2, n.path, true);
}

// (the menu opened at (x, y) in the window, in the theme's look, its rows sized by the core's measure; answers: its pick
// goes to path's menu(s, id), else it is a command)
void Core::openMenu(std::vector<menu::Item> items, float x, float y, const std::string& path, bool answers)
{
    FallbackMeasure fallback;
    OutlineMeasure M(measure ? *measure : fallback, outlines.get());
    M.style(nullptr);
    const auto width = [&](const std::string& s, float size) {
        float w = 0;
        for (const wchar_t ch : wide(s)) w += M.ink(std::wstring_view(&ch, 1), size, false).advance;
        return w;
    };
    // (a swatch written as a reference, "{a.b}": that token's colour, the theme's)
    for (menu::Item& item : items)
        if (ooidget_ui::isWholeReference(item.swatch))
            if (const auto t = tokens.find(item.swatch.substr(1, item.swatch.size() - 2)); t != tokens.end() && t->is_string()) item.swatch = t->get<std::string>();
    menu_.open(std::move(items), x, y, area_, root_.z, menu::lookOf(tokens, flag(hostEnv, "dark")), width, path);
    menuPressed_ = false;
    menuAnswers_ = answers;
}

// (a press while the menu is open: on it, its row's - chosen when released there -; elsewhere, the menu closed and nothing
// else pressed)
bool Core::menuPointerDown(float x, float y)
{
    if (!menu_.box().contains(x, y)) {
        menu_.close();
        return true;
    }
    menuPressed_ = true;
    menu_.hover(x, y);
    return true;
}

bool Core::menuPointerUp(float x, float y)
{
    if (!std::exchange(menuPressed_, false)) return false;
    menu_.hover(x, y);
    if (menu_.rowAt(x, y) >= 0) chooseMenuItem();
    return true;
}

// (a key while the menu is open: Up and Down move through the items that can be chosen, Enter or Space chooses one, Escape
// or Tab closes it; another key closes it and goes on - false)
bool Core::menuKey(const KeyEvent& e)
{
    if (modifierKey(e.vk)) return true;
    if (keyIs(e, 0x28, "ArrowDown") || keyIs(e, 0x26, "ArrowUp")) {
        menu_.step(keyIs(e, 0x28, "ArrowDown") ? 1 : -1);
        return true;
    }
    if (keyIs(e, 0x0D, "Enter") || keyIs(e, 0x20, " ")) {
        if (menu_.active()) chooseMenuItem();
        return true;
    }
    if ((keyIs(e, 0x25, "ArrowLeft") || keyIs(e, 0x27, "ArrowRight")) && menu_.along(keyIs(e, 0x27, "ArrowRight") ? 1 : -1)) return true;
    menu_.close();
    return keyIs(e, 0x1B, "Escape") || keyIs(e, 0x09, "Tab");
}

// (the active item done, the menu closed: copy and select all the runtime's, any other a command to the host with the
// selected text - a component's item)
void Core::chooseMenuItem()
{
    const menu::Item item = *menu_.active();
    menu_.close();
    if (menuAnswers_) menuChosen(menu_.from(), item.command, now_);   // (a part's $menu: its menu(s, id))
    else if (item.command == "copy") copySelectionText();
    else if (item.command == "selectAll") selectAllText();
    else emitCommand({ { "method", item.command }, { "params", { { "text", selectionText() } } }, { "from", menu_.from() } });
}

// (the menu's drawing: its layers - shapes as any shape layer is drawn, texts as text ops - in its box, over everything)
DrawNode Core::menuNode()
{
    DrawNode d;
    d.path = "#menu";
    d.rect = menu_.box();
    d.zoom = menu_.zoom();
    auto ops = std::make_shared<DrawOps>();
    const float z = d.zoom;
    size_t index = 0;
    for (const auto& [l, text] : menu_.layers()) {
        const json& b = l["box"];
        const Rect box{ d.rect.x + b[0].get<float>() * z, d.rect.y + b[1].get<float>() * z, b[2].get<float>() * z, b[3].get<float>() * z };
        DrawOp head;
        head.rect = box;
        head.layerIndex = index++;
        head.layer = l;
        if (text.empty()) {
            evalShape({}, d.path, z, head.layerIndex, l, box, json::object(), ShapeOp{}, std::move(head), *ops);
            continue;
        }
        TextOp t;
        t.box = box;
        t.text = wide(text);
        t.size = l.value("size", 13.f) * z;
        t.ink = colourOf(l.value("color", json()), defaultTextInk);
        t.align = stringAt(l, "align") == "right" ? TextOp::Align::Right : TextOp::Align::Left;
        t.opacity = l.value("opacity", 1.f);
        head.as = std::move(t);
        ops->push_back(std::move(head));
    }
    DrawSegment seg;
    seg.count = ops->size();
    seg.ops = std::move(ops);
    d.body = std::make_shared<const DrawSegments>(DrawSegments{ std::move(seg) });
    return d;
}

// --- the draw list as the spec's JSON ------------------------------------------------------------------------------
namespace {
json rectIn(const Rect& r, const DrawNode& n) { return json::array({ (r.x - n.rect.x) / n.zoom, (r.y - n.rect.y) / n.zoom, r.w / n.zoom, r.h / n.zoom }); }
json nodeJson(const DrawNode& n, const Rect* parent, float parentZoom, const std::string& component);

// A node's ops as they are written: its body's, then its live text's. A computed fragment drawn in two parts - its drawing in
// the body, its text live over it, never in a picture (ClearType) - is written as the one op it is, its texts in its drawing's
// op: the draw list is the same frame after frame, whatever the core keeps in pictures
struct OpsOut {
    const DrawNode& n;
    json& out;
    std::map<size_t, const SvgOp*> liveTexts;   // (each such fragment's live text, by its layer)
    std::set<size_t> joined;   // (the layers whose live text is written in their drawing's op)
};
const SvgOp* computedFragment(const DrawOp& op)
{
    const auto* v = std::get_if<SvgOp>(&op.as);
    return v && v->computed ? v : nullptr;
}

// (a text's colour as drawn: its own, or layers.md's default)
json textColour(const json& c) { return c.is_string() && !c.get_ref<const std::string&>().empty() ? c : json(defaultTextColour); }
// (its weight as drawn: its own, else a bold one's, else normal)
json textWeight(const json& l)
{
    if (const auto w = l.find("weight"); w != l.end() && w->is_number() && w->get<double>() != 0) return *w;
    return flag(l, "bold") ? boldWeight : normalWeight;
}
// (its line's place across its box: layers.md's three, any other the middle)
json textValign(const json& l)
{
    const json v = l.value("valign", json());
    return v == "top" || v == "bottom" ? v : json("middle");
}
// (what a text op and a runs op share: the layer's font, clip, colour, alignment - from the side alignBy gives, when it gives
// none -, weight and opacity, each as drawn)
json textCommon(json o, const json& l, const char* alignBy)
{
    for (const auto& [k, key] : { std::pair{ "font", "font" }, std::pair{ "fontFile", "fontFile" } }) o[k] = l.value(key, json());
    if (flag(l, "clip")) o["clip"] = true;
    if (flag(l, "italic")) o["italic"] = true;
    o["color"] = textColour(l.value("color", json()));
    o["align"] = l.value("align", json(alignBy));
    o["valign"] = textValign(l);
    o["weight"] = textWeight(l);
    o["opacity"] = layerOpacity(l);
    return o;
}
json textJson(const TextOp& t, const json& l, const DrawNode& n)
{
    json o = textCommon({ { "op", "text" }, { "rect", rectIn(t.box, n) }, { "text", narrow(t.text) }, { "size", t.size / n.zoom } }, l, "left");
    o["wrap"] = t.wrap;
    o["valign"] = t.valign == TextOp::VAlign::Top ? "top" : t.valign == TextOp::VAlign::Bottom ? "bottom" : "middle";   // (as drawn: a wrapped text's default the top)
    return o;
}
// (a runs op's runs: each its style, its colour as drawn, and its text - its glyphs', as UTF-8; a paragraph's, its spans'
// texts as evaluated, its lines indexing them)
json runsJson(const RunsOp& r)
{
    if (!r.lines.empty()) {
        json runs = json::array();
        for (size_t k = 0; k < r.styles.size(); ++k) {
            json st = r.styles[k];
            st["text"] = k < r.texts.size() ? r.texts[k] : std::string();
            st["color"] = textColour(st.value("color", json()));
            runs.push_back(std::move(st));
        }
        return runs;
    }
    std::vector<std::wstring> texts(r.styles.size());
    for (size_t i = 0; i < r.glyphs.size(); ++i) {
        const auto& g = r.glyphs[i];
        if (g.run >= texts.size()) continue;
        if (i && g.baseline != r.glyphs[i - 1].baseline) texts[g.run] += L'\n';   // (a multi-line input's next line)
        texts[g.run] += g.ch;
    }
    json runs = json::array();
    for (size_t k = 0; k < r.styles.size(); ++k) {
        json st = r.styles[k];
        st["text"] = narrow(texts[k]);
        st["color"] = textColour(st.value("color", json()));
        runs.push_back(std::move(st));
    }
    return runs;
}
// (a runs op's fills, drawn before its glyphs: a selection's lines, an edit's selection and caret)
json fillsJson(const RunsOp& r, const DrawNode& n)
{
    json fills = json::array();
    for (const RunsOp::Fill& f : r.fills) {
        char colour[8];
        std::snprintf(colour, sizeof colour, "#%06x", (unsigned)(f.rgb & 0xffffff));
        fills.push_back({ { "rect", rectIn(f.r, n) }, { "color", colour }, { "alpha", f.alpha }, { "radius", f.radius / n.zoom } });
    }
    return fills;
}
// (runs are centred in their box when the layer gives no alignment, as evalRuns places them; a multi-line input's and a
// paragraph's lines at the left, layers.md's Text - a paragraph's from the top, with its lines)
json runsOpJson(const DrawOp& op, const RunsOp& r, const DrawNode& n)
{
    const bool paragraph = !r.lines.empty();
    const std::string align(paragraph ? paragraphAlign(op.layer) : wrapsInput(op.layer) ? "left" : "center");
    json o = textCommon({ { "op", "runs" }, { "rect", rectIn(op.rect, n) }, { "runs", runsJson(r) }, { "size", op.layer.value("size", json(12)) } }, op.layer, align.c_str());
    if (!r.fills.empty()) o["fills"] = fillsJson(r, n);
    if (!paragraph) return o;
    o["valign"] = paragraphValign(op.layer);   // (as drawn: from the top by default)
    json lines = json::array();
    for (const auto& l : r.lines)
        lines.push_back(
            { { "start", l.start }, { "end", l.end }, { "x", (l.x - n.rect.x) / n.zoom }, { "baseline", (l.baseline - n.rect.y) / n.zoom }, { "delta", l.delta / n.zoom }, { "hyphen", l.hyphen } });
    o["lines"] = std::move(lines);
    return o;
}

json shapeJson(const ShapeOp& s, const json& l, const DrawNode& n)
{
    namespace corners = ooidget_ui::corners;
    json o = { { "op", "shape" },
               { "rect", rectIn(s.box, n) },
               { "shape", l.value("shape", std::string("rect")) },
               { "radius", l.value("radius", json(0)) },
               { "corner", corners::nameOf(corners::kindOf(l)) },
               { "smoothing", corners::smoothingOf(l) },
               { "effects", s.effects },
               { "opacity", s.opacity } };
    if (l.contains("d")) o["d"] = l["d"];
    if (s.turn != 0) o["rotate"] = s.turn;
    if (s.clipped) o["clip"] = rectIn(s.clip, n);
    if (s.hairline) o["snap"] = "hairline";
    return o;
}
json svgTexts(const std::vector<SvgOp::Text>& texts)
{
    json ts = json::array();
    for (const auto& t : texts)
        ts.push_back({ { "x", t.x },
                       { "y", t.y },
                       { "size", t.size },
                       { "fill", t.fill },
                       { "alpha", t.alpha },
                       { "anchor", t.anchor },
                       { "family", t.family },
                       { "content", t.content },
                       { "weight", t.weight },
                       { "spacing", t.spacing },
                       { "joined", t.joined } });
    return ts;
}
// (an SVG op: a computed fragment's live text joined to its drawing)
json svgJson(const DrawOp& op, const SvgOp& v, OpsOut& o)
{
    json j = { { "op", "svg" }, { "rect", rectIn(op.rect, o.n) }, { "svg", v.doc }, { "opacity", v.opacity } };
    const SvgOp* texts = &v;
    if (const auto live = v.computed ? o.liveTexts.find(op.layerIndex) : o.liveTexts.end(); live != o.liveTexts.end()) {
        texts = live->second;
        o.joined.insert(op.layerIndex);
    }
    if (!texts->texts.empty()) j["texts"] = svgTexts(texts->texts);
    if (v.hairline) j["snap"] = "hairline";
    return j;
}
json hostJson(const DrawOp& op, const HostOp& h, const DrawNode& n)
{
    json o = { { "op", "host" }, { "rect", rectIn(op.rect, n) }, { "kind", h.kind }, { "name", h.name }, { "layer", op.layer }, { "state", h.state ? *h.state : json() } };
    if (h.kind == "paint") o["source"] = h.source;   // (its painter's program: the document's painters entry)
    return o;
}
// (one op as the spec's JSON, by its kind)
void opJson(const DrawOp& op, OpsOut& o)
{
    const json& l = op.layer;
    const DrawNode& n = o.n;
    if (const auto* s = std::get_if<ShapeOp>(&op.as)) o.out.push_back(shapeJson(*s, l, n));
    else if (const auto* t = std::get_if<TextOp>(&op.as)) o.out.push_back(textJson(*t, l, n));
    else if (const auto* r = std::get_if<RunsOp>(&op.as)) o.out.push_back(runsOpJson(op, *r, n));
    else if (const auto* i = std::get_if<ImageOp>(&op.as))
        o.out.push_back({ { "op", "image" },
                          { "rect", rectIn(op.rect, n) },
                          { "name", i->name },
                          { "frame", i->frame },
                          { "frames", i->frames },
                          { "opacity", i->opacity },
                          { "fit", i->fit },
                          { "radius", i->radius } });
    else if (const auto* v = std::get_if<SvgOp>(&op.as)) o.out.push_back(svgJson(op, *v, o));
    else if (const auto* h = std::get_if<HostOp>(&op.as)) o.out.push_back(hostJson(op, *h, n));
    else if (const auto* g = std::get_if<GroupOp>(&op.as)) o.out.push_back(nodeJson(*g->node, &n.rect, n.zoom, g->component));
}
// (each op, its layer's blend mode on it when not normal - a group's over its instance's; a fragment's live text left out
// where its drawing's op has it)
void opsOf(const DrawOps& ops, OpsOut& o)
{
    for (const auto& op : ops) {
        if (computedFragment(op) && o.joined.count(op.layerIndex)) continue;
        const size_t from = o.out.size();
        opJson(op, o);
        if (op.blend)
            for (size_t k = from; k < o.out.size(); ++k) o.out[k]["blend"] = ooidget_ui::blend::nameOf((ooidget_ui::blend::Mode)op.blend);
    }
}
json nodeJson(const DrawNode& n, const Rect* parent, float parentZoom, const std::string& component)
{
    json ops = json::array();
    OpsOut o{ n, ops, {}, {} };
    for (const auto& s : n.text)
        if (s.ops)
            for (const auto& op : *s.ops)
                if (const SvgOp* v = computedFragment(op)) o.liveTexts[op.layerIndex] = v;
    if (n.body)
        for (const auto& s : *n.body)
            if (s.ops) opsOf(*s.ops, o);
    for (const auto& s : n.text)
        if (s.ops) opsOf(*s.ops, o);
    for (const auto& k : n.kids) ops.push_back(nodeJson(k, &n.rect, n.zoom, {}));
    if (!parent) return ops;
    return { { "op", "group" },
             { "rect", json::array({ (n.rect.x - parent->x) / parentZoom, (n.rect.y - parent->y) / parentZoom, n.rect.w / parentZoom, n.rect.h / parentZoom }) },
             { "scale", n.zoom / parentZoom },
             { "component", component },
             { "path", n.path },
             { "clip", n.clip },
             { "opacity", n.opacity },
             { "blend", ooidget_ui::blend::nameOf((ooidget_ui::blend::Mode)n.blend) },
             { "isolated", n.isolated },
             { "ops", std::move(ops) } };
}
}

json toJson(const DrawNode& node) { return nodeJson(node, nullptr, 1, {}); }

// (the root's ops, then each overlay's group over them; the root's box in the area, in the host's units, and its zoom)
json toJson(const Frame& f)
{
    json ops = json::array(), rect = json::array({ 0, 0, 0, 0 });
    float zoom = 1;
    if (!f.roots.empty()) {
        const DrawNode& root = f.roots.front();
        ops = toJson(root);
        rect = json::array({ root.rect.x, root.rect.y, root.rect.w, root.rect.h });
        zoom = root.zoom;
    }
    for (size_t k = 1; k < f.roots.size(); ++k) ops.push_back(nodeJson(f.roots[k], &f.roots.front().rect, f.roots.front().zoom, {}));
    return { { "spec", drawListSpec }, { "rect", std::move(rect) }, { "zoom", zoom }, { "ops", std::move(ops) }, { "skipped", json::array() }, { "animating", f.animating } };
}

}
