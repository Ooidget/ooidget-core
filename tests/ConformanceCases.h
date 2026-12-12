#pragma once
// The spec's conformance cases against the C++ core, headless: "" when a case passes, else what it gave. The same code on
// native (Conformance_test.cpp) and on wasm (wasm/Conformance.cpp), so that their results can be compared case by case.
#include "Bundle.h"
#include "Core.h"
#include "CoreDetail.h"
#include "ExprTokens.h"
#include "Extensions.h"
#include "Motion.h"
#include "TokenResolve.h"
#include "Values.h"
#include "TextLayout.h"
#include "WidgetScript.h"
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace ooidget_conformance {
using ooidget::Core;
using json = nlohmann::json;

// the suite's subset rule, numbers within its 1e-9
inline bool matches(const json& e, const json& a, double within = 1e-9)
{
    if (e.is_object()) {
        if (!a.is_object()) return false;
        for (const auto& [k, v] : e.items())
            if (!a.contains(k) || !matches(v, a[k], within)) return false;
        return true;
    }
    if (e.is_array()) {
        if (!a.is_array() || a.size() != e.size()) return false;
        for (size_t i = 0; i < e.size(); ++i)
            if (!matches(e[i], a[i], within)) return false;
        return true;
    }
    if (e.is_number() && a.is_number()) return std::abs(e.get<double>() - a.get<double>()) < within;
    return e == a;
}
inline std::string runExpr(const json& c)
{
    const json none = json::object(), s = c.value("s", none), u = c.value("ui", none), env = c.value("env", none);
    const std::string src = ooidget_ui::exprtokens::expand(c["src"].get<std::string>());
    const bool wantError = c.value("error", false);
    if (const auto f = ooidget_ui::wexpr::cached(src); f && env.empty() && !wantError) {
        const json got = (*f)(ooidget_ui::wexpr::Scope{ &s, &u, nullptr }).toJson();
        return matches(c["expect"], got) ? std::string() : "compiled form gave " + got.dump();
    }
    ooidget_ui::Script sc;
    std::string unparsed;
    sc.setGlobal("env", env.dump());   // (token() reads env.tokens, a global, as the core's scripts have it)
    const std::string f = sc.function("s, ui, env", src, &unparsed);   // (an expression or a block, as the core's layers have them)
    if (!unparsed.empty()) return wantError ? std::string() : unparsed;
    if (!sc.load("t", "({ f: " + f + " })")) return wantError ? std::string() : "did not load: " + sc.lastError;
    const std::string r = sc.call("t", "f", json::array({ s, u, env }).dump());
    if (wantError) return r.empty() ? std::string() : "should fail, gave " + r;
    if (r.empty() && !sc.lastError.empty()) return "failed: " + sc.lastError;
    const json got = json::parse(r.empty() ? "null" : r, nullptr, false);
    return matches(c["expect"], got) ? std::string() : "gave " + got.dump();
}
inline std::string runPresence(const json& c)
{
    ooidget_ui::motion::Presence p;
    json got = json::array();
    for (const auto& st : c["steps"]) {
        bool moving = false;
        const double v = ooidget_ui::motion::presenceStep(p, st[1].get<bool>(), st[0].get<double>(), moving);
        got.push_back({ std::round(v * 1e6) / 1e6, moving });
    }
    return matches(c["expect"], got) ? std::string() : "gave " + got.dump();
}
inline std::string runFrame(const json& c)
{
    const auto b = ooidget::detail::frameBox(c["frame"], c["parent"][0].get<double>(), c["parent"][1].get<double>(), [](const json& v) { return v.is_number() ? v.get<double>() : 0.0; });
    const json got = b;
    return matches(c["expect"], got) ? std::string() : "gave " + got.dump();
}
// layoutBoxes itself, in double at the suite's tolerance; then the same container and its items as components, their boxes
// read from the tree the core built, whose Rects are floats (a value near 300 is good to 3e-5), and those gone left out
inline std::string runFlex(const json& c)
{
    std::vector<ooidget::layout::Item> placed;
    for (const auto& i : c["items"]) placed.push_back(ooidget::layout::itemOf(i));
    const auto boxes = ooidget::layout::layoutBoxes(ooidget::layout::containerOf(c["layout"]), c["size"][0].get<double>(), c["size"][1].get<double>(), placed);
    json direct = json::array(), fades = json::array(), shown = json::array();
    for (const auto& b : boxes) {
        direct.push_back(b.rect);
        fades.push_back(b.fade);
    }
    if (!matches(c["expect"], direct)) return "gave " + direct.dump();
    if (c.contains("fade") && !matches(c["fade"], fades)) return "fades " + fades.dump();
    for (size_t k = 0; k < boxes.size(); ++k)
        if (boxes[k].fade > 0) shown.push_back(direct[k]);
    std::vector<json> items;
    json kids = json::array();
    for (const auto& i : c["items"]) {
        items.push_back({ { "size", i["size"] }, { "role", "group" }, { "layers", json::array() } });
        json e = i;
        e.erase("size");
        e["use"] = std::to_string(items.size() - 1);
        if (e.contains("basis") && e["basis"].is_number()) e["basis"] = std::to_string(e["basis"].get<double>());
        kids.push_back(std::move(e));
    }
    json root = { { "size", c["size"] }, { "layout", c["layout"] }, { "children", kids } };
    const Core::Resolve r = [&](const std::string& n) -> const json* {
        const size_t k = (size_t)std::stoul(n);
        return k < items.size() ? &items[k] : nullptr;
    };
    Core core;
    core.fillArea = true;
    const float W = c["size"][0].get<float>(), H = c["size"][1].get<float>();
    core.stepHeadless(root, { 0, 0, W, H }, r, 0, 1, 0);
    const json tree = core.accessibility();
    json got = json::array();
    for (const auto& k : tree["children"]) got.push_back(k["rect"]);
    return matches(shown, got, 1e-4) ? std::string() : "in the tree " + got.dump();
}
// an arrange case's held arrangement (shown while the host resizes - its lines by ids) into held; false when it has none
inline bool heldOf(const json& c, const std::vector<ooidget::layout::Item>& items, ooidget::layout::Arranged& held)
{
    if (!c.contains("held")) return false;
    held.shown.assign(items.size(), -1);
    for (const auto& line : c["held"]["lines"]) {
        std::vector<size_t> l;
        for (const auto& id : line)
            for (size_t k = 0; k < items.size(); ++k)
                if (items[k].id == id.get<std::string>()) l.push_back(k);
        held.lines.push_back(std::move(l));
    }
    return true;
}
// the arrangement's lines, as their items' ids
inline json arrangedLines(const ooidget::layout::Arranged& a, const std::vector<ooidget::layout::Item>& items)
{
    json lines = json::array();
    for (const auto& line : a.lines) {
        json l = json::array();
        for (const size_t k : line) l.push_back(items[k].id);
        lines.push_back(l);
    }
    return lines;
}
// the arrangement's boxes in array order, and widths by id, against the case's (when given)
inline std::string arrangedBoxesError(const json& c, const ooidget::layout::Arranged& a, const std::vector<ooidget::layout::Item>& items)
{
    json boxes = json::array(), widths = json::object();
    for (size_t k = 0; k < items.size(); ++k) {
        boxes.push_back(a.boxes[k].rect);
        widths[items[k].id] = a.boxes[k].rect[2];
    }
    if (c.contains("expect") && !matches(c["expect"], boxes)) return "gave " + boxes.dump();
    if (c.contains("widths") && !matches(c["widths"], widths)) return "widths " + widths.dump();
    return {};
}
// the presentation shown and the placement chosen for each item, by id, against the case's (when given)
inline std::string arrangedChoicesError(const json& c, const ooidget::layout::Arranged& a, const std::vector<ooidget::layout::Item>& items)
{
    json shown = json::object();
    for (size_t k = 0; k < items.size(); ++k)
        if (a.shown[k] >= 0) shown[items[k].id] = items[k].presentations[(size_t)a.shown[k]].id;
    if (c.contains("shown") && !matches(c["shown"], shown)) return "shown " + shown.dump();
    json placed = json::object();
    for (size_t k = 0; k < a.placed.size(); ++k)
        if (a.placed[k] >= 0) placed[items[k].id] = items[k].placements[(size_t)a.placed[k]].id;
    if (c.contains("placed") && !matches(c["placed"], placed)) return "placed " + placed.dump();
    return {};
}
// the arrangement's fades, scale and fit against the case's (when given)
inline std::string arrangedFitError(const json& c, const ooidget::layout::Arranged& a)
{
    json fades = json::array();
    for (const auto& b : a.boxes) fades.push_back(b.fade);
    if (c.contains("fade") && !matches(c["fade"], fades)) return "fades " + fades.dump();
    if (c.contains("scale") && !matches(c["scale"], a.scale)) return "scale " + std::to_string(a.scale);
    if (c.contains("fits") && c["fits"] != a.fits) return std::string("fits ") + (a.fits ? "true" : "false");
    return {};
}
// an arranged container: its lines as ids, and (when given) the boxes in array order, and widths by id
inline std::string runArrange(const json& c)
{
    std::vector<ooidget::layout::Item> items;
    for (const auto& i : c["items"]) items.push_back(ooidget::layout::itemOf(i));
    auto L = ooidget::layout::containerOf(c["layout"]);
    if (c.contains("orientation"))
        L.arrange.orientation = c["orientation"] == "portrait" ? ooidget::layout::Portrait : c["orientation"] == "square" ? ooidget::layout::Square : ooidget::layout::Landscape;
    ooidget::layout::Arranged held;
    const bool holding = heldOf(c, items, held);
    const auto a = ooidget::layout::arrangeBoxes(L, c["size"][0].get<double>(), c["size"][1].get<double>(), items, holding ? &held : nullptr);
    const json lines = arrangedLines(a, items);
    if (!matches(c["lines"], lines)) return "lines " + lines.dump();
    if (const auto error = arrangedBoxesError(c, a, items); !error.empty()) return error;
    if (const auto error = arrangedChoicesError(c, a, items); !error.empty()) return error;
    return arrangedFitError(c, a);
}
inline std::string runFit(const json& c)
{
    const auto f = ooidget::layout::fitOf(c["widget"], c["area"][0].get<double>(), c["area"][1].get<double>());
    const json got = { { "w", f.w }, { "h", f.h }, { "scale", f.scale } };
    return matches(c["expect"], got) ? std::string() : "gave " + got.dump();
}
// a case's token sets (DTCG, the later over the earlier), resolved to the flat map a host's tokens are; none given, none
inline json resolvedTokens(const json& c)
{
    json file = json::object();
    std::vector<std::string> sets;
    int k = 0;
    if (c.contains("tokens"))
        for (const auto& t : c["tokens"]) {
            file[std::to_string(k)] = t;
            sets.push_back(std::to_string(k++));
        }
    return ooidget_ui::resolveTokens(file, sets).values;
}
inline std::string runMotion(const json& c)
{
    // (its tokens applied, motion's built-ins under the case's: a duration may name one)
    const ooidget_ui::motion::Spec sp = ooidget_ui::motion::specOf(Core::applyTokens(c["spec"], ooidget_ui::motion::tokensWithBuiltins(resolvedTokens(c))));
    ooidget_ui::motion::State st;
    json got = json::array();
    for (const auto& s : c["steps"]) {
        const bool moving = ooidget_ui::motion::moveTo(st, sp, s[1].get<double>(), s[0].get<double>());
        got.push_back(json::array({ std::round(st.value * 1e6) / 1e6, moving }));
    }
    return matches(c["expect"], got) ? std::string() : "gave " + got.dump();
}
inline std::string runTokens(const json& c)
{
    const json values = resolvedTokens(c);
    const json got = c.contains("markup") ? json(Core::tokenMarkup(c["markup"].get<std::string>(), values)) : Core::applyTokens(c["value"], values);
    return matches(c.value("expect", json()), got) ? std::string() : "gave " + got.dump();
}
// a value: its kind, the tokens it reads, and what it evaluates to (null: no value)
inline std::string runValue(const json& c)
{
    namespace values = ooidget_ui::values;
    const json& tokens = c["tokens"];
    const auto got = values::evaluate(c["value"], [&](const std::string& n) -> std::optional<json> { return tokens.contains(n) ? std::optional<json>(tokens[n]) : std::nullopt; });
    const json refs = values::references(c["value"]), result = { { "kindOf", values::valueKind(c["value"]) }, { "references", refs }, { "expect", got ? *got : json() } };
    return matches({ { "kindOf", c["kindOf"] }, { "references", c["references"] }, { "expect", c["expect"] } }, result) ? std::string() : "gave " + result.dump();
}
// a document's extensions resolved against what the runtime provides
inline std::string runExtensions(const json& c)
{
    std::map<std::string, std::string> runtime;
    const json provided = c.value("runtime", json::object());   // (held: items() of a temporary would dangle)
    for (const auto& [n, v] : provided.items())
        if (v.is_string()) runtime[n] = v.get<std::string>();
    const json got = ooidget::ext::resolve(ooidget::ext::definitionsFromJson(c.value("definitions", json::object())), runtime, c.value("document", json::object())).toJson();
    return got == c["expect"] ? std::string() : "gave " + got.dump();
}
// a scene step's key event
inline ooidget::KeyEvent sceneKey(const json& key)
{
    ooidget::KeyEvent event;
    event.vk = key.value("vk", 0);
    event.key = key.value("key", std::string());
    event.code = key.value("code", std::string());
    event.shift = key.value("shift", false);
    event.ctrl = key.value("ctrl", false);
    event.alt = key.value("alt", false);
    event.meta = key.value("meta", false);
    return event;
}
// a scene case's running core, its root component and area, and how it resolves components
struct Scene {
    Core& core;
    const json& root;
    const ooidget::Rect area;
    const Core::Resolve& resolve;
    std::string copied;   // (what the host's clipboard was given: the copy hook's last text, since the step before)
    json commands = json::array();
    json commandStates = json::array();

    void command(const json& cmd)
    {
        commands.push_back(cmd);
        commandStates.push_back(core.state);
    }

    std::string commandError(const json& s, const std::string& at)
    {
        if (!s.contains("commands") && !s.contains("commandStates")) return {};
        if (s.contains("commands") && !matches(s["commands"], commands)) return at + "commands " + commands.dump();
        if (s.contains("commandStates") && !matches(s["commandStates"], commandStates)) return at + "command states " + commandStates.dump();
        commands.clear();
        commandStates.clear();
        return {};
    }

    // a step's input at now: pointer, wheel and key events, then a patch
    void input(const json& s, double now)
    {
        const auto P = [&](const char* k) { return std::pair{ s[k][0].get<float>(), s[k][1].get<float>() }; };
        if (s.contains("modifiers")) core.setModifiers(s["modifiers"].value("shift", false), s["modifiers"].value("ctrl", false), s["modifiers"].value("alt", false));   // (held from now on)
        if (s.contains("down")) {
            auto [x, y] = P("down");
            core.pointerDown(x, y, now);
        }
        if (s.contains("move")) {
            auto [x, y] = P("move");
            core.pointerMove(x, y, now);
        }
        if (s.contains("up")) {
            auto [x, y] = P("up");
            core.pointerUp(x, y, now);
        }
        if (s.contains("context")) {   // (a secondary press: a right-click, a long press)
            auto [x, y] = P("context");
            core.contextMenu(x, y, now);
        }
        if (s.contains("wheel")) core.wheel(s["wheel"][0].get<float>(), s["wheel"][1].get<float>(), s["wheel"][2].get<float>(), now);
        if (s.contains("key")) core.key(sceneKey(s["key"]), now);
        if (s.contains("text"))   // (typed: each UTF-16 unit in turn, as a keyboard's text input arrives)
            for (const wchar_t ch : ooidget::render::wide(s["text"].get<std::string>())) core.character(ch, now);
        if (s.contains("apply")) core.applyPatch(s["apply"]);
    }
    // a step's children's boxes (laid out afresh), state and absent state members against the case's: what differs, or ""
    std::string stateError(const json& s, double now, const std::string& at)
    {
        if (s.contains("boxes")) {
            core.frame(root, area, resolve, 1, 1, now);
            for (const auto& [index, expected] : s["boxes"].items()) {
                json actual = json::array();
                for (const auto& b : core.kidBoxes(std::stoi(index))) actual.push_back({ b.x, b.y, b.w, b.h });
                if (!matches(expected, actual, 3e-5)) return at + "child " + index + " boxes " + actual.dump();
            }
        }
        if (s.contains("expect") && !matches(s["expect"], core.state)) return at + "state " + core.state.dump();
        if (s.contains("absent"))
            for (const auto& key : s["absent"])
                if (core.state.contains(key.get<std::string>())) return at + "unexpected state member " + key.get<std::string>();
        return {};
    }
    // a step's visible views (laid out afresh), commands and ops against the case's: what differs, or ""
    std::string outputError(const json& s, double now, const std::string& at)
    {
        if (s.contains("views")) {
            core.frame(root, area, resolve, 1, 1, now);
            for (const auto& [key, expected] : s["views"].items()) {
                json actual = json::array();
                for (const auto& [view, box] : core.findAll(key)) actual.push_back(view);
                if (!matches(expected, actual)) return at + "visible views for " + key + ": " + actual.dump();
            }
        }
        if (auto error = commandError(s, at); !error.empty()) return error;
        if (s.contains("selection") && !matches(s["selection"], core.selection())) return at + "selection " + core.selection().dump();
        if (s.contains("copied") && s["copied"] != copied) return at + "copied " + json(copied).dump();
        if (s.contains("menu") && !matches(s["menu"], core.contextMenuShown())) return at + "menu " + core.contextMenuShown().dump();
        copied.clear();
        if (s.contains("ops")) {
            const json got = ooidget::toJson(core.frame(root, area, resolve, 1, 1, now))["ops"];
            if (!matches(s["ops"], got)) return at + "ops " + got.dump().substr(0, 400);
        }
        return {};
    }
};
// a scene's or a draw list's components, as the runtime holds them (their modules in), resolved by name; and a core set up
// as the case's host: the root filling its area, the case's styles, tokens and shared interactions
struct CaseComponents {
    ooidget::Bundle bundle;
    Core::Resolve resolve;

    explicit CaseComponents(const json& c)
        : bundle({ { "components", c.at("components") }, { "modules", c.value("modules", json::object()) } }), resolve([this](const std::string& n) { return bundle.widget(n); })
    {}
    CaseComponents(const CaseComponents&) = delete;   // (resolve and the core's behaviourOf hold this)
    CaseComponents& operator=(const CaseComponents&) = delete;

    const json* root(const json& c) const { return resolve(c["root"].get<std::string>()); }
    void setUp(Core& core, const json& c) const
    {
        core.fillArea = true;
        core.styles = c.value("styles", json::object());
        core.tokens = resolvedTokens(c);
        core.hostEnv = c.value("env", json::object());
        core.behaviourOf = bundle.behaviourOf();
    }
};
inline std::string runScene(const json& c)
{
    CaseComponents cc(c);
    const Core::Resolve& resolve = cc.resolve;
    const json* root = cc.root(c);
    if (!root) return "no root";
    const float W = c["size"][0].get<float>(), H = c["size"][1].get<float>();
    const ooidget::Rect area{ 0, 0, W, H };
    Core core;
    cc.setUp(core, c);
    Scene scene{ core, *root, area, resolve };
    core.clipboardSet = [&scene](const std::string& text) { scene.copied = text; };
    core.onCommand = [&scene](const json& cmd) { scene.command(cmd); };
    double now = 0;
    int step = 0;
    for (const auto& s : c["steps"]) {
        now += 16;
        ++step;
        const std::string at = "step " + std::to_string(step) + ": ";
        ooidget::Frame f = core.frame(*root, area, resolve, 1, 1, now);   // (held through the step)
        scene.input(s, now);
        if (auto error = scene.stateError(s, now, at); !error.empty()) return error;
        if (auto error = scene.outputError(s, now, at); !error.empty()) return error;
    }
    return {};
}

// A draw list's numbers are compared at a float's precision, not the suite's 1e-9: the core lays out in floats (a value
// near 300 is good to 3e-5), and what a renderer is held to is the drawing, not a double's last digits.
constexpr double drawListWithin = 1e-4;

// the root shown in its area at the case's zoom (0: fitted) and device pixels per unit: a frame, the host's state patch,
// each input with a frame after it, then one more frame, whose draw list is held to the case's as a subset
inline std::string runDrawList(const json& c)
{
    if (!c.contains("expect")) return "no expect";
    CaseComponents cc(c);
    const json* root = cc.root(c);
    if (!root) return "no root";
    const ooidget::Rect area{ 0, 0, c["size"][0].get<float>(), c["size"][1].get<float>() };
    const float zoom = c.value("zoom", 1.f), scale = c.value("scale", 1.f);
    Core core;
    cc.setUp(core, c);
    Scene scene{ core, *root, area, cc.resolve };
    double now = 0;
    const auto frame = [&] {
        now += 16;
        return ooidget::toJson(core.frame(*root, area, cc.resolve, zoom, scale, now));
    };
    frame();
    if (c.contains("state")) core.applyPatch(c["state"]);
    for (const auto& s : c.value("inputs", json::array())) {
        scene.input(s, now);
        frame();
    }
    const json got = frame();
    return matches(c["expect"], got, drawListWithin) ? std::string() : "gave " + got.dump();
}

// a paragraph's options as a case gives them: its breaking and alignment, and any of the breaking's parameters
inline ooidget::typeset::Options paragraphOptions(const json& o)
{
    ooidget::typeset::Options opts;
    opts.breaking = o.value("breaking", std::string()) == "optimal" ? ooidget::typeset::Breaking::Optimal : ooidget::typeset::Breaking::Greedy;
    opts.justify = o.value("align", std::string()) == "justify";
    const std::pair<const char*, double*> parameters[] = { { "stretch", &opts.stretch },
                                                           { "shrink", &opts.shrink },
                                                           { "tolerance", &opts.tolerance },
                                                           { "finalTolerance", &opts.finalTolerance },
                                                           { "linePenalty", &opts.linePenalty },
                                                           { "hyphenPenalty", &opts.hyphenPenalty },
                                                           { "doubleHyphenDemerits", &opts.doubleHyphenDemerits },
                                                           { "fitnessDemerits", &opts.fitnessDemerits } };
    for (const auto& [key, to] : parameters) *to = o.value(key, *to);
    return opts;
}

// a paragraph whose runs give their own advances (a character's, "*" any other's; one past the Basic Multilingual Plane
// each of its two units'), laid out at the case's width: its lines, numbers within the draw list's 1e-4
inline std::string runParagraph(const json& c)
{
    struct Table {
        std::map<wchar_t, float> by;
        float other = 0;
    };
    std::vector<Table> tables;
    std::vector<ooidget::typeset::Run> runs;
    for (const auto& r : c["runs"]) {
        Table& t = tables.emplace_back();
        ooidget::typeset::Style style{ runs.size() };
        style.boxed = r.contains("box");   // (an inline box: its width, no advances)
        style.boxWidth = r.value("box", 0.f);
        const json advances = r.value("advances", json::object());
        for (const auto& [ch, advance] : advances.items())
            for (const wchar_t unit : ooidget::render::wide(ch)) t.by[unit] = advance.get<float>();
        t.other = advances.value("*", 0.f);
        runs.push_back({ r["text"].get_ref<const std::string&>(), style });
    }
    ooidget::typeset::Prepared p;
    p.prepare(runs, [&](uint32_t run, wchar_t unit) {
        const auto it = tables[run].by.find(unit);
        const float a = it == tables[run].by.end() ? tables[run].other : it->second;
        return ooidget::typeset::Ink{ 0, a, a };
    });
    json got = json::array();
    for (const auto& l : p.layout(c["width"].get<float>(), paragraphOptions(c.value("options", json::object()))))
        got.push_back({ { "start", l.start }, { "end", l.end }, { "width", l.width }, { "delta", l.delta }, { "hyphen", l.ending == ooidget::typeset::End::Hyphen } });
    return matches(c["expect"], got, drawListWithin) ? std::string() : "gave " + got.dump();
}

// one case: its error, "" passed; a kind the runtime has not is the caller's to leave out
inline std::string runCase(const json& c)
{
    const std::string kind = c.value("kind", std::string());
    try {
        return kind == "expr"       ? runExpr(c) :
               kind == "frame"      ? runFrame(c) :
               kind == "flex"       ? runFlex(c) :
               kind == "arrange"    ? runArrange(c) :
               kind == "fit"        ? runFit(c) :
               kind == "motion"     ? runMotion(c) :
               kind == "presence"   ? runPresence(c) :
               kind == "tokens"     ? runTokens(c) :
               kind == "scene"      ? runScene(c) :
               kind == "drawlist"   ? runDrawList(c) :
               kind == "value"      ? runValue(c) :
               kind == "extensions" ? runExtensions(c) :
               kind == "paragraph"  ? runParagraph(c) :
                                      "unknown kind " + kind;
    } catch (const std::exception& ex) {
        return std::string("threw ") + ex.what();
    }
}
}
