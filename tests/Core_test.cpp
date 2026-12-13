#include "Embed.h"
// The core with nothing drawn: this program links no Canvas. Time is an argument, so these tests name their moments.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include "Core.h"
#include "SchemaCheck.h"
#include "ProjectSources.h"
#include "SpacingAudit.h"
#include "CoreDetail.h"
#include "GlyphInk.h"
#include "Blend.h"
#include "Backdrop.h"
#include "Bevel.h"
#include "Corners.h"
#include "LayerFilter.h"
#include "GradientRepeat.h"
#include "Dither.h"
#include "Snap.h"
#include "ExprTokens.h"
#include "LayoutProfiles.h"
#include "Trace.h"
#include <fstream>

TEST_CASE("expressions: a conditional before a leading decimal is not optional chaining", "[core][expressions]")
{
    using namespace ooidget_ui::wexpr;
    for (const std::string source : { "s.disabled>.5?.35:1", "s.disabled ? .35 : 1", "s.disabled?.35:1", "s.disabled?.35:.75" }) {
        CAPTURE(source);
        const auto expression = compile(source);
        REQUIRE(expression);
        for (double value : { 0., .5, 1. }) {
            const json state = { { "disabled", value } };
            const bool selected = source.find('>') != std::string::npos ? value > .5 : value != 0;
            const double fallback = source.find(":.75") != std::string::npos ? .75 : 1.;
            REQUIRE((*expression)(Scope{ &state }).toNumber() == Catch::Approx(selected ? .35 : fallback));
        }
        const auto* reads = readsOf(source);
        REQUIRE(reads);
        REQUIRE_FALSE(reads->all);
        REQUIRE(reads->keys == std::vector<std::string>{ "disabled" });
    }
    REQUIRE_FALSE(compile("s.disabled?.value"));
    REQUIRE_FALSE(compile("s.disabled?.[0]"));
    REQUIRE_FALSE(compile("s.disabled?.()"));
}
#include <filesystem>
#include <tuple>
#include <iterator>
#include <functional>

TEST_CASE("trace: context survives its source and is escaped in Chrome JSON", "[core][trace]")
{
    namespace trace = ooidget_ui::trace;
    const std::string expected = "node/\"quoted\"\\path\n\t";
    trace::start();
    {
        std::string path = expected;
        trace::Scope scope("context-test", &path);
        path = "changed";
    }
    const auto events = trace::stop();
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].context == expected);
    const auto file = std::filesystem::temp_directory_path() / "ooidget-trace-context-test.json";
    REQUIRE(trace::writeChrome(file.string(), events));
    std::ifstream input(file);
    const auto data = nlohmann::json::parse(input);
    input.close();
    REQUIRE(data["traceEvents"][0]["args"]["context"] == expected);
    std::filesystem::remove(file);
    {
        trace::Scope disabled("disabled", &expected);
    }
    REQUIRE(trace::stop().empty());   // stop drains the capture; disabled scopes append nothing
}
#include "SvgWrite.h"
#include "BenchPage.h"
#include "WidgetScript.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include "OoidgetExpr.h"
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <type_traits>

using ooidget::Core;
using json = nlohmann::json;

TEST_CASE("focused component identifies an instance without exposing mutable state", "[core][focus]")
{
    Core core;
    const json child = json::parse(R"({"size":[40,20],"focusable":true})");
    const json root = json::parse(R"({"size":[80,40],"children":[{"use":"keyboard","frame":{"l":0,"t":0,"w":40,"h":20}}]})");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "keyboard" ? &child : nullptr; };
    core.layoutAt(root, { 0, 0, 80, 40 }, resolve, 1, 1, 0);
    CHECK(core.focusedComponent().empty());
    core.pointerDown(5, 5, 1);
    core.pointerUp(5, 5, 2);
    CHECK(core.focusedComponent() == "keyboard");
    core.focusOut();
    CHECK(core.focusedComponent().empty());
}

TEST_CASE("commands see the bound child write before the next handler runs", "[core][input]")
{
    const json child = json::parse(R"J({
        "size":[20,20], "state":{"on":false},
        "interaction":"({ click(){return {on:true,$cmd:'save'}}, release(){return {on:false,$cmd:'end'}} })"
    })J");
    const json root = json::parse(R"({"size":[100,20],"state":{"loop":false},"children":[{"use":"toggle","bind":{"on":"loop"}}]})");
    Core c;
    json seen = json::array();
    c.onCommand = [&](const json& cmd) { seen.push_back({ cmd.at("method"), c.state.at("loop") }); };
    c.frame(root, { 0, 0, 100, 20 }, [&](const std::string&) { return &child; }, 1, 1, 0);
    c.pointerDown(10, 10, 1);
    c.pointerUp(10, 10, 2);
    CHECK(seen == json::parse(R"([["save",true],["end",false]])"));
}

TEST_CASE("root pointer coordinates remove host placement and zoom while a child moves", "[core][input][root-pointer]")
{
    const json child = json::parse(
        R"J({ "size": [50, 30], "interaction": "({ press(s, ui) { return { $cmd: 'point', $args: { local: [ui.x, ui.y], root: [ui.rootX, ui.rootY] } } }, drag(s, dx, dy, ui) { return { $cmd: 'point', $args: { local: [ui.x, ui.y], root: [ui.rootX, ui.rootY] } } }, release(s, ui) { return { $cmd: 'point', $args: { root: [ui.rootX, ui.rootY] } } } })" })J");
    const json root = json::parse(R"J({ "size": [200, 120], "state": { "left": 40 }, "children": [ { "use": "child", "frame": { "l": "s.left", "t": 20, "w": 50, "h": 30 } } ] })J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "child" ? &child : nullptr; };
    Core c;
    json command;
    c.onCommand = [&](const json& value) { command = value; };
    c.frame(root, { 100, 60, 400, 240 }, resolve, 2, 1.25f, 0);
    c.pointerDown(200, 120, 1);
    CHECK(command["params"] == json::parse(R"({ "local": [10, 10], "root": [50, 30] })"));
    c.state["left"] = 50;
    c.frame(root, { 100, 60, 400, 240 }, resolve, 2, 1.25f, 2);
    c.pointerMove(260, 160, 3);
    CHECK(command["params"] == json::parse(R"({ "local": [30, 30], "root": [80, 50] })"));
    c.pointerUp(600, 360, 4);
    CHECK(command["params"]["root"] == json::array({ 250, 150 }));
    CHECK(ooidget::detail::uiReadsOfSource("ui.rootX + ui.rootY") == ooidget::detail::UiRootPointer);
}

TEST_CASE("input inspection distinguishes decoration and resolves a child's input owner without editing state", "[core][input][inspection]")
{
    const json decoration = json::parse(R"J({"size":[12,12],"layers":[{"shape":"rect","effects":[{"type":"fill","color":"#ffffff"}]}]})J");
    const json button =
        json::parse(R"J({"size":[40,30],"state":{"value":0},"interaction":"({click(s){return {value:s.value+1}}})","children":[{"use":"decoration","frame":{"l":4,"t":4,"w":12,"h":12}}]})J");
    const json root = json::parse(
        R"J({"size":[200,120],"state":{"value":0},"children":[{"use":"button","frame":{"l":10,"t":10,"w":40,"h":30},"bind":{"value":"value"}},{"use":"decoration","frame":{"l":100,"t":10,"w":40,"h":30}},{"use":"button","when":false,"frame":{"l":10,"t":70,"w":40,"h":30}}]})J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "button" ? &button : name == "decoration" ? &decoration : nullptr; };
    Core c;
    c.frame(root, { 100, 60, 400, 240 }, resolve, 2, 1.25f, 0);
    const json before = c.state, targets = c.inputTargets();
    REQUIRE(targets.size() == 1);
    CHECK(targets[0]["path"] == "0");
    CHECK(targets[0]["handlers"] == json::array({ "click" }));
    CHECK(targets[0]["rect"][0].get<float>() == Catch::Approx(10));
    CHECK(targets[0]["rect"][1].get<float>() == Catch::Approx(10));
    CHECK(targets[0]["rect"][2].get<float>() == Catch::Approx(40));
    CHECK(targets[0]["rect"][3].get<float>() == Catch::Approx(30));
    std::string path;
    REQUIRE(c.inputTargetAt(132, 92, path));
    CHECK(path == "0");
    CHECK_FALSE(c.inputTargetAt(320, 100, path));
    CHECK_FALSE(c.inputTargetAt(1, 1, path));
    CHECK(c.state == before);
    c.pointerDown(132, 92, 1);
    c.pointerUp(132, 92, 2);
    CHECK(c.state["value"] == 1);
}

TEST_CASE("the script budget counts interrupts: a runaway stops at the same count every time, its error named", "[script]")
{
    for (int run = 0; run < 2; ++run) {
        ooidget_ui::Script script;
        REQUIRE(script.load("t", "({ forever() { for (;;) {} } })"));
        CHECK(script.call("t", "forever", "[]").empty());
        CHECK(script.lastError == ooidget_ui::kScriptBudgetError);
        CHECK(script.overBudget());
        CHECK(script.lastInterrupts() == ooidget_ui::kScriptBudget + 1);
    }
}

TEST_CASE("the script budget: a script cannot catch it, one under it finishes, the next call starts afresh", "[script]")
{
    ooidget_ui::Script script;
    REQUIRE(script.load("t", "({ caught() { try { for (;;) {} } catch (e) { return 1 } }, loop(n) { let i = 0; while (i < n) ++i; return i } })"));
    CHECK(script.call("t", "caught", "[]").empty());
    CHECK(script.overBudget());
    const std::string under = std::to_string(ooidget_ui::kScriptBudget / 4 * 10000ll);   // (a loop polls about twice a turn, an interrupt each 10000)
    CHECK(script.call("t", "loop", "[" + under + "]") == under);
    CHECK_FALSE(script.overBudget());
    CHECK(script.lastError.empty());
}

TEST_CASE("hashes are 64 bits on every platform, and every bit of a value reaches every part of them")
{
    using ooidget::detail::hashJson;
    STATIC_REQUIRE(std::is_same_v<decltype(hashJson(json())), uint64_t>);
    STATIC_REQUIRE(std::is_same_v<decltype(ooidget::DrawNode::hash), uint64_t>);
    STATIC_REQUIRE(std::is_same_v<decltype(ooidget::DrawSegment::hash), uint64_t>);
    // (0.3 and 0.6 have one mantissa, and differ only in the exponent, near the top: a hash that only multiplies keeps the low half the same)
    const uint64_t a = hashJson(json(0.3)), b = hashJson(json(0.6));
    CHECK((uint32_t)a != (uint32_t)b);
    CHECK((a >> 32) != (b >> 32));
    const auto bitsApart = [](uint64_t x, uint64_t y) {
        int n = 0;
        for (uint64_t d = x ^ y; d; d &= d - 1) ++n;
        return n;
    };
    CHECK(bitsApart(a, b) > 16);
    for (int bit = 0; bit < 64; ++bit) {   // (one bit of a number's: about half of the hash's)
        const uint64_t o = 0x3FE3333333333333ull;
        double p, q;
        const uint64_t f = o ^ (1ull << bit);
        std::memcpy(&p, &o, 8);
        std::memcpy(&q, &f, 8);
        INFO("bit " << bit);
        CHECK(bitsApart(hashJson(json(p)), hashJson(json(q))) > 12);
    }
}

TEST_CASE("hashes keep apart what looks alike: a grid of values, their orders and their shapes")
{
    using ooidget::detail::hashJson;
    std::set<uint32_t> low;
    std::set<uint64_t> all;
    constexpr int n = 200000;
    for (int i = 0; i < n; ++i) {
        const uint64_t h = hashJson(json(i / (double)n));
        all.insert(h);
        low.insert((uint32_t)h);
    }
    CHECK(all.size() == n);
    CHECK(low.size() >= n - 20);   // (the low half alone: what chance gives - about n^2 / 2^33 of them collide)
    const auto differ = [](const char* x, const char* y) {
        INFO(x << " / " << y);
        CHECK(hashJson(json::parse(x)) != hashJson(json::parse(y)));
    };
    differ(R"({"a":1,"b":2})", R"({"a":2,"b":1})");
    differ(R"([[1],[2]])", R"([[1,2]])");
    differ(R"([1,2])", R"([2,1])");
    differ(R"(["ab","c"])", R"(["a","bc"])");
    differ(R"({"a":"b"})", R"({"b":"a"})");
    differ("1", "true");
    differ("1", "\"1\"");
    differ("0", "null");
    differ("0", "-0.0");
    differ("[]", "{}");
    CHECK(ooidget::hashText(std::string_view("ab\0", 3)) != ooidget::hashText(std::string_view("ab")));
}

namespace {
const json toggle = json::parse(R"J({ "size": [40, 20], "state": { "on": false }, "role": "switch", "label": "'Power'",
  "layers": [ { "shape": "rect", "effects": [ { "type": "fill", "color": "#222222" } ] } ],
  "regions": { "knob": [20, 0, 20, 20] },
  "interaction": "({ click(s) { return { on: !s.on, $cmd: 'toggled', $args: { to: !s.on }, $focus: true } } })" })J");
const ooidget::Rect area{ 0, 0, 40, 20 };
const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };
void layout(Core& c, const json& def, double ms)
{
    c.fillArea = true;
    c.stepHeadless(def, area, none, 1, 1, ms);
}
}

TEST_CASE("past the script budget: the error named, the last good view and state kept", "[script]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "spin": false, "n": 1 }, "layers": [ { "text": "(() => { if (s.spin) for (;;) {} return 'good' })()", "box": [0, 0, 40, 20] } ],
      "interaction": "({ click(s) { for (;;) {} return { n: 2 } } })" })J");
    Core c;
    c.fillArea = true;
    c.compiled = false;   // (the view from the script)
    const auto text = [&](double ms) {
        const auto f = c.frame(def, area, none, 1, 1, ms);
        return ooidget::toJson(f).dump();
    };
    CHECK(text(0).find("good") != std::string::npos);
    c.applyPatch({ { "spin", true } });
    CHECK(text(16).find("good") != std::string::npos);
    CHECK(c.error == ooidget_ui::kScriptBudgetError);
    c.applyPatch({ { "spin", false } });
    c.error.clear();
    text(32);
    CHECK(c.pointerDown(5, 5, 40));
    c.pointerUp(5, 5, 41);
    CHECK(c.error == ooidget_ui::kScriptBudgetError);
    CHECK(c.state["n"] == 1);
}

namespace {
struct Headless {   // (one widget, by its definition, at a size)
    Core core;
    json def;
    float w, h;
    double now = 0;
    Headless(json d, float width, float height) : def(std::move(d)), w(width), h(height) {}
    const ooidget::Frame frame(float zoom = 1)
    {
        now += 16;
        return core.frame(def, { 0, 0, w, h }, [this](const std::string& n) -> const json* { return kids.contains(n) ? &kids[n] : nullptr; }, zoom, 1, now);
    }
    json kids = json::object();
};
const json kBoxLayer = json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#808080" } } }) } } });
}

TEST_CASE("child visibility uses expression truthiness, including preset play part strings", "[core][visibility]")
{
    json def = { { "size", { 100, 40 } }, { "state", { { "show", "play:0" } } }, { "children", json::array({ { { "use", "kid" }, { "when", "s.show" } } }) } };
    Headless t(def, 100, 40);
    t.kids["kid"] = { { "size", { 10, 10 } }, { "layers", kBoxLayer } };
    for (const auto& value : json::array({ "play:0", "0", true, 1, -1, json::array(), json::object() })) {
        t.core.state["show"] = value;
        t.frame();
        CHECK(t.core.boxes().size() == 2);
    }
    for (const auto& value : json::array({ "", false, 0, nullptr })) {
        t.core.state["show"] = value;
        t.frame();
        CHECK(t.core.boxes().size() == 1);
    }
    def["children"][0]["when"] = false;
    Headless literal(def, 100, 40);
    literal.kids = t.kids;
    literal.frame();
    CHECK(literal.core.boxes().size() == 1);
    def["children"][0]["when"] = "const part = s.show; part";
    Headless scripted(def, 100, 40);
    scripted.kids = t.kids;
    scripted.frame();
    CHECK(scripted.core.boxes().size() == 2);
}

TEST_CASE("env: every member as expressions.md has it, in a layer's when, a child's when and a text; a change seen, the kept drawing not stale", "[core]")
{
    json def = { { "size", { 100, 40 } },
                 { "state", json::object() },
                 { "layers", json::array({ { { "text", "env.sizeClass + '|' + env.width + '|' + env.reducedMotion + '|' + env.dark + '|' + env.tokens['a.b']" },
                                             { "when", "env.shape === 'rect'" },
                                             { "box", { 0, 0, 100, 40 } } } }) },
                 { "children", json::array({ { { "use", "kid" }, { "when", "env.dark" } } }) } };
    Headless t(def, 100, 40);
    t.kids["kid"] = { { "size", { 10, 10 } }, { "layers", kBoxLayer } };
    t.core.tokens = { { "a.b", 7 } };
    const auto text = [&] {
        const json j = ooidget::toJson(t.frame());
        std::string out;
        std::function<void(const json&)> walk = [&](const json& v) {
            if (v.is_object()) {
                if (v.contains("text") && v["text"].is_string()) out = v["text"];
                for (const auto& [k, x] : v.items()) walk(x);
            } else if (v.is_array())
                for (const auto& x : v) walk(x);
        };
        walk(j);
        return out;
    };
    CHECK(text() == "watch|100|false|false|7");
    CHECK(text() == "watch|100|false|false|7");   // (kept, the same)
    CHECK(t.core.boxes().size() == 1);
    t.core.hostEnv = { { "dark", true } };
    t.core.reducedMotion = true;
    t.w = 700;
    CHECK(text() == "regular|700|true|true|7");
    CHECK(t.core.boxes().size() == 2);   // (the child's when)
}

TEST_CASE("expressions.md's blocks: the last expression statement the value, in a layer's when and text; one that does not parse undefined, the others drawn", "[core][script]")
{
    // (the Acid test's check 10 and its score: a block in one layer kept every other expression of the widget from running)
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "n": 3 },
      "layers": [ { "text": "let a = 2\nlet b = s.n\n`${a * b}`", "box": [0, 0, 100, 20] },
                  { "shape": "rect", "box": [0, 20, 10, 10], "effects": [ { "type": "fill", "color": "#a00001" } ], "when": "let a = 2; const b = 3\nif (a > b) a = 0\na * b === 6" },
                  { "shape": "rect", "box": [20, 20, 10, 10], "effects": [ { "type": "fill", "color": "#a00002" } ], "when": "1 > 2" },
                  { "shape": "rect", "box": [40, 20, 10, 10], "effects": [ { "type": "fill", "color": "#a00003" } ], "when": "let o = ''\nfor (let i = 0; i < 2; ++i) o += i // two\no === '01'" },
                  { "shape": "rect", "box": [60, 20, 10, 10], "effects": [ { "type": "fill", "color": "#a00004" } ], "when": "this is not ( ECMAScript" },
                  { "shape": "rect", "box": [80, 20, 10, 10], "effects": [ { "type": "fill", "color": "#a00005" } ], "when": "let x = 1" } ] })J");
    for (const bool compiled : { false, true }) {   // (the view from the script; then what the compiler takes, the rest the script's)
        Headless t(def, 100, 40);
        t.core.compiled = compiled;
        const json j = ooidget::toJson(t.frame());
        const std::string all = j.dump();
        std::string text;
        std::function<void(const json&)> walk = [&](const json& v) {
            if (v.is_object()) {
                if (v.contains("text") && v["text"].is_string()) text = v["text"];
                for (const auto& [k, x] : v.items()) walk(x);
            } else if (v.is_array())
                for (const auto& x : v) walk(x);
        };
        walk(j);
        INFO((compiled ? "compiled: " : "script: ") << all);
        CHECK(text == "6");
        std::set<int> shown;
        for (int k = 1; k <= 5; ++k)
            if (all.find("a0000" + std::to_string(k)) != std::string::npos || all.find(std::to_string(0xa00000 + k)) != std::string::npos) shown.insert(k);
        CHECK(shown == std::set<int>{ 1, 3 });   // (not 2: false; not 4: no parse, undefined; not 5: a declaration last, undefined)
        CHECK(t.core.error.find("this is not ( ECMAScript") != std::string::npos);   // (reported to the host, the rest drawn)
    }
}

TEST_CASE("layers.md's SVG: a fragment's origin its box's corner, computed or not; extensions.md: an unknown kind drawn as its fallback, in its box", "[core]")
{
    // (the Acid test's checks 11 and 12, and its grid of tiles: drawn at the widget's corner, and not at all)
    const json def = json::parse(R"J({ "size": [100, 60], "layers": [
      { "svg": "<rect width=\"4\" height=\"4\" fill=\"#a00001\"/>", "box": [10, 20, 4, 4] },
      { "svgExpr": "'<rect width=\"4\" height=\"4\" fill=\"#a00002\"/>'", "box": [30, 40, 4, 4] },
      { "svg": "<rect x=\"50\" width=\"4\" height=\"4\" fill=\"#a00003\"/>" },
      { "hologram": "a kind no runtime knows", "box": [70, 5, 8, 8], "fallback": { "shape": "rect", "effects": [ { "type": "fill", "color": "#a00004" } ] } },
      { "hologram": "and none to fall back to", "box": [80, 5, 8, 8] } ] })J");
    Headless t(def, 100, 60);
    const std::string all = ooidget::toJson(t.frame()).dump();
    INFO(all);
    CHECK(all.find(R"(translate(10 20)\"><rect width=\"4\" height=\"4\" fill=\"#a00001\")") != std::string::npos);
    CHECK(all.find(R"(translate(30 40)\"><rect width=\"4\" height=\"4\" fill=\"#a00002\")") != std::string::npos);
    CHECK(all.find(R"(<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"60\" viewBox=\"0 0 100 60\"><rect x=\"50\")") != std::string::npos);   // (no box: the widget's)
    const auto fallback = all.find(std::to_string(0xa00004)) != std::string::npos ? std::to_string(0xa00004) : std::string("a00004");
    CHECK(all.find(fallback) != std::string::npos);
    CHECK(t.core.error.empty());
}

TEST_CASE("expressions.md's sandbox: no eval, no Function by any constructor, no Math.random, no Date.now nor today's date", "[core][script]")
{
    ooidget_ui::Script script;
    REQUIRE(script.load("t", R"(({ f() {
      const thrown = g => { try { g(); return false } catch (e) { return true } }
      return [typeof eval, typeof Function, typeof Math.random, typeof Date.now, isNaN(new Date().getTime()), new Date(Date.UTC(2026, 9, 27)).toISOString(), new Date(0) instanceof Date,
        thrown(() => (() => {}).constructor('return 1')()), thrown(() => (function* () {}).constructor('yield 1')), thrown(() => (async () => {}).constructor('return 1')), thrown(() => (async function* () {}).constructor('yield 1')),
        Math.max(1, 2)] } }))"));
    CHECK(json::parse(script.call("t", "f", "[]")) == json::parse(R"(["undefined", "undefined", "undefined", "undefined", true, "2026-10-27T00:00:00.000Z", true, true, true, true, true, 2])"));
}

TEST_CASE("tokens in expressions: a reference in an Expr read by it, a theme's change seen; a static value still pasted", "[core][tokens]")
{
    json layer = kBoxLayer[0];
    layer["opacityExpr"] = "{dim.level} * 0.5";
    layer["when"] = "{show.on}";
    layer["effects"][0]["color"] = "{color.panel}";
    json def = { { "size", { 100, 40 } }, { "state", json::object() }, { "layers", json::array({ layer }) } };
    Headless t(def, 100, 40);
    t.core.tokens = { { "dim.level", 1 }, { "show.on", true }, { "color.panel", "#121216" } };
    const auto shape = [&] {
        const json j = ooidget::toJson(t.frame());
        json out;
        std::function<void(const json&)> walk = [&](const json& v) {
            if (v.is_object()) {
                if (v.contains("effects") && out.is_null()) out = v;
                for (const auto& [k, x] : v.items()) walk(x);
            } else if (v.is_array())
                for (const auto& x : v) walk(x);
        };
        walk(j);
        return out;
    };
    json s = shape();
    REQUIRE(s.is_object());
    CHECK(s["opacity"].get<double>() == Catch::Approx(0.5));
    CHECK(s["effects"][0]["color"] == "#121216");
    t.core.tokens["dim.level"] = 0.4;   // (another theme)
    s = shape();
    REQUIRE(s.is_object());
    CHECK(s["opacity"].get<double>() == Catch::Approx(0.2));
    t.core.tokens["show.on"] = false;
    CHECK(shape().is_null());
}

TEST_CASE("tokens: a formula over them is its value (styles-tokens.md) - a number, a colour; one reading a token there is none of, absent", "[core][tokens]")
{
    const json tokens = { { "slider.w", 18 }, { "slider.h", 12 }, { "color.accent", "#ff0000" } };
    CHECK(Core::applyTokens("calc(min({slider.w}, {slider.h}) / 2)", tokens) == 6);
    CHECK(Core::applyTokens(json{ { "radius", "max({slider.w}, 4)" } }, tokens) == json{ { "radius", 18 } });
    CHECK(Core::applyTokens("color-mix(in srgb, {color.accent} 50%, #0000ff)", tokens) == "#800080");
    CHECK(Core::applyTokens("calc({slider.none} * 2)", tokens).is_null());   // (a token there is none of: unresolved, the member absent)
    CHECK(Core::applyTokens(json{ { "radius", "calc({slider.none} * 2)" } }, tokens) == json::object());
    CHECK(Core::applyTokens("calc(2 * 3)", tokens) == 6);   // (no reference: a formula still, its value)
    CHECK(Core::applyTokens("calc(2 * ", tokens) == "calc(2 * ");   // (no formula: as written)
    CHECK(Core::applyTokens(json{ { "when", "max({slider.w}, 1) > 2" } }, tokens)["when"] != 18);   // (an expression's: read by it, not evaluated here)
}

TEST_CASE("expressions: a block of statements, its last expression statement the value (expressions.md)", "[core][script]")
{
    ooidget_ui::Script sc;
    const auto fn = [&](const std::string& src) { return sc.function("s, ui, m", src); };
    CHECK(fn("s.a + 1") == "(s, ui, m) => (s.a + 1\n)");
    CHECK(fn("let a = 2\nlet b = 3\na * b") == "(s, ui, m) => { let a = 2\nlet b = 3\n\nreturn (a * b\n) }");
    CHECK(fn("const k = s.v; k > 1 ? 'big' : 'small';") == "(s, ui, m) => { const k = s.v;\nreturn (k > 1 ? 'big' : 'small'\n) }");
    CHECK(fn("s.a // the value\n") == "(s, ui, m) => (s.a // the value\n\n)");
    CHECK(fn("if (s.a) { s.b = 1 }") == "(s, ui, m) => { if (s.a) { s.b = 1 }\n}");   // (no value)
    // (in a widget: drawn by it, the rest of its expressions unharmed)
    json def = { { "size", { 100, 40 } },
                 { "state", { { "n", 4 } } },
                 { "layers", json::array({ { { "text", "let a = s.n\nlet b = 3\n'' + a * b" }, { "box", { 0, 0, 100, 20 } } },
                                           { { "text", "'next'" }, { "when", "const ok = s.n > 1\nok" }, { "box", { 0, 20, 100, 20 } } } }) } };
    Headless t(def, 100, 40);
    std::vector<std::string> texts;
    std::function<void(const json&)> walk = [&](const json& v) {
        if (v.is_object()) {
            if (v.contains("text") && v["text"].is_string()) texts.push_back(v["text"]);
            for (const auto& [k, x] : v.items()) walk(x);
        } else if (v.is_array())
            for (const auto& x : v) walk(x);
    };
    walk(ooidget::toJson(t.frame()));
    CHECK(t.core.error.empty());
    CHECK(texts == std::vector<std::string>{ "12", "next" });
}

TEST_CASE("tokens in expressions: references expanded outside literals and comments only", "[core][tokens]")
{
    namespace et = ooidget_ui::exprtokens;
    CHECK(et::expand("{a.b} * 2") == "token(\"a.b\") * 2");
    CHECK(et::expand("'{a.b}' + `{a.b}${{a.b}}` // {a.b}") == "'{a.b}' + `{a.b}${token(\"a.b\")}` // {a.b}");
    CHECK(et::expand("${a.b} {a} {a.} {.a} {a..b} { a.b }") == "${a.b} {a} {a.} {.a} {a..b} { a.b }");
    CHECK(et::expand("`${ {x: 1}.x } {c.d}`") == "`${ {x: 1}.x } {c.d}`");
    CHECK(et::readsTokens("token(\"a\")"));
    CHECK(!et::readsTokens("s.token(1)"));
    CHECK(!et::readsTokens("tokens"));
    CHECK(et::mix("#ff0000", "#0000ff", .5, "srgb") == "#800080");
    CHECK(et::mix("#00000000", "#ffffff", .5, "srgb") == "#ffffff80");   // (premultiplied: the transparent end adds no black)
    CHECK(et::mix("#123456", "#123456", .3) == "#123456");
    CHECK(et::alpha("#f00", 0) == "#ff000000");
    CHECK(et::luminance("nonsense") == 0);
}

namespace {
// effects.md's banding metric: a W x H region of composited RGB pixels, each column's mean against the exact value at its
// centre; the mean over the columns of that error, the worst channel's
double columnError(const std::function<double(int x, int y, int c)>& got, const std::function<double(int x, int c)>& exact, int W, int H)
{
    double worst = 0;
    for (int c = 0; c < 3; ++c) {
        double sum = 0;
        for (int x = 0; x < W; ++x) {
            double m = 0;
            for (int y = 0; y < H; ++y) m += got(x, y, c);
            sum += std::abs(m / H - exact(x, c));
        }
        worst = std::max(worst, sum / W);
    }
    return worst;
}
}

TEST_CASE("dither: the published tile - every value 16 times, the spec's bytes; its noise triangular, mean 0", "[core][dither]")
{
    namespace d = ooidget_ui::dither;
    int count[256] = {};
    for (const auto b : d::kTileBytes) ++count[b];
    for (int k = 0; k < 256; ++k) CHECK(count[k] == 16);
    double mean = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const float n = d::noise(x, y);
            CHECK(n >= -1);
            CHECK(n <= 1);
            mean += n;
        }
    CHECK(std::abs(mean / 4096) < 1e-3);
    CHECK(d::noise(-1, -1) == d::noise(63, 63));
    CHECK(d::noise(64, 0) == d::noise(0, 0));   // (tiled, anchored to the root's pixels)
    const char* at = std::getenv("OOIDGET_CONFORMANCE");
    const std::filesystem::path data = (at ? std::filesystem::path(at) : std::filesystem::path(OOIDGET_CORE_SOURCE) / ".." / "ooidget-spec" / "conformance") / "data" / "dither-tile.json";
    if (!std::filesystem::exists(data)) SKIP("no conformance suite: OOIDGET_CONFORMANCE");
    std::ifstream f(data);
    const json tile = json::parse(f);
    const std::string hex = tile["hex"];
    REQUIRE(hex.size() == 8192);
    for (int k = 0; k < 4096; ++k) REQUIRE(std::stoi(hex.substr(k * 2, 2), nullptr, 16) == d::kTileBytes[k]);
}

TEST_CASE("dither: A panel - #ff2a6d from alpha 0 to 1 over 200 px on #121216 - no bands", "[core][dither]")
{
    namespace d = ooidget_ui::dither;
    const int W = 200, H = 24;
    const int bg[3] = { 0x12, 0x12, 0x16 }, fg[3] = { 0xff, 0x2a, 0x6d };
    const json stops = json::parse(R"([[0, "#ff2a6d", 0], [1, "#ff2a6d", 1]])");
    const auto fill = [&](bool dithered) {
        json e = { { "type", "fill" }, { "linear", { { "angle", 90 }, { "stops", stops } } } };
        if (dithered) e["linear"]["dither"] = true;
        return e;
    };
    const auto exact = [&](int x, int c) {
        const double t = (x + .5) / W;
        return bg[c] + (fg[c] - bg[c]) * t;
    };
    // (composited source-over onto the panel as a page decodes and composites the image: premultiplied, in 8 bits; or in float)
    const auto over = [&](const std::vector<uint32_t>& bgra, bool rounded) {
        return [&bgra, &bg, rounded, W](int x, int y, int c) {
            const uint32_t p = bgra[(size_t)y * W + x];
            const int a = p >> 24, s = (p >> (16 - 8 * c)) & 255;
            return rounded ? (double)(s + (bg[c] * (255 - a) + 127) / 255) : s + bg[c] * (255 - a) / 255.0;
        };
    };
    d::Spec on;
    d::of(fill(true)["linear"], on);
    d::Spec off = on;
    off.amplitude = 0;
    // 1. the panel's colour the layer's own first fill: the image opaque, the composited value dithered - the bound on its pixels
    const d::Under under = [&] {
        d::Under u;
        u.after({ { "type", "fill" }, { "color", "#121216" } });
        return u;
    }();
    const auto opaque = d::premultipliedBgra(d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, on, under.get()));
    const auto plain = d::premultipliedBgra(d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, off, under.get()));
    for (const auto p : opaque) REQUIRE((p >> 24) == 255);
    const double banded = columnError(over(plain, true), exact, W, H), dithered = columnError(over(opaque, true), exact, W, H);
    INFO("over its own panel colour: banded " << banded << ", dithered " << dithered);
    CHECK(banded > 0.2);   // (the metric sees the bands: about 0.25 level)
    CHECK(dithered <= 0.12);   // (effects.md's bound)
    // 2. over what the layer does not know (the panel another layer): translucent, its value exact before the compositor rounds
    // the backdrop's share - that rounding, a renderer's, is left (effects.md: the bound is for a known backdrop)
    const auto alone = d::premultipliedBgra(d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, on));
    const double unrounded = columnError(over(alone, false), exact, W, H), rounded = columnError(over(alone, true), exact, W, H);
    const double bandedAlone = columnError(over(d::premultipliedBgra(d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, off)), true), exact, W, H);
    INFO("over an unseen backdrop: before the compositor rounds " << unrounded << ", after " << rounded << ", banded " << bandedAlone);
    CHECK(unrounded <= 0.12);
    CHECK(rounded < bandedAlone);
    // (deterministic: the same bytes again; and a layer one device pixel over shows the tile's next column, not new noise)
    CHECK(d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, on) == d::pixels(fill(true), 0, 0, W, H, 0, 0, W, H, 1, on));
    const json flat = { { "type", "fill" }, { "linear", { { "dither", true }, { "stops", json::parse(R"([[0, "#808080", 0.5], [1, "#808080", 0.5]])") } } } };
    const auto a = d::pixels(flat, 0, 0, 8, 8, 0, 0, 8, 8, 1, on), b = d::pixels(flat, 1, 0, 8, 8, 1, 0, 8, 8, 1, on);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x + 1 < 8; ++x) CHECK(a[((size_t)y * 8 + x + 1) * 4 + 3] == b[((size_t)y * 8 + x) * 4 + 3]);
}

TEST_CASE("dither: what a layer's gradient goes over - its own first fills while they are one opaque colour", "[core][dither]")
{
    namespace d = ooidget_ui::dither;
    d::Under u;
    CHECK(!u.get());
    u.after({ { "type", "fill" }, { "color", "#ff000080" } });
    CHECK(!u.get());   // (translucent over nothing known)
    u.after({ { "type", "fill" }, { "color", "#000000" } });
    REQUIRE(u.get());
    CHECK(u.get()[0] == 0);
    u.after({ { "type", "fill" }, { "color", "#ffffff" }, { "opacity", 0.5 } });
    REQUIRE(u.get());
    CHECK(u.get()[1] == Catch::Approx(0.5));
    u.after({ { "type", "innerShadow" }, { "blur", 4 } });
    CHECK(!u.get());
    u.after({ { "type", "fill" }, { "color", "#202020" } });
    CHECK(u.get());
    u.after({ { "type", "fill" }, { "linear", { { "stops", json::array() } } } });
    CHECK(!u.get());
}

TEST_CASE("dither: the page's document - a dithered gradient an image on the device's pixels, a plain one a gradient", "[core][dither]")
{
    const json e = { { "type", "fill" }, { "linear", { { "angle", 90 }, { "dither", true }, { "stops", json::parse(R"([[0, "#ff2a6d", 0], [1, "#ff2a6d", 1]])") } } } };
    const std::vector<float> P = { 10.3f, 4, 210.3f, 4, 210.3f, 28, 10.3f, 28 };
    const ooidget::SvgEffects on = ooidget::svgShapeEffects({ e }, P, { 10.3f, 4, 200, 24 }, 1, "t", "", {}, {}, ooidget::SvgDevice{ 1.25f, 0, 0 });
    CHECK(on.out.find("<image x=\"9.6\" y=\"4\" width=\"200.8\" height=\"24\"") != std::string::npos);   // (12.875 to 262.875 device pixels: 12 to 263, 251 of them)
    CHECK(on.out.find("data:image/png;base64,") != std::string::npos);
    CHECK(on.defs.find("linearGradient") == std::string::npos);
    const ooidget::SvgEffects off = ooidget::svgShapeEffects({ e }, P, { 10.3f, 4, 200, 24 }, 1, "t", "");   // (no device given: a gradient)
    CHECK(off.defs.find("linearGradient") != std::string::npos);
    // (turned 90 degrees about its centre: the image made over the outline as the screen has it, 24 wide, 200 high, and turned back)
    const ooidget::SvgEffects turned = ooidget::svgShapeEffects({ e }, P, { 10.3f, 4, 200, 24 }, 1, "t", "rotate(-90 110.3 16)", {}, {}, ooidget::SvgDevice{ 1, 0, 0, false, 90, 110.3f, 16 });
    CHECK(turned.defs.find("linearGradient") == std::string::npos);
    CHECK(turned.out.find("<image x=\"98\" y=\"-84\" width=\"25\" height=\"200\"") != std::string::npos);   // (98.3 to 122.3 and -84 to 116: whole pixels 98 to 123)
    CHECK(turned.out.find(std::string(1, ooidget::kSvgUnturned) + "<g clip-path=\"url(#te0s)\"><image") != std::string::npos);   // (outside the turn)
    CHECK(turned.defs.find("<clipPath id=\"te0s\"><path d=\"M122.3 -84L122.3 116L98.3 116L98.3 -84Z\"/></clipPath>") != std::string::npos);   // (the outline as the screen has it)
    const std::string group = ooidget::svgShapeGroup(1, 90, 110.3f, 16, 1, turned);
    CHECK(group.find("<g transform=\"rotate(90 110.3 16)\"></g><g clip-path=\"url(#te0s)\"><image") != std::string::npos);   // (the turn closed round it)
    CHECK(group.find(ooidget::kSvgUnturned) == std::string::npos);
    // (the page's origin a fraction of a pixel in: the image still on whole device pixels - 0.4 in, 12.875 + 0.4 = 13.275 floored to 13)
    const ooidget::SvgEffects shifted = ooidget::svgShapeEffects({ e }, P, { 10.3f, 4, 200, 24 }, 1, "t", "", {}, {}, ooidget::SvgDevice{ 1.25f, 0.4f, 0 });
    CHECK(shifted.out.find("<image x=\"10.08\" y=\"4\" width=\"200.8\"") != std::string::npos);   // ((13 - 0.4) / 1.25)
}

// every drawn node of a frame's JSON (an object with a path, a rect and ops), in document order, each before its contents
static void eachDrawnNode(const json& v, const std::function<void(const json&)>& visit)
{
    if (v.is_object()) {
        if (v.contains("path") && v.contains("rect") && v.contains("ops")) visit(v);
        for (const auto& [_, x] : v.items()) eachDrawnNode(x, visit);
    } else if (v.is_array())
        for (const auto& x : v) eachDrawnNode(x, visit);
}

TEST_CASE("layout.md: a child drawn on the device's pixels - two halves of a row at 125 % meet on a whole pixel, no seam, no overlap", "[core][layout]")
{
    // (the Acid test's checks 16-19: halves at 22 units, 27.5 device pixels - each drawn to a half pixel, the red under them showed;
    // layout still reports the box as laid out, the spec's conformance cases' boxes)
    const json half = { { "size", { 22, 44 } }, { "layers", kBoxLayer } };
    const json def = { { "size", { 100, 60 } }, { "layout", { { "dir", "row" } } }, { "children", json::array({ { { "use", "half" } }, { { "use", "half" } }, { { "use", "half" } } }) } };
    Core core;
    const auto resolve = [&](const std::string& n) -> const json* { return n == "half" ? &half : nullptr; };
    for (const float k : { 1.f, 1.25f, 1.5f }) {
        const json frame = ooidget::toJson(core.frame(def, { 0, 0, 100, 60 }, resolve, 1, k, 16 * k));
        std::vector<std::array<double, 4>> fills;   // (each child as drawn - its node's box, its fill's - in device pixels)
        eachDrawnNode(frame, [&](const json& v) {
            if (v["path"] == "") return;
            const json& r = v["rect"];
            fills.push_back({ r[0].get<double>() * k, r[1].get<double>() * k, r[2].get<double>() * k, r[3].get<double>() * k });
        });
        INFO(k << ": " << frame.dump().substr(0, 1500));
        REQUIRE(fills.size() == 3);
        std::sort(fills.begin(), fills.end());
        for (size_t i = 0; i < 3; ++i) {
            const double x0 = fills[i][0], x1 = fills[i][0] + fills[i][2];
            CHECK(std::abs(x0 - std::round(x0)) < 1e-3);
            CHECK(std::abs(x1 - std::round(x1)) < 1e-3);   // (whole device pixels)
            CHECK(std::abs(fills[i][2] - 22 * k) <= 0.5 + 1e-3);   // (within half a pixel of its size)
            if (i) CHECK(std::abs(x0 - (fills[i - 1][0] + fills[i - 1][2])) < 1e-3);   // (each where the one before it ends)
        }
        CHECK(core.boxes()["1"] == json::array({ 22.0, 0.0, 22.0, 60.0 }));   // (layout's box as laid out)
    }
    // (moved by whole device pixels, the same picture: an edge half a pixel off the grid rounds the same way wherever it is - a
    // window's stage and a snapshot place a widget differently, and drew it differently with half to even)
    const auto drawnFrom = [&](float k, float shiftPx) {
        const json frame = ooidget::toJson(core.frame(def, { shiftPx / k, 0, 100, 60 }, resolve, 1, k, 16));
        std::vector<std::array<double, 2>> edges;
        double rootX = 0;
        eachDrawnNode(frame, [&](const json& v) {
            const double x = v["rect"][0].get<double>() * k;
            if (v["path"] == "") rootX = x;
            else edges.push_back({ x, (v["rect"][0].get<double>() + v["rect"][2].get<double>()) * k });
        });
        for (auto& e : edges)
            for (double& v : e) v = std::round((v - rootX) * 1000) / 1000;   // (device pixels from the root's corner)
        std::sort(edges.begin(), edges.end());
        return edges;
    };
    for (const float k : { 1.25f, 1.5f }) {
        const auto at0 = drawnFrom(k, 0);
        for (const float shift : { 1.f, 2.f, 3.f }) {
            INFO(k << " moved " << shift << " px");
            CHECK(drawnFrom(k, shift) == at0);
        }
    }
}

TEST_CASE("snap: hairlines on the device's pixels - widths whole, straight stretches on centres or edges; an SVG fragment's too", "[core][snap]")
{
    namespace s = ooidget_ui::snap;
    const s::Map m{ 1.25, 0, 0 };
    CHECK(s::deviceWidth(1, m) == 1);
    CHECK(s::deviceWidth(1.3, m) == 2);
    CHECK(s::deviceWidth(0.2, m) == 1);
    CHECK(s::line(10.3, 0, 1, m) == Catch::Approx(10.0));   // (12.875 device: the centre of pixel 12, 12.5, is 10 units)
    CHECK(s::line(10.3, 0, 2, m) == Catch::Approx(10.4));   // (an even width: the edge, 13, 10.4 units)
    CHECK(s::line(10.3, 0.4, 1, m) == Catch::Approx(10.48));   // (an origin 0.4 in: 13.275 device, the centre of pixel 13, (13.5 - 0.4) / 1.25)
    std::vector<double> rect = { 10.3, 10.3, 110.3, 10.3, 110.3, 40.3, 10.3, 40.3 };
    s::points(rect, true, 1, m);
    for (const double v : rect) {
        const double d = v * 1.25;
        CHECK(d - std::floor(d) == Catch::Approx(.5));
    }   // (every corner on a pixel's centre)
    std::vector<double> slant = { 0.3, 0.3, 10.7, 5.1 };
    const auto was = slant;
    s::points(slant, false, 1, m);
    CHECK(slant == was);   // (a diagonal: as it is)
    // (a grid icon: the group's 1.3 made 1.6, two pixels at 125 %; each rect's edges on pixel edges)
    const std::string icon =
        "<g fill=\"none\" stroke=\"#cfcfcf\" stroke-width=\"1.3\"><rect x=\"2\" y=\"3\" width=\"2.4\" height=\"2.4\"/><path d=\"M1 7.3H15M8 1v14\"/><circle cx=\"8\" cy=\"8\" r=\"3\"/></g>";
    const std::string out = s::svg(icon, m);
    INFO(out);
    CHECK(out.find("stroke-width=\"1.6\"") != std::string::npos);
    CHECK(out.find("<rect x=\"2.4\" y=\"3.2\" width=\"2.4\" height=\"2.4\"/>") != std::string::npos);   // (an even width, on edges: x 2.5 device to 3, 5.5 to 6; y 3.75 to 4, 6.75 to 7)
    CHECK(out.find("<path d=\"M1 7.2L15 7.2M8 1L8 15\"/>") != std::string::npos);
    CHECK(out.find("<circle cx=\"8\" cy=\"8\" r=\"3\"/>") != std::string::npos);   // (a curve: as written)
    CHECK(s::svg("<g transform=\"scale(2)\" stroke=\"#fff\"><rect x=\"0.3\" y=\"0.3\" width=\"4\" height=\"4\"/></g>", m) ==
          "<g transform=\"scale(2)\" stroke=\"#fff\"><rect x=\"0.3\" y=\"0.3\" width=\"4\" height=\"4\"/></g>");   // (under a transform: as written)
}

TEST_CASE("blend: the W3C formulas - each mode's known values, the recommendation's dodge and burn ends, alpha", "[core][blend]")
{
    namespace b = ooidget_ui::blend;
    const auto one = [](b::Mode m, std::array<uint8_t, 4> s, std::array<uint8_t, 4> d) {
        std::array<uint8_t, 4> o{};
        b::pixel(m, s.data(), d.data(), o.data());
        return o;
    };
    using P = std::array<uint8_t, 4>;
    CHECK(b::modeOf("luminosity") == b::Mode::Luminosity);
    CHECK(b::modeOf("nonsense") == b::Mode::Normal);
    CHECK(std::string(b::nameOf(b::Mode::ColorDodge)) == "color-dodge");
    CHECK(one(b::Mode::Multiply, { 128, 128, 128, 255 }, { 255, 42, 109, 255 }) == P{ 128, 21, 55, 255 });   // (the panel times 50 % grey)
    CHECK(one(b::Mode::Screen, { 128, 0, 255, 255 }, { 128, 128, 128, 255 }) == P{ 192, 128, 255, 255 });
    CHECK(one(b::Mode::ColorDodge, { 255, 255, 255, 255 }, { 0, 0, 0, 255 }) == P{ 0, 0, 0, 255 });   // (B(0, Cs) = 0: the 2015 formula)
    CHECK(one(b::Mode::ColorBurn, { 0, 0, 0, 255 }, { 255, 255, 255, 255 }) == P{ 255, 255, 255, 255 });   // (B(1, Cs) = 1)
    CHECK(one(b::Mode::ColorBurn, { 128, 128, 128, 255 }, { 255, 42, 109, 255 }) == P{ 255, 0, 0, 255 });   // (the proposal's crushed red)
    CHECK(one(b::Mode::Difference, { 255, 0, 128, 255 }, { 0, 255, 128, 255 }) == P{ 255, 255, 0, 255 });
    CHECK(one(b::Mode::SoftLight, { 255, 255, 255, 255 }, { 64, 64, 64, 255 }) == P{ 128, 128, 128, 255 });   // (Cs = 1: B = D(Cb), and Cb = 0.251 is past 0.25, so its square root, 0.501)
    const auto lum = [](const P& p) { return .3 * p[0] + .59 * p[1] + .11 * p[2]; };
    const P lumi = one(b::Mode::Luminosity, { 128, 128, 128, 255 }, { 255, 42, 109, 255 });   // (the disc's lightness in the panel's hue)
    CHECK(std::abs(lum(lumi) - 128) < 1);
    CHECK(lumi[0] > lumi[2]);
    CHECK(lumi[2] > lumi[1]);
    CHECK(one(b::Mode::Hue, { 0, 0, 255, 255 }, { 128, 128, 128, 255 }) == P{ 128, 128, 128, 255 });   // (a grey backdrop: no saturation to take a hue)
    // (a translucent source: Cs' then source-over; a transparent backdrop: the source as it is, whatever the mode)
    CHECK(one(b::Mode::Multiply, { 64, 64, 64, 128 }, { 0, 0, 0, 0 }) == P{ 64, 64, 64, 128 });
    CHECK(one(b::Mode::PlusLighter, { 200, 10, 0, 200 }, { 100, 10, 0, 255 }) == P{ 255, 20, 0, 255 });
    const P half = one(b::Mode::Difference, { 29, 96, 120, 153 }, { 18, 18, 22, 255 });   // (#30a0c8 at 0.6 over #121216: the exact value)
    CHECK(half == P{ 25, 92, 116, 255 });
}

TEST_CASE("blend: the draw list - a layer's blend on its ops, an instance's; isolated unless isolate false; never in a run's picture", "[core][blend]")
{
    const json disc = { { "size", { 20, 20 } },
                        { "layers", json::array({ { { "shape", "rect" }, { "blend", "luminosity" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#808080" } } }) } } }) } };
    json def = {
        { "size", { 100, 40 } },
        { "state", { { "on", true } } },
        { "layers",
          json::array(
              { kBoxLayer[0],
                { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "blendExpr", "s.on ? 'screen' : 'normal'" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#202020" } } }) } },
                kBoxLayer[0] }) },
        { "children", json::array({ { { "use", "disc" } }, { { "use", "disc" }, { "isolate", false }, { "x", 20 } }, { { "use", "disc" }, { "blend", "multiply" }, { "x", 40 } } }) }
    };
    Headless t(def, 100, 40);
    t.kids["disc"] = disc;
    for (int k = 0; k < 3; ++k) t.frame();   // (the runs settled: kept ones and live ones)
    const ooidget::Frame f = t.frame();
    REQUIRE(f.roots.size() == 1);
    const ooidget::DrawNode& root = f.roots[0];
    std::vector<uint8_t> blends;
    bool keptBlend = false;
    for (const auto& s : *root.body)
        for (const auto& o : *s.ops) {
            blends.push_back(o.blend);
            if (o.blend && s.keep) keptBlend = true;
        }
    CHECK(blends == std::vector<uint8_t>{ 0, (uint8_t)ooidget_ui::blend::Mode::Screen, 0 });
    CHECK(!keptBlend);   // (drawn onto what is under it, never into a run's picture of itself)
    REQUIRE(root.kids.size() == 3);
    CHECK(root.kids[0].isolated);
    CHECK(!root.kids[0].blend);   // (isolated, its disc blending with nothing of the panel)
    CHECK(!root.kids[1].isolated);   // (pass-through: its disc blends with the panel)
    CHECK(root.kids[2].blend == (uint8_t)ooidget_ui::blend::Mode::Multiply);
    CHECK(root.isolated);   // (the root, its own layer and a pass-through child's blending in it)
    const json j = ooidget::toJson(f);
    CHECK(j.dump().find("\"blend\":\"screen\"") != std::string::npos);
    CHECK(j.dump().find("\"blend\":\"multiply\"") != std::string::npos);
    t.core.state["on"] = false;
    const ooidget::Frame g = t.frame();
    bool any = false;
    for (const auto& s : *g.roots[0].body)
        for (const auto& o : *s.ops) any |= o.blend != 0;
    CHECK(!any);   // (its blendExpr normal now)
}

TEST_CASE("bevel: two shadows along a light that does not turn - inner, outer knocked out, emboss halves, pillow, pressed", "[core][bevel]")
{
    namespace bv = ooidget_ui::bevel;
    const auto of = [](const json& e) {
        json o = json::array();
        bv::expand(e, o);
        return o;
    };
    // (light from the top, altitude 0: the whole size; the highlight's inner shadow thrown down, lighting the top edge inside)
    const json in = of({ { "type", "bevel" }, { "size", 4 }, { "soften", 1 }, { "angle", 0 }, { "altitude", 0 }, { "depth", 2 } });
    REQUIRE(in.size() == 2);
    CHECK(in[0]["type"] == "innerShadow");
    CHECK(in[0]["x"].get<double>() == Catch::Approx(0).margin(1e-9));
    CHECK(in[0]["y"].get<double>() == Catch::Approx(4));
    CHECK(in[0]["color"] == "#ffffff");
    CHECK(in[0]["opacity"].get<double>() == Catch::Approx(.7));
    CHECK(in[0]["blur"].get<double>() == Catch::Approx(5));
    CHECK(in[1]["y"].get<double>() == Catch::Approx(-4));
    CHECK(in[1]["color"] == "#000000");
    CHECK(in[1]["opacity"].get<double>() == Catch::Approx(.9));
    // (altitude 60: half the size; angle 90, from the right)
    const json side = of({ { "type", "bevel" }, { "size", 4 }, { "angle", 90 }, { "altitude", 60 } });
    CHECK(side[0]["x"].get<double>() == Catch::Approx(-2));
    CHECK(side[0]["y"].get<double>() == Catch::Approx(0).margin(1e-9));
    const json out = of({ { "type", "bevel" }, { "style", "outer" }, { "size", 4 }, { "angle", 0 }, { "altitude", 0 } });
    REQUIRE(out.size() == 2);
    CHECK(out[0]["type"] == "dropShadow");
    CHECK(out[0]["knockout"] == true);
    CHECK(out[0]["y"].get<double>() == Catch::Approx(-4));
    CHECK(out[0]["color"] == "#ffffff");
    const json emb = of({ { "type", "bevel" }, { "style", "emboss" }, { "size", 4 }, { "angle", 0 }, { "altitude", 0 } });
    REQUIRE(emb.size() == 4);
    CHECK(emb[0]["y"].get<double>() == Catch::Approx(2));
    CHECK(emb[2]["type"] == "dropShadow");
    const json pil = of({ { "type", "bevel" }, { "style", "pillow" }, { "angle", 0 } });
    REQUIRE(pil.size() == 4);
    CHECK(pil[0]["color"] == "#ffffff");
    CHECK(pil[2]["color"] == "#000000");   // (outer pressed in: its shadow on the light's side)
    const json down = of({ { "type", "bevel" }, { "direction", "down" }, { "highlight", { { "color", "#ffeecc" }, { "opacity", 0.8 } } } });
    CHECK(down[0]["color"] == "#000000");
    CHECK(down[1]["color"] == "#ffeecc");
    CHECK(down[1]["opacity"].get<double>() == Catch::Approx(.8));
    // (in the draw list: the layer's bevel its shadows; with tokens in its members, resolved first)
    const json def = {
        { "size", { 40, 40 } },
        { "layers", json::array({ { { "shape", "rect" }, { "radius", 6 }, { "effects", json::array({ { { "type", "fill" }, { "color", "#404048" } }, { { "type", "bevel" }, { "size", 3 } } }) } } }) }
    };
    Headless t(def, 40, 40);
    const ooidget::Frame f = t.frame();
    std::vector<std::string> types;
    for (const auto& s : *f.roots[0].body)
        for (const auto& o : *s.ops)
            if (const auto* sh = std::get_if<ooidget::ShapeOp>(&o.as))
                for (const auto& e : sh->effects) types.push_back(e["type"]);
    CHECK(types == std::vector<std::string>{ "fill", "innerShadow", "innerShadow" });
}

TEST_CASE("bevel and inner border on the page: an outer bevel's shadows knocked out of the shape; a stroke's inset moves its ring in", "[core][bevel]")
{
    const std::vector<float> P = { 0, 0, 20, 0, 20, 20, 0, 20 };
    const auto markup = [&](const json& e) {
        const auto r = ooidget::svgShapeEffects({ e }, P, { 0, 0, 20, 20 }, 1, "t", "");
        return r.defs + "|" + r.out;
    };
    const std::string ko = markup({ { "type", "dropShadow" }, { "y", 2 }, { "blur", 2 }, { "knockout", true } });
    CHECK(ko.find("clip-rule=\"evenodd\"") != std::string::npos);   // (clipped to all but the shape)
    const std::string plain = markup({ { "type", "dropShadow" }, { "y", 2 }, { "blur", 2 } });
    CHECK(plain.find("evenodd") == std::string::npos);
    // (a 1-unit inside stroke inset by 1: its centre line the outline offset 1.5 in, from 0.5 - a corner moved along its
    // bisector by the offset, as the outline's offset moves it)
    const std::string s0 = markup({ { "type", "stroke" }, { "width", 1 }, { "position", "inside" } }), s1 = markup({ { "type", "stroke" }, { "width", 1 }, { "position", "inside" }, { "inset", 1 } });
    INFO(s0 << "\n" << s1);
    CHECK(s0.find("M0.354 0.354") != std::string::npos);
    CHECK(s1.find("M1.061 1.061") != std::string::npos);
}

TEST_CASE("corners: round as before, smooth (round at smoothing 0), chamfer, notch, each corner its own radius", "[core][corners]")
{
    namespace cn = ooidget_ui::corners;
    const auto has = [](const std::vector<float>& p, float x, float y) {
        for (size_t i = 0; i + 1 < p.size(); i += 2)
            if (std::abs(p[i] - x) < 1e-3f && std::abs(p[i + 1] - y) < 1e-3f) return true;
        return false;
    };
    const std::array<float, 4> r8{ 8, 8, 8, 8 };
    const auto round = cn::outline(40, 20, r8, cn::Kind::Round, 0), smooth0 = cn::outline(40, 20, r8, cn::Kind::Smooth, 0);
    REQUIRE(round.size() == smooth0.size());
    for (size_t i = 0; i < round.size(); ++i) CHECK(round[i] == Catch::Approx(smooth0[i]).margin(1e-4));
    CHECK(has(round, 32, 0));
    CHECK(has(round, 40, 8));
    CHECK(has(round, 40 - 8 + 8 * std::sqrt(.5f), 8 - 8 * std::sqrt(.5f)));   // (a quarter circle about (32, 8))
    const auto smooth = cn::outline(40, 20, r8, cn::Kind::Smooth, .5f);   // (grown to 10 along each side - at most half the height - and squarer)
    CHECK(has(smooth, 30, 0));
    CHECK(has(smooth, 40, 10));
    const auto chamfer = cn::outline(40, 20, r8, cn::Kind::Chamfer, 0);
    CHECK(chamfer.size() == 16);
    CHECK(has(chamfer, 32, 0));
    CHECK(has(chamfer, 40, 8));
    const auto notch = cn::outline(40, 20, r8, cn::Kind::Notch, 0);
    CHECK(has(notch, 40 - 8 * std::sqrt(.5f), 8 * std::sqrt(.5f)));   // (a quarter circle about the corner itself, cut in)
    // (radius [tl, tr, br, bl]: only the top left rounded; a short list repeats its last)
    const auto one = cn::outline(40, 20, cn::radiiOf(json::array({ 6, 0, 0, 0 })), cn::Kind::Round, 0);
    CHECK(has(one, 40, 0));
    CHECK(has(one, 40, 20));
    CHECK(has(one, 0, 6));
    CHECK(has(one, 6, 0));
    CHECK(cn::radiiOf(json::array({ 3, 5 })) == std::array<float, 4>{ 3, 5, 5, 5 });
    // (in the draw list: a chamfered layer's outline its eight points)
    const json def = { { "size", { 40, 20 } },
                       { "layers",
                         json::array({ { { "shape", "rect" }, { "radius", 4 }, { "corner", "chamfer" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#404048" } } }) } } }) } };
    Headless t(def, 40, 20);
    const ooidget::Frame f = t.frame();
    size_t points = 0;
    for (const auto& s : *f.roots[0].body)
        for (const auto& o : *s.ops)
            if (const auto* sh = std::get_if<ooidget::ShapeOp>(&o.as)) points = sh->outline.size() / 2;
    CHECK(points == 8);
}

TEST_CASE("conic: its pixels computed - 0 up, clockwise, from its start; repeat; the page an image, not CSS", "[core][conic]")
{
    namespace d = ooidget_ui::dither;
    const json e = { { "type", "fill" }, { "conic", { { "from", 0 }, { "stops", json::array({ json::array({ 0, "#000000" }), json::array({ 1, "#ffffff" }) }) } } } };
    d::Spec sp;
    REQUIRE(d::computed(e, sp));
    CHECK(sp.amplitude == 0);
    // (a 20 x 20 box at the origin: right of the centre a quarter turn, below it a half, left three quarters)
    const auto px = d::pixels(e, 0, 0, 20, 20, 0, 0, 20, 20, 1, sp);
    const auto at = [&](int x, int y) { return (int)px[((size_t)y * 20 + x) * 4]; };
    CHECK(std::abs(at(19, 10) - 64) <= 3);
    CHECK(std::abs(at(10, 19) - 128) <= 3);
    CHECK(std::abs(at(0, 9) - 191) <= 4);
    json rep = e;
    rep["conic"]["repeat"] = 2;
    rep["conic"]["from"] = 90;
    const auto px2 = d::pixels(rep, 0, 0, 20, 20, 0, 0, 20, 20, 1, sp);
    CHECK(std::abs((int)px2[((size_t)19 * 20 + 10) * 4] - 128) <= 6);   // (below: a quarter turn past its start at the right, twice over)
    const std::vector<float> P = { 0, 0, 20, 0, 20, 20, 0, 20 };
    const auto r = ooidget::svgShapeEffects({ e }, P, { 0, 0, 20, 20 }, 1, "t", "", {}, {}, ooidget::SvgDevice{ 1 });
    CHECK(r.out.find("<image") != std::string::npos);
    CHECK(r.out.find("foreignObject") == std::string::npos);
}

TEST_CASE("backdrop: the matrix (saturate, brightness), the page's filter on the scene, the scene as uses of what was painted", "[core][backdrop]")
{
    namespace bd = ooidget_ui::backdrop;
    const auto id = bd::matrix(bd::of({ { "type", "backdrop" } }));
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 5; ++c) CHECK(id[r * 5 + c] == Catch::Approx(r == c ? 1.f : 0.f).margin(1e-6));
    const auto grey = bd::matrix(bd::of({ { "type", "backdrop" }, { "saturate", 0 }, { "brightness", 2 } }));
    CHECK(grey[0] == Catch::Approx(.426f));
    CHECK(grey[1] == Catch::Approx(1.43f));
    CHECK(grey[5] == Catch::Approx(.426f));   // (luminance, doubled)
    // (the CPU path: a flat colour stays itself through a blur; saturate 0 makes it grey)
    std::vector<uint32_t> px(20 * 20, 0xff3060c0u);
    bd::apply(px, 20, 20, 3, id);
    CHECK((px[210] & 0xffffff) == 0x3060c0u);
    std::vector<uint32_t> g(4, 0xffff0000u);
    bd::apply(g, 2, 2, 0, bd::matrix(bd::of({ { "type", "backdrop" }, { "saturate", 0 } })));
    CHECK(((g[0] >> 16) & 255) == ((g[0] >> 8) & 255));
    // (the page's: clipped to the outline, a filter of a blur and the matrix, over the scene given; the tint over it)
    const std::vector<float> P = { 10, 10, 50, 10, 50, 30, 10, 30 };
    const std::string m = ooidget::svgBackdrop({ { "type", "backdrop" }, { "blur", 8 }, { "tint", { { "color", "#ffffff" }, { "opacity", 0.1 } } } }, P, 1, "q", "<use href=\"#a\"/>");
    CHECK(m.find("<feGaussianBlur stdDeviation=\"4\"/>") != std::string::npos);
    CHECK(m.find("color-interpolation-filters=\"sRGB\"") != std::string::npos);
    CHECK(m.find("<g filter=\"url(#qf)\"><use href=\"#a\"/></g>") != std::string::npos);
    CHECK(m.find("opacity=\"0.1\"") != std::string::npos);
    CHECK(ooidget::svgBackdrop({ { "type", "backdrop" } }, P, 1, "q", "").empty());
    // (refraction: neutral past its width and outside, displaced towards the inside near the edge, most at it)
    const auto map = bd::refractionMap(P, 10, 10, 1, 40, 20, 4, 6);
    const auto at = [&](int i, int j, int k) { return (int)map[((size_t)j * 40 + i) * 4 + k]; };
    const auto R = [&](int i, int j) { return at(i, j, 0); };
    const auto G = [&](int i, int j) { return at(i, j, 1); };
    CHECK(R(20, 10) == 128);
    CHECK(G(20, 10) == 128);   // (the middle: 6 or more from every edge)
    CHECK(R(0, 10) > 200);
    CHECK(R(39, 10) < 56);
    CHECK(G(20, 0) > 200);   // (left edge pulled right, right edge left, top down)
    CHECK(R(3, 10) > 128);
    CHECK(R(3, 10) < R(0, 10));   // (less further in)
    std::vector<uint32_t> line(40 * 20);
    for (int j = 0; j < 20; ++j)
        for (int i = 0; i < 40; ++i) line[(size_t)j * 40 + i] = 0xff000000u | (uint32_t)i;
    bd::displace(line, 40, 20, map, 8);
    CHECK((line[10 * 40 + 20] & 255) == 20);
    CHECK((line[10 * 40 + 0] & 255) > 0);
    const std::string rm = ooidget::svgBackdrop({ { "type", "backdrop" }, { "refraction", { { "amount", 4 }, { "width", 6 } } } }, P, 1, "q", "<use href=\"#a\"/>", 1);
    CHECK(rm.find("<feDisplacementMap in=\"c\" in2=\"m\" scale=\"8\"") != std::string::npos);
    CHECK(rm.find("<feImage") != std::string::npos);
    // (the records: a panel, then a glass layer over it - its scene a use of the panel's element, which is given an id)
    const json def = { { "size", { 60, 40 } },
                       { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ff2a6d" } } }) } },
                                                 { { "shape", "rect" }, { "box", { 10, 10, 40, 20 } }, { "effects", json::array({ { { "type", "backdrop" }, { "blur", 6 } } }) } } }) } };
    Headless t(def, 60, 40);
    const ooidget::Frame f = t.frame();
    ooidget::SvgWriter w;
    ooidget::SvgDiff diff("p");
    const std::string rec = diff.update(f, 60, 40, w);
    CHECK(rec.find("<use href=\"#pu") != std::string::npos);
    CHECK(rec.find(std::string("\x1f") + "id" + "\x1f" + "pu") != std::string::npos);
}

TEST_CASE("layer filters: adjust's matrix as CSS's filter functions; blur and adjust over what the layer painted before them; grain", "[core][layerfilter]")
{
    namespace lf = ooidget_ui::layerfilter;
    const auto apply = [](const lf::Matrix& m, std::array<float, 3> c) {
        std::array<float, 3> o{};
        for (int r = 0; r < 3; ++r) o[r] = m[r * 5] * c[0] + m[r * 5 + 1] * c[1] + m[r * 5 + 2] * c[2] + m[r * 5 + 4];
        return o;
    };
    const auto id = lf::adjust(1, 1, 1, 0, 0, 0);
    for (int q = 0; q < 20; ++q) CHECK(id[q] == Catch::Approx(lf::identity()[q]).margin(1e-5));
    const auto inv = apply(lf::adjust(1, 1, 1, 0, 1, 0), { 0.f, .25f, 1.f });
    CHECK(inv[0] == Catch::Approx(1));
    CHECK(inv[1] == Catch::Approx(.75));
    CHECK(inv[2] == Catch::Approx(0).margin(1e-6));
    const auto con = apply(lf::adjust(1, 2, 1, 0, 0, 0), { .25f, .5f, .75f });   // (contrast 2: about the middle)
    CHECK(con[0] == Catch::Approx(0).margin(1e-6));
    CHECK(con[1] == Catch::Approx(.5));
    CHECK(con[2] == Catch::Approx(1));
    const auto gr = apply(lf::adjust(1, 1, 1, 0, 0, 1), { 1.f, 0.f, 0.f });
    CHECK(gr[0] == Catch::Approx(.2126));
    CHECK(gr[1] == Catch::Approx(.2126));
    CHECK(gr[2] == Catch::Approx(.2126));
    const auto hue = apply(lf::adjust(1, 1, 1, 360, 0, 0), { .3f, .6f, .9f });   // (a whole turn: as it was)
    CHECK(hue[0] == Catch::Approx(.3).margin(1e-4));
    CHECK(hue[2] == Catch::Approx(.9).margin(1e-4));
    // (turbulence: the same seed the same noise, another seed another; fractal noise within -1..1, not flat)
    const lf::Turbulence t0(0), t0b(0), t7(7);
    CHECK(t0(0, 3.3, 7.1, .5, .5, 2, true) == t0b(0, 3.3, 7.1, .5, .5, 2, true));
    CHECK(t0(0, 3.3, 7.1, .5, .5, 2, true) != t7(0, 3.3, 7.1, .5, .5, 2, true));
    double lo = 1, hi = -1;
    for (int i = 0; i < 400; ++i) {
        const double v = t0(0, i * .37, i * .11, .5, .5, 2, true);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    CHECK(lo >= -1);
    CHECK(hi <= 1);
    CHECK(hi - lo > .3);
    const auto px = lf::grain(0, 0, 1, 8, 8, 1, 0, true, .5);
    CHECK((px[9] >> 24) == 128u);
    CHECK(((px[9] >> 16) & 255) == ((px[9] >> 8) & 255));
    // (the page's: a blur wraps what came before it in its filter, clamp clips it to the shape; grain an feTurbulence clipped)
    const std::vector<float> P = { 0, 0, 20, 0, 20, 20, 0, 20 };
    const auto r = ooidget::svgShapeEffects(
        { { { "type", "fill" }, { "color", "#ff0000" } }, { { "type", "blur" }, { "radius", 4 }, { "edge", "clamp" } }, { { "type", "fill" }, { "color", "#00ff00" }, { "opacity", 0.5 } } }, P,
        { 0, 0, 20, 20 }, 1, "t", "");
    const size_t blurAt = r.out.find("filter=\"url(#te1x)\""), green = r.out.find("#00ff00");
    CHECK(blurAt != std::string::npos);
    CHECK(r.out.find("#ff0000") > blurAt);
    CHECK(green > r.out.find("#ff0000"));
    CHECK(r.out.rfind("</g>", green) != std::string::npos);
    CHECK(r.defs.find("<feGaussianBlur stdDeviation=\"2\"/>") != std::string::npos);
    CHECK(r.out.rfind("clip-path", blurAt) != std::string::npos);
    const auto adj = ooidget::svgShapeEffects({ { { "type", "fill" }, { "color", "#ff0000" } }, { { "type", "adjust" }, { "invert", 1 } } }, P, { 0, 0, 20, 20 }, 1, "t", "");
    CHECK(adj.defs.find("<feColorMatrix type=\"matrix\" values=\"-1 0 0 0 1") != std::string::npos);
    const auto gn = ooidget::svgShapeEffects({ { { "type", "fill" }, { "color", "#202024" }, { "grain", { { "amount", 0.1 }, { "size", 2 }, { "seed", 3 } } } } }, P, { 0, 0, 20, 20 }, 1, "t", "");
    CHECK(gn.defs.find("<feTurbulence type=\"fractalNoise\" baseFrequency=\"0.25\" numOctaves=\"2\" seed=\"3\"") != std::string::npos);
    CHECK(gn.out.find("#202024") < gn.out.find("filter=\"url(#te0n)\""));
    CHECK(gn.out.find("opacity=\"0.1\"") != std::string::npos);
}

TEST_CASE("repeat: a repeated gradient as plain stops over all it covers - no spreadMethod for any renderer", "[core][repeat]")
{
    namespace gr = ooidget_ui::gradient;
    const json stops = json::array({ json::array({ 0, "#000000" }), json::array({ 1, "#ffffff", 0.5 }) });
    const json lin = gr::expanded({ { "angle", 90 }, { "repeat", 3 }, { "stops", stops } }, false);
    CHECK(!lin.contains("repeat"));
    REQUIRE(lin["stops"].size() == 6);
    CHECK(lin["stops"][1][0].get<double>() == Catch::Approx(1.0 / 3));
    CHECK(lin["stops"][2][0].get<double>() == Catch::Approx(1.0 / 3));
    CHECK(lin["stops"][2][1] == "#000000");
    CHECK(lin["stops"][5][2] == 0.5);
    CHECK(lin["angle"] == 90);
    // (a radial centred: its box's corners 1.41 radii out - 3 periods a radius, so 5 to cover them, its radii grown to match)
    const json rad = gr::expanded({ { "repeat", 3 }, { "stops", stops } }, true);
    REQUIRE(rad["stops"].size() == 10);
    CHECK(rad["rx"].get<double>() == Catch::Approx(.5 * 5 / 3));
    CHECK(rad["ry"].get<double>() == Catch::Approx(.5 * 5 / 3));
    CHECK(gr::expanded({ { "stops", stops } }, true) == json({ { "stops", stops } }));   // (unrepeated: as it was)
    const std::vector<float> P = { 0, 0, 20, 0, 20, 20, 0, 20 };
    const auto r = ooidget::svgShapeEffects({ { { "type", "fill" }, { "linear", { { "repeat", 4 }, { "stops", stops } } } } }, P, { 0, 0, 20, 20 }, 1, "t", "");
    CHECK(r.defs.find("spreadMethod") == std::string::npos);
    CHECK(r.defs.find("offset=\"0.25000\"") != std::string::npos);
}

TEST_CASE("blend: the page's markup - mix-blend-mode on a blended layer and instance, isolation on an isolated one", "[core][blend]")
{
    ooidget::DrawNode n;
    n.isolated = true;
    n.blend = (uint8_t)ooidget_ui::blend::Mode::Multiply;
    CHECK(ooidget::svgNodeStyle(n) == "isolation:isolate;mix-blend-mode:multiply");
    ooidget::DrawNode p;
    CHECK(ooidget::svgNodeStyle(p).empty());
    ooidget::SvgWriter w;
    std::vector<ooidget::SvgWriter::Host> hosts;
    ooidget::DrawOp op;
    op.blend = (uint8_t)ooidget_ui::blend::Mode::Screen;
    ooidget::ShapeOp s;
    s.box = { 0, 0, 10, 10 };
    s.outline = { 0, 0, 10, 0, 10, 10, 0, 10 };
    s.effects = json::array({ { { "type", "fill" }, { "color", "#ffffff" } } });
    op.as = s;
    const std::string m = w.opMarkup(op, p, "x", hosts);
    CHECK(m.rfind("<g style=\"mix-blend-mode:screen\">", 0) == 0);
}

TEST_CASE("a slot no host draws: the placeholder's hatching in the slot's outline, its corners its radius - \"$key\" the view's", "[core][slot]")
{
    // (its radius from the view: written into the slot's op as a number, the host's to read)
    const json def = { { "size", { 120, 60 } }, { "state", { { "radius", 6 } } }, { "layers", json::array({ { { "slot", "wave" }, { "radius", "$radius" } } }) } };
    Headless t(def, 120, 60);
    const json ops = ooidget::toJson(t.frame())["ops"];
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["op"] == "host");
    CHECK(ops[0]["layer"]["radius"] == 6);
    // (the page's markup: a pattern of white lines filling the rounded outline, the name in grey)
    ooidget::SvgWriter w;
    std::vector<ooidget::SvgWriter::Host> hosts;
    ooidget::DrawNode n;
    ooidget::DrawOp op;
    op.rect = { 10, 10, 100, 40 };
    op.layer = { { "slot", "wave" }, { "radius", 6 } };
    op.as = ooidget::HostOp{ "slot", "wave", "", nullptr, 1 };
    const std::string m = w.opMarkup(op, n, "x", hosts);
    CHECK(m.find("<pattern id=\"xh\" width=\"8\" height=\"8\"") != std::string::npos);
    CHECK(m.find("stroke-opacity=\"0.14\"") != std::string::npos);
    CHECK(m.find("fill=\"url(#xh)\"") != std::string::npos);
    CHECK(m.find(">slot: wave</text>") != std::string::npos);
    CHECK(m.find("#9a9da3") != std::string::npos);
    const auto corners = [&](const std::string& s) {
        const size_t a = s.find("<path d=\"M", s.find("</defs>"));
        return std::count(s.begin() + (long long)a, s.begin() + (long long)s.find('"', a + 9), 'L');
    };
    CHECK(corners(m) > 8);   // (rounded: each corner a run of points)
    op.layer["radius"] = 0;
    CHECK(corners(w.opMarkup(op, n, "x", hosts)) == 3);   // (square: four points)
}

TEST_CASE("a menu asked for goes to the host, its answer to the part's menu(s, id)", "[core]")
{
    json def = { { "size", { 100, 40 } },
                 { "state", { { "picked", "" } } },
                 { "layers", kBoxLayer },
                 { "interaction", "({ context () { return { $menu: [{ id: 'a', label: 'A' }] } }, menu (s, id) { return { picked: id } } })" } };
    Headless t(def, 100, 40);
    t.frame();
    t.core.pointerMove(30, 10, t.now);
    CHECK(t.core.contextMenu(30, 10, t.now));
    t.frame();
    const auto cmds = t.core.takeCommands();
    REQUIRE(cmds.size() == 1);
    CHECK(cmds[0]["method"] == "$menu");
    CHECK(cmds[0]["params"]["items"][0]["id"] == "a");
    CHECK(cmds[0]["params"]["x"] == 30);
    CHECK(!t.core.state.contains("$menu"));
    CHECK(t.core.menuChosen(cmds[0]["from"], "a", t.now));
    CHECK(t.core.state["picked"] == "a");
}

namespace {
// (a list of two options, "a" and "b", the root focusable: each option with a $menu - Rename, Drop - and a title input only
// a key or "$edit" begins; its picks and renames written to the root)
json optionDef()
{
    return { { "size", { 50, 20 } },
             { "state", { { "id", "" }, { "title", "T" }, { "sel", "" }, { "picked", "" }, { "renamed", "" } } },
             { "aria", { { "selected", "s.sel === s.id" } } },
             { "layers", json::array({ kBoxLayer[0],
                                       { { "runs", json::array({ { { "text", "s.title" } } }) },
                                         { "box", { 0, 0, 50, 20 } },
                                         { "input", { { "text", true }, { "activate", "key" }, { "value", "s.title" }, { "commit", "({ renamed: v })" } } } } }) },
             { "interaction", "({ context () { return { $menu: [{ id: 'rename', label: 'Rename' }, { separator: true }, { id: 'drop', label: 'Drop' }] } },"
                              " menu (s, id) { return id === 'rename' ? { $edit: true } : { picked: s.id + ':' + id } } })" } };
}
json optionListDef()
{
    const json bind = { { "sel", "sel" }, { "picked", "picked" }, { "renamed", "renamed" } };
    const json def = { { "size", { 400, 300 } },   // (room for the menu at the pointer)
                       { "focusable", true },
                       { "state", { { "sel", "b" }, { "picked", "" }, { "renamed", "" } } },
                       { "layers", kBoxLayer },
                       { "children", json::array({ { { "use", "option" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 50 }, { "h", 20 } } }, { "props", { { "id", "a" } } }, { "bind", bind } },
                                                   { { "use", "option" }, { "frame", { { "l", 50 }, { "t", 0 }, { "w", 50 }, { "h", 20 } } }, { "props", { { "id", "b" } } }, { "bind", bind } } }) } };
    return def;
}
struct OptionList : Headless {
    OptionList() : Headless(optionListDef(), 400, 300)
    {
        kids["option"] = optionDef();
        core.drawsMenus = true;
        frame();
    }
};
}

TEST_CASE("a part's $menu drawn by the core when it draws menus: keys and the pointer pick, the part's menu(s, id) answers", "[core][menu]")
{
    OptionList t;
    t.core.pointerMove(20, 10, t.now);
    REQUIRE(t.core.contextMenu(20, 10, t.now));
    t.frame();
    CHECK(t.core.takeCommands().empty());   // (no "$menu" for the host: drawn here)
    json m = t.core.contextMenuShown();
    REQUIRE(m.is_object());
    CHECK(m["items"][0]["label"] == "Rename");
    CHECK(m["items"][1]["separator"] == true);
    CHECK(m["items"][2]["command"] == "drop");
    CHECK(m["box"][0] == 20);   // (at the pointer)
    CHECK(t.core.key(0x28, false, false, false, t.now += 1));   // (Down: Rename; Down again: past the separator, Drop)
    CHECK(t.core.key(0x28, false, false, false, t.now += 1));
    CHECK(t.core.contextMenuShown()["active"] == 2);
    CHECK(t.core.key(0x0D, false, false, false, t.now += 1));
    CHECK(t.core.contextMenuShown().is_null());
    CHECK(t.core.state["picked"] == "a:drop");

    t.core.contextMenu(20, 10, t.now += 1);   // (Escape closes it, nothing picked)
    CHECK(t.core.key(0x1B, false, false, false, t.now += 1));
    CHECK(t.core.contextMenuShown().is_null());

    t.core.state["picked"] = "";
    t.core.contextMenu(70, 10, t.now += 1);   // (Rename by the pointer: its "$edit" begins the input of the part)
    m = t.core.contextMenuShown();
    const float rowY = m["box"][1].get<float>() + 5 + 13;   // (the first row's middle: the panel's inset and half a row)
    t.core.pointerMove(m["box"][0].get<float>() + 20, rowY, t.now += 1);
    t.core.pointerDown(m["box"][0].get<float>() + 20, rowY, t.now += 1);
    t.core.pointerUp(m["box"][0].get<float>() + 20, rowY, t.now += 1);
    CHECK(t.core.contextMenuShown().is_null());
    REQUIRE(t.core.editing());
    t.frame();
    t.core.character(L'Z', t.now += 1);   // (its text all selected: replaced)
    t.core.key(0x0D, false, false, false, t.now += 1);
    CHECK(!t.core.editing());
    CHECK(t.core.state["renamed"] == "Z");
    CHECK(t.core.state["picked"] == "");
}

TEST_CASE("an input activated by key: no press begins it; F2 and the menu key go to the focused list's selected option", "[core][menu][input]")
{
    OptionList t;
    t.core.pointerDown(20, 10, t.now += 1);
    t.core.pointerUp(20, 10, t.now += 1);
    CHECK(!t.core.editing());   // (a press on it is its part's)
    t.core.focusIn(false);   // (the root focused, if the press did not: the options' inputs are no field to Tab to)
    CHECK(t.core.focusState().set);
    CHECK(t.core.focusState().focus.empty());
    REQUIRE(t.core.key(0x71, false, false, false, t.now += 1));   // (F2: the selected option's input, b's)
    REQUIRE(t.core.editing());
    t.frame();
    t.core.key(0x1B, false, false, false, t.now += 1);   // (Escape gives it up)
    CHECK(!t.core.editing());
    CHECK(t.core.state["renamed"] == "");
    REQUIRE(t.core.key(0x5D, false, false, false, t.now += 1));   // (the menu key: b's menu, at its centre)
    const json m = t.core.contextMenuShown();
    REQUIRE(m.is_object());
    CHECK(m["box"][0] == 75);
    CHECK(m["box"][1] == 10);
    t.core.key(0x0D, false, false, false, t.now += 1);   // (nothing highlighted: Enter does nothing, the menu stays)
    CHECK(t.core.contextMenuShown().is_object());
    t.core.key(0x28, false, false, false, t.now += 1);
    t.core.key(0x0D, false, false, false, t.now += 1);
    CHECK(t.core.editing());   // (Rename: b's input)
}

TEST_CASE("a disabled option's input: neither F2 on its list nor its own $edit begins it", "[core][menu][input]")
{
    OptionList t;
    t.def["children"][1]["props"]["disabled"] = true;   // (b, the selected one)
    t.frame();
    t.core.focusIn(false);
    CHECK(!t.core.key(0x71, false, false, false, t.now += 1));
    CHECK(!t.core.editing());
    REQUIRE(t.core.contextMenu(70, 10, t.now += 1));   // (its menu still opens; Rename does nothing)
    t.core.key(0x28, false, false, false, t.now += 1);
    t.core.key(0x0D, false, false, false, t.now += 1);
    CHECK(t.core.contextMenuShown().is_null());
    CHECK(!t.core.editing());
}

TEST_CASE("positional context supplies fresh receiver coordinates without hover", "[core][input]")
{
    json child = { { "frame", { { "l", 20 }, { "t", 5 }, { "w", 40 }, { "h", 20 } } },
                   { "state", { { "px", -1 }, { "py", -1 }, { "rx", -1 }, { "ry", -1 } } },
                   { "bind", { { "px", "px" }, { "py", "py" }, { "rx", "rx" }, { "ry", "ry" } } },
                   { "layers", kBoxLayer },
                   { "interaction", "({context(s,ui){return {px:ui.px,py:ui.py,rx:ui.rootX,ry:ui.rootY}}})" } };
    json def = { { "size", { 100, 40 } },
                 { "state", { { "px", -1 }, { "py", -1 }, { "rx", -1 }, { "ry", -1 } } },
                 { "layers", kBoxLayer },
                 { "children", json::array({ { { "use", "receiver" }, { "frame", child["frame"] }, { "bind", child["bind"] } } }) } };
    Headless t(def, 100, 40);
    t.kids["receiver"] = child;
    t.frame();
    CHECK(t.core.contextMenu(40, 15, t.now));
    t.frame();
    CHECK(t.core.state["px"] == 20);
    CHECK(t.core.state["py"] == 10);
    CHECK(t.core.state["rx"] == 40);
    CHECK(t.core.state["ry"] == 15);
    t.core.pointerMove(80, 30, t.now);
    CHECK(t.core.contextMenu(25, 10, t.now));
    t.frame();
    CHECK(t.core.state["px"] == 5);
    CHECK(t.core.state["py"] == 5);
    CHECK(t.core.state["rx"] == 25);
    CHECK(t.core.state["ry"] == 10);

    child.erase("interaction");
    def["interaction"] = "({context(s,ui){return {px:ui.px,py:ui.py,rx:ui.rootX,ry:ui.rootY}}})";
    Headless parent(def, 100, 40);
    parent.kids["receiver"] = child;
    parent.frame();
    CHECK(parent.core.contextMenu(40, 15, parent.now));
    parent.frame();
    CHECK(parent.core.state["px"] == 40);
    CHECK(parent.core.state["py"] == 15);
    CHECK(parent.core.state["rx"] == 40);
    CHECK(parent.core.state["ry"] == 15);
}

TEST_CASE("a method: by source with the root's view and its arguments, else the handler of its name", "[core]")
{
    json def = { { "size", { 100, 40 } }, { "state", { { "n", 1 } } }, { "layers", kBoxLayer }, { "interaction", "({ bump (s, a) { return { n: s.n + a.by } } })" } };
    Headless t(def, 100, 40);
    t.frame();
    CHECK(t.core.callMethod({}, "(s, a) => ({ n: s.n * a })", {}, 5, t.now));
    CHECK(t.core.state["n"] == 5);
    CHECK(t.core.callMethod({}, {}, "bump", { { "by", 2 } }, t.now));
    CHECK(t.core.state["n"] == 7);
    CHECK_FALSE(t.core.callMethod({}, {}, "none", json(), t.now));
}

TEST_CASE("the accessibility tree: a textbox's text, its parts and the current one, by expressions the compiler leaves to the script", "[core]")
{
    json def = { { "size", { 100, 40 } },
                 { "role", "tablist" },
                 { "state", { { "tabs", { "a", "b" } }, { "at", 1 } } },
                 { "layers", json::array() },
                 { "ariaItems", "s.tabs.map(t => ({ role: 'tab', label: t }))" },
                 { "ariaActive", "s.at" },
                 { "children", json::array({ { { "use", "field" }, { "bind", { { "t", "at" } } } } }) } };
    Headless t(def, 100, 40);
    t.kids["field"] = {
        { "size", { 50, 20 } },
        { "role", "textbox" },
        { "focusable", true },
        { "layers",
          json::array({ { { "runs", json::array({ { { "text", "String(s.t)" } } }) }, { "input", { { "text", true }, { "value", "String(s.t)" } } }, { "size", 12 }, { "box", { 0, 0, 50, 20 } } } }) }
    };
    t.frame();
    const json a = t.core.accessibility();
    CHECK(a["items"].size() == 2);
    CHECK(a["items"][1]["label"] == "b");
    CHECK(a["active"] == 1);
    CHECK(a["children"][0]["text"] == "1");
}

TEST_CASE("findAll: every shown node whose state holds a key, its state and box in drawing order; hidden ones left out", "[core]")
{
    json def = { { "size", { 100, 40 } },
                 { "state", { { "a", "amount" }, { "b", "res" }, { "c", "drive" }, { "show", false } } },
                 { "layers", kBoxLayer },
                 { "children", json::array({ { { "use", "knob" }, { "x", 0 }, { "bind", { { "param", "a" } } } },
                                             { { "use", "knob" }, { "x", 40 }, { "bind", { { "param", "b" } } } },
                                             { { "use", "knob" }, { "x", 80 }, { "bind", { { "param", "c" } } }, { "when", "s.show" } } }) } };
    Headless t(def, 100, 40);
    t.kids["knob"] = { { "size", { 20, 20 } }, { "state", { { "param", "" } } }, { "layers", kBoxLayer } };
    t.frame();
    const auto found = t.core.findAll("param");
    REQUIRE(found.size() == 2);
    CHECK(found[0].first["param"] == "amount");
    CHECK(found[0].second.x == 0);
    CHECK(found[0].second.w == 20);
    CHECK(found[1].first["param"] == "res");
    CHECK(found[1].second.x == 40);
    CHECK(t.core.findAll("none").empty());
    t.core.state["show"] = true;
    t.frame();
    REQUIRE(t.core.findAll("param").size() == 3);
    CHECK(t.core.findAll("param")[2].first["param"] == "drive");
}

TEST_CASE("a tooltip is about the region under the pointer, else its part", "[core]")
{
    json def = { { "size", { 100, 40 } }, { "tooltip", "'hi'" }, { "layers", kBoxLayer }, { "regions", { { "left", { 10, 5, 20, 10 } } } }, { "interaction", "({})" } };
    Headless t(def, 100, 40);
    t.frame();
    std::string text;
    ooidget::Rect r;
    t.core.pointerMove(15, 8, t.now);
    t.frame();
    REQUIRE(t.core.tooltip(text, r));
    CHECK(r.x == 10);
    CHECK(r.y == 5);
    CHECK(r.w == 20);
    t.core.pointerMove(80, 30, t.now);
    t.frame();
    REQUIRE(t.core.tooltip(text, r));
    CHECK(r.x == 0);
    CHECK(r.w == 100);
}

TEST_CASE("tooltipBeside: read with the region's tooltip, not with a live one; what is no number leaves it under", "[core]")
{
    json def = { { "size", { 100, 40 } },         { "tooltip", "'hi'" },   { "tooltipBeside", "s.past" },
                 { "state", { { "past", 12 } } }, { "layers", kBoxLayer }, { "regions", { { "left", { 10, 5, 20, 10 } } } },
                 { "interaction", "({})" } };
    Headless t(def, 100, 40);
    t.frame();
    std::string text;
    ooidget::Rect r;
    float beside = -1;
    t.core.pointerMove(15, 8, t.now);
    t.frame();
    REQUIRE(t.core.tooltip(text, r, &beside));
    CHECK(beside == 12);
    CHECK(r.x == 10);
    t.def["tooltipBeside"] = "'x'";
    beside = 5;
    t.frame();
    REQUIRE(t.core.tooltip(text, r, &beside));
    CHECK(beside == -1);
}

TEST_CASE("takesInput: a part that takes a press, not the root", "[core]")
{
    json def = { { "size", { 100, 40 } }, { "layout", { { "dir", "row" } } }, { "layers", json::array() }, { "children", json::array({ { { "use", "c" }, { "basis", 20 } } }) } };
    Headless t(def, 100, 40);
    t.kids["c"] = { { "size", { 20, 40 } }, { "layers", kBoxLayer }, { "interaction", "({ click() {} })" } };
    t.frame();
    CHECK(t.core.takesInput(5, 5));
    CHECK(!t.core.takesInput(80, 5));
}

TEST_CASE("ui.ctrl, ui.alt, ui.button in a kept drawing: a change is seen", "[core]")
{
    json def = { { "size", { 100, 40 } }, { "layers", json::array({ { { "text", "'' + ui.ctrl + ui.alt + ui.button" } } }) } };
    Headless t(def, 100, 40);
    const auto text = [&] {
        const std::string j = ooidget::toJson(t.frame()).dump();
        return j;
    };
    const std::string plain = text();
    CHECK(text() == plain);
    t.core.setModifiers(false, true);
    const std::string ctrl = text();
    CHECK(ctrl != plain);
    t.core.setModifiers(false, false, true);
    const std::string alt = text();
    CHECK(alt != ctrl);
    CHECK(alt != plain);
    t.core.setModifiers(false, false);
    CHECK(text() == plain);
    t.core.setButton(1);
    CHECK(text() != plain);
}

TEST_CASE("a kept layer's computed property: a shape's colour from ui.ctrl, ui.alt, ui.button follows, its neighbours kept", "[core]")
{
    for (const bool compiled : { true, false }) {   // (the view from the compiled expressions, or from the script: wasm and native both have both)
        const json fill = { { "type", "fill" }, { "colorExpr", "ui.button === 1 ? '#0000ff' : ui.alt ? '#00ff00' : ui.ctrl ? '#ff0000' : '#808080'" } };
        json def = { { "size", { 100, 40 } },
                     { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#101010" } } }) } },
                                               { { "shape", "rect" }, { "effects", json::array({ fill }) } } }) } };
        Headless t(def, 100, 40);
        t.core.compiled = compiled;
        const auto colour = [&] {   // (settled: kept by then, as a drawn one is)
            t.frame();
            t.frame();
            const json ops = ooidget::toJson(t.frame())["ops"];
            CHECK(ops[0]["effects"][0]["color"] == "#101010");
            return ops[1]["effects"][0]["color"].get<std::string>();
        };
        CHECK(colour() == "#808080");
        t.core.setModifiers(false, true);
        CHECK(colour() == "#ff0000");
        t.core.setModifiers(false, false, true);
        CHECK(colour() == "#00ff00");
        t.core.setModifiers(false, false);
        CHECK(colour() == "#808080");
        t.core.setButton(1);
        CHECK(colour() == "#0000ff");
    }
}

TEST_CASE("a path's numbers as printf's %.3f has them, without printf", "[core]")
{
    const auto printed = [](double v) {
        char b[48];
        std::snprintf(b, sizeof b, "%.3f", v);
        std::string t = b;
        while (t.size() > 1 && t.back() == '0') t.pop_back();
        if (t.back() == '.') t.pop_back();
        return t == "-0" ? std::string("0") : t;
    };
    for (const double v : { 0.0, -0.0, 1.0, -1.0, 0.1, 0.0004, 0.0005, -0.0004, 1.0005, 2.5, 1234.5678, -1234.5678, 62.1235, 1e9, 1e15, 1e18, 0.1 + 0.2 }) CHECK(ooidget::svgNum(v) == printed(v));
    uint64_t r = 88172645463325252ull;
    for (int i = 0; i < 200000; ++i) {
        r ^= r << 13;
        r ^= r >> 7;
        r ^= r << 17;
        const double v = i % 2 ? ((double)(r % 200000000) - 1e8) / 1e5 : (float)(((double)(r % 20000000) - 1e7) / 7e3);   // (decimal ones, and floats as outlines hold them)
        if (ooidget::svgNum(v) != printed(v)) { FAIL(v); }
    }
}

TEST_CASE("a path's numbers read as strtof reads them", "[core]")
{
    for (const char* t : { "0", "-0", "1", "-1.5", ".5", "62.123", "1e3", "1.5e-2", "0.1", "123456789012345", "1234567890123456789.5", "3.", "2.5.5" }) {
        const std::string d = t;
        size_t i = 0;
        char* e = nullptr;
        const float want = std::strtof(t, &e);
        CHECK(ooidget::detail::pathNumber(d, i) == want);
        CHECK(i == (size_t)(e - t));
    }
    uint64_t r = 88172645463325252ull;
    for (int n = 0; n < 200000; ++n) {
        r ^= r << 13;
        r ^= r >> 7;
        r ^= r << 17;
        char b[32];
        std::snprintf(b, sizeof b, "%.*f", (int)(r % 8), ((double)(r >> 20) / 1e9) - 5000);
        const std::string d = b;
        size_t i = 0;
        if (ooidget::detail::pathNumber(d, i) != std::strtof(b, nullptr)) FAIL(d);
    }
}

TEST_CASE("the expressions widgets write: local functions and arrows called at once compile, and agree with the script", "[core]")
{
    using namespace ooidget_ui;
    ooidget_ui::Script script;
    const std::string sources[] = { "(x => x * 2)(s.a)", "(() => { const f = v => v.toFixed(2); const g = (a, b) => f(a) + ' ' + f(b); return g(s.a, 1.5) })()",
                                    "(() => { const K = (t => t + 1); return K(K(s.a)) })()", "(() => { const m = 3, h = (s) => s * m; return h(s.a) })()" };
    const json state = { { "a", 2.5 } };
    for (const auto& src : sources) {
        const auto f = wexpr::cached(src);
        REQUIRE(f);
        REQUIRE(script.load("k", "({ f(s) { return (" + src + ") } })"));
        CHECK((*f)(wexpr::Scope{ &state }).toJson() == json::parse(script.call("k", "f", "[" + state.dump() + "]")));
    }
    CHECK(wexpr::readsOf("(() => { const m = 3; return m + s.a })()")->others == false);
    CHECK(wexpr::readsOf("m.k + s.a")->others);
}

TEST_CASE("an outline of the state alone is made once while its keys stay", "[core]")
{
    using namespace ooidget::detail;
    const json def = { { "layers", json::array({ { { "pathExpr", "'M' + s.a + ' 0'" } } }) } };
    const DefExprs d = compileDef(def);
    REQUIRE(d.layers[0].pathReads);
    const json u = json::object(), m = json::object();
    json s = { { "a", 1 }, { "other", 1 } };
    CHECK(nativeView(d, s, u, m)["path"][0] == "M1 0");
    const uint64_t key = d.layers[0].pathKey;
    s["other"] = 2;
    CHECK(nativeView(d, s, u, m)["path"][0] == "M1 0");
    CHECK(d.layers[0].pathKey == key);
    s["a"] = 2;
    CHECK(nativeView(d, s, u, m)["path"][0] == "M2 0");
    CHECK_FALSE(compileDef(json{ { "layers", json::array({ { { "pathExpr", "'M' + m.k" } } }) } }).layers[0].pathReads);
}

TEST_CASE("what ui a definition reads, read from its sources", "[core]")
{
    using namespace ooidget::detail;
    CHECK(uiReadsOfSource("s.a + 1") == 0);
    CHECK(uiReadsOfSource("build + guide.ui2 + s.ui") == 0);
    CHECK(uiReadsOfSource("ui.hover ? 1 : 0") == UiHover);
    CHECK(uiReadsOfSource("ui.ctrl && ui?.px") == (UiCtrl | UiPointer));
    CHECK(uiReadsOfSource("f(ui)") == UiAll);
    CHECK(uiReadsOfSource("ui[k]") == UiAll);
    CHECK(uiReadsOfSource("ui.somethingNew") == UiAll);
}

TEST_CASE("a pointer moving over a part: asks the script nothing, draws nothing new, unless it reads where the pointer is", "[core]")
{
    const json fill = json::array({ { { "type", "fill" }, { "color", "#808080" } } });
    json def = { { "size", { 100, 40 } },
                 { "state", { { "a", 1 } } },
                 { "light", "s.a * 200" },
                 { "motions", { { "k", { { "follow", "ui.hover ? 1 : 0" }, { "duration", 50 } } } } },
                 { "layers", json::array({ { { "shape", "rect" }, { "opacityExpr", "m.k" }, { "effects", fill } }, { { "text", "'' + s.a" } } }) } };
    const auto calls = [](Headless& t) {
        int all = 0;
        for (const auto& [fn, c] : t.core.jsCalls) all += c;
        t.core.jsCalls.clear();
        return all;
    };
    Headless t(def, 100, 40);
    t.core.compiled = false;   // (every view from the script: what a formula part has)
    for (int i = 0; i < 3; ++i) t.frame();
    CHECK(t.core.pointerMove(10, 10, t.now));   // (on it: hover, a change)
    t.now += 200;
    for (int i = 0; i < 20; ++i) t.frame();
    calls(t);
    const size_t views = t.core.scriptViews;
    for (int x = 11; x < 50; ++x) {
        CHECK_FALSE(t.core.pointerMove((float)x, 10, t.now));
        t.frame();
    }
    CHECK(calls(t) == 0);
    CHECK(t.core.scriptViews == views);

    json follows = { { "size", { 100, 40 } }, { "layers", json::array({ { { "text", "'' + ui.x" } } }) } };
    Headless p(follows, 100, 40);
    p.frame();
    CHECK(p.core.pointerMove(10, 10, p.now));
    const std::string at10 = ooidget::toJson(p.frame()).dump();
    CHECK(p.core.pointerMove(20, 10, p.now));
    CHECK(ooidget::toJson(p.frame()).dump() != at10);

    t.core.state["a"] = 2;
    t.frame();   // (a change of state is asked about)
    CHECK(t.core.jsCalls.count("__light"));
    CHECK(t.core.jsCalls.count("__motion"));
    CHECK(t.core.jsCalls.count("__view"));
    t.core.pointerMove(-100, -100, t.now);
    calls(t);
    t.frame();   // (the pointer off it: the motion's target asked again)
    CHECK(t.core.jsCalls.count("__motion"));
}

TEST_CASE("the kept drawing of a use layer is its component's: two drawn components with no script of their own do not share it", "[core]")
{
    json def = { { "size", { 100, 40 } }, { "state", { { "which", "a" } } }, { "layers", json::array({ { { "use", "$which" } } }) } };
    Headless t(def, 100, 40);
    t.kids["a"] = { { "size", { 100, 40 } }, { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ff0000" } } }) } } }) } };
    t.kids["b"] = { { "size", { 100, 40 } }, { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#0000ff" } } }) } } }) } };
    const std::string a = ooidget::toJson(t.frame()).dump();
    t.core.state["which"] = "b";
    CHECK(ooidget::toJson(t.frame()).dump() != a);
    t.core.state["which"] = "a";
    CHECK(ooidget::toJson(t.frame()).dump() == a);
}

TEST_CASE("what a pointer sweep costs on native: fl_volume, in ms a move", "[.bench]")
{
    std::ifstream f(std::getenv("OOIDGET_BENCH_COMPONENT"));
    std::string text((std::istreambuf_iterator<char>(f)), {});
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    Headless t(Core::runtimeWidget(json::parse(text), "fl_volume", nullptr), 124, 124);
    for (int i = 0; i < 3; ++i) t.frame();
    const auto start = std::chrono::steady_clock::now();
    const int moves = 2000;
    for (int m = 0; m < moves; ++m) {
        const float u = (float)(m % 240) / 240;
        t.core.pointerMove(u < .5f ? 248 * u * 2 - 62 : 186 - 248 * (u - .5f) * 2, 62, t.now);
        t.frame();
    }
    printf("native fl_volume: %.3f ms a move\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / moves);
}

// A whole page's frame, as a host draws one (BenchPage.h): layout and the draw list each frame, still and with one value
// moving; the median of the frames, in ms
TEST_CASE("what a page's frame costs: layout and the draw list, still and with a value moving", "[.bench]")
{
    const auto page = bench::loadPage();
    REQUIRE(page);
    const auto resolve = page->resolve();
    Core core;
    core.tokens = page->tokens;
    core.fillArea = true;
    double now = 0;
    for (int i = 0; i < 5; ++i) {
        now += 16;
        core.frame(page->root, page->area, resolve, 1, 1, now);
    }   // (warmed: scripts loaded, expressions compiled)
    std::printf("frame / layout / draw list\n");
    bench::runStillAndMoving(*page, core, [&](bool last) {
        now += 16;
        const auto t0 = bench::Clock::now();
        core.layoutAt(page->root, page->area, resolve, 1, 1, now);
        const auto t1 = bench::Clock::now();
        const ooidget::Frame fr = core.evaluate();
        const auto t2 = bench::Clock::now();
        if (last) {
            size_t nodes = 0, live = 0, kept = 0, slots = 0;
            std::function<void(const ooidget::DrawNode&)> count = [&](const ooidget::DrawNode& n) {
                ++nodes;
                live += !n.keepable;
                kept += n.keep;
                for (const auto& s : *n.body)
                    for (const auto& op : *s.ops)
                        if (const auto* h = std::get_if<ooidget::HostOp>(&op.as); h && h->kind == "slot") ++slots;
                for (const auto& k : n.kids) count(k);
            };
            for (const auto& r : fr.roots) count(r);
            std::printf("  %zu nodes: %zu never kept, %zu kept; %zu slots\n", nodes, live, kept, slots);
        }
        return std::vector<double>{ bench::ms(t0, t2), bench::ms(t0, t1), bench::ms(t1, t2) };
    });
    if (!core.error.empty()) std::printf("error: %s\n", core.error.c_str());
}

TEST_CASE("resize glide: each part eased from where it was over 220 ms, ease-out cubic; none under reduced motion", "[core]")
{
    json def = {
        { "size", { 100, 40 } }, { "layout", { { "dir", "row" } } }, { "layers", json::array() }, { "children", json::array({ { { "use", "c" }, { "flex", 1 } }, { { "use", "c" }, { "flex", 1 } } }) }
    };
    Headless t(def, 200, 40);
    t.kids["c"] = { { "size", { 10, 10 } }, { "layers", kBoxLayer } };
    t.core.fillArea = true;
    t.core.resizeGlide = true;
    const auto second = [&] { return t.core.boxes()["1"][0].get<float>(); };
    double when = 0;
    const auto at = [&](double ms) {
        t.now = when + ms - 16;
        t.frame(0);
    };
    t.frame(0);
    CHECK(second() == Catch::Approx(100));
    t.w = 400;
    when = t.now;
    at(0);
    CHECK(second() == Catch::Approx(100));
    CHECK(t.core.animating());
    at(110);
    CHECK(second() == Catch::Approx(100 + 100 * .875));
    CHECK(t.core.animating());
    at(220);
    CHECK(second() == Catch::Approx(200));
    at(236);
    CHECK_FALSE(t.core.animating());
    t.core.reducedMotion = true;
    t.w = 100;
    t.frame(0);
    CHECK(second() == Catch::Approx(50));
    CHECK_FALSE(t.core.animating());
}

TEST_CASE("core: a frame only the script can evaluate takes its scope as values, not text, fresh at each call", "[core][script]")
{
    // (a repeated child placed by an expression of all it binds, which changes it: each call has its own copy)
    const json root = json::parse(
        R"J({"size":[200,100],"state":{"words":[]},"children":[{"use":"row","each":"words","bind":{"words":"words"},"frameItem":{"l":0,"t":"s.index * 10","w":"(s.words.push(''), s.words.filter(Boolean).length + s.words.length)","h":10}}]})J");
    const json row = json::parse(R"J({"size":[200,10]})J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "row" ? &row : nullptr; };
    Core core;
    core.fillArea = true;
    json words = json::array();
    for (int i = 0; i < 20; ++i) words.push_back(std::string(1000, 'w'));
    core.state = { { "words", words } };
    core.frame(root, { 0, 0, 200, 300 }, resolve, 1, 1, 16);
    core.frame(root, { 0, 0, 220, 300 }, resolve, 1, 1, 32);
    const auto boxes = core.kidBoxes(0);
    REQUIRE(boxes.size() == 20);
    for (const auto& box : boxes) CHECK(box.w == 41);   // (20 words, and one more of its own)
    CHECK(core.state["words"].size() == 20);
    CHECK(core.error.empty());
    CHECK(core.work()["jsBytes"].get<size_t>() < 20000);   // (a call's scope as text alone is more)
}

TEST_CASE("core: a click with no drawing: state, command and focus request come out", "[core]")
{
    Core c;
    layout(c, toggle, 0);
    CHECK(c.regionAt(30, 10) == "knob");
    CHECK(c.regionAt(5, 10).empty());
    std::string path;
    REQUIRE(c.hit(5, 5, path));
    CHECK(path.empty());
    CHECK_FALSE(c.hit(100, 100, path));
    CHECK(c.pointerDown(5, 5, 1));
    CHECK(c.pointerUp(5, 5, 2));
    CHECK(c.state["on"] == true);
    const auto cmds = c.takeCommands();
    REQUIRE(cmds.size() == 1);
    CHECK(cmds[0]["method"] == "toggled");
    CHECK(cmds[0]["params"]["to"] == true);
    CHECK(c.takeCommands().empty());
    // (pressing focuses it already: nothing further asked by the behaviour's $focus)
    CHECK(c.focusState().focus.empty());
    CHECK(c.focusState().set);
}

namespace {
constexpr int kTab = 0x09;
const json lone = json::parse(R"J({ "size": [40, 20], "focusable": true, "state": { "v": 0 }, "layers": [],
  "interaction": "({ key(s, k) { if (k.key === 'ArrowUp') return { v: s.v + 1 } } })" })J");
const json three =
    json::parse(R"J({ "size": [40, 20], "children": [ { "use": "cell", "frame": [0, 0, 10, 20] }, { "use": "cell", "frame": [10, 0, 10, 20] }, { "use": "cell", "frame": [20, 0, 10, 20] } ] })J");
const json cell = json::parse(R"J({ "focusable": true, "layers": [] })J");
const Core::Resolve cells = [](const std::string& n) -> const json* { return n == "cell" ? &cell : nullptr; };
const json caps = json::parse(R"J({ "size": [40, 20], "focusable": true, "state": { "caps": false }, "layers": [],
  "interaction": "({ key(s, k) { if (k.key === 'CapsLock') return { caps: !s.caps } } })" })J");
constexpr int kCapsLock = 0x14;
}

TEST_CASE("keys: Caps Lock is offered to the focused part as 'CapsLock', and toggles on each press", "[core][keys]")
{
    Core c;
    layout(c, caps, 0);
    CHECK(c.key(kTab, false, false, false, 1));   // (the focus onto it)
    REQUIRE(c.key(kCapsLock, false, false, false, 2));
    CHECK(c.state["caps"] == true);
    CHECK(c.key(kCapsLock, false, false, false, 3));
    CHECK(c.state["caps"] == false);
}

TEST_CASE("focus: Tab past a lone focusable leaves the widget, cleared and reported; the next Tab comes back to it", "[core][focus]")
{
    Core c;
    layout(c, lone, 0);
    CHECK(c.takeFocusLeft() == 0);
    CHECK(c.key(kTab, false, false, false, 1));
    CHECK(c.focusState().set);
    CHECK(c.takeFocusLeft() == 0);   // (in: on it)
    CHECK(c.key(kTab, false, false, false, 2));   // (shown changed: its ring gone)
    CHECK_FALSE(c.focusState().set);
    CHECK_FALSE(c.focusState().visible);
    CHECK(c.takeFocusLeft() == 1);
    CHECK(c.takeFocusLeft() == 0);
    CHECK_FALSE(c.key(0x26, false, false, false, 3));
    CHECK(c.state["v"] == 0);   // (no focus: a key goes nowhere)
    CHECK(c.key(kTab, false, false, false, 4));
    CHECK(c.focusState().set);
    CHECK(c.key(0x26, false, false, false, 5));
    CHECK(c.state["v"] == 1);
    CHECK(c.key(kTab, true, false, false, 6));
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == -1);   // (Shift+Tab, before its first)
}

TEST_CASE("focus: pressed, then Tab: past the last, out", "[core][focus]")
{
    Core c;
    layout(c, lone, 0);
    c.pointerDown(5, 5, 1);
    c.pointerUp(5, 5, 2);
    CHECK(c.focusState().set);
    CHECK(c.key(kTab, false, false, false, 3));
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == 1);
}

TEST_CASE("focus: keyboard traversal reveals fields in a scroll viewport", "[core][focus][scroll]")
{
    const json def = json::parse(R"J({"size":[100,40],"state":{"scrollY":0},"clip":true,
      "scroll":{"y":"s.scrollY"},"wheelScroll":{"y":"scrollY"},"layout":{"dir":"column"},
      "children":[{"use":"cell","each":"rows","basis":20}],"layers":[]})J");
    Core c;
    c.fillArea = true;
    c.state = { { "scrollY", 0 }, { "rows", json::array({ 1, 2, 3, 4, 5 }) } };
    const auto frame = [&] { c.stepHeadless(def, { 0, 0, 100, 40 }, cells, 1, 1, 0); };
    frame();
    for (int i = 0; i < 2; ++i) {
        CHECK(c.key(kTab, false, false, false, i + 1));
        frame();
        CHECK(c.state["scrollY"] == 0);
    }
    CHECK(c.key(kTab, false, false, false, 3));
    frame();
    CHECK(c.state["scrollY"] == 20);
    CHECK(c.key(kTab, false, false, false, 4));
    frame();
    CHECK(c.state["scrollY"] == 40);
    CHECK(c.key(kTab, false, false, false, 5));
    frame();
    CHECK(c.state["scrollY"] == 60);
    CHECK(c.key(kTab, true, false, false, 6));
    frame();
    CHECK(c.state["scrollY"] == 60);
    CHECK(c.key(kTab, true, false, false, 7));
    frame();
    CHECK(c.state["scrollY"] == 40);
    CHECK(c.state["rows"] == json::array({ 1, 2, 3, 4, 5 }));
}

TEST_CASE("focus: reveal uses bound scroll state through nested viewports", "[core][focus][scroll]")
{
    const json inner = json::parse(R"J({"size":[100,60],"state":{"scrollY":0,"rows":[]},"clip":true,
      "scroll":{"y":"s.scrollY"},"wheelScroll":{"y":"scrollY"},"layout":{"dir":"column"},
      "children":[{"use":"cell","each":"rows","basis":20}]})J");
    const json outer = json::parse(R"J({"size":[100,80],"state":{"outerY":0,"innerY":0,"rows":[1,2,3,4,5,6]},
      "clip":true,"scroll":{"y":"s.outerY"},"wheelScroll":{"y":"outerY"},
      "children":[{"use":"inner","frame":{"l":0,"t":80,"w":100,"h":60},"bind":{"scrollY":"innerY","rows":"rows"}}]})J");
    const Core::Resolve resolve = [&](const std::string& name) -> const json* { return name == "inner" ? &inner : name == "cell" ? &cell : nullptr; };
    Core c;
    c.fillArea = true;
    const auto frame = [&] { c.stepHeadless(outer, { 0, 0, 100, 80 }, resolve, 1, 1, 0); };
    frame();
    CHECK(c.key(kTab, false, false, false, 1));
    frame();
    CHECK(c.state["outerY"] == 20);
    CHECK(c.state["innerY"] == 0);
    for (int i = 2; i <= 4; ++i) {
        CHECK(c.key(kTab, false, false, false, i));
        frame();
    }
    CHECK(c.state["outerY"] == 60);
    CHECK(c.state["innerY"] == 20);
}

TEST_CASE("focus: horizontal reveal respects zoom and oversized fields", "[core][focus][scroll]")
{
    const json def = json::parse(R"J({"size":[60,20],"state":{"scrollX":0,"rows":[1,2,3,4]},"clip":true,
      "scroll":{"x":"s.scrollX"},"wheelScroll":{"x":"scrollX"},"layout":{"dir":"row"},
      "children":[{"use":"cell","each":"rows","basis":30}]})J");
    for (const float zoom : { 1.f, 2.f }) {
        Core c;
        c.fillArea = true;
        const auto frame = [&] { c.stepHeadless(def, { 10, 20, 60 * zoom, 20 * zoom }, cells, zoom, 1, 0); };
        frame();
        for (int i = 0; i < 3; ++i) {
            CHECK(c.key(kTab, false, false, false, i + 1));
            frame();
        }
        CHECK(c.state["scrollX"] == 30);
    }
    json wide = def;
    wide["children"][0]["basis"] = 100;
    Core c;
    c.fillArea = true;
    const auto frame = [&] { c.stepHeadless(wide, { 0, 0, 60, 20 }, cells, 1, 1, 0); };
    frame();
    CHECK(c.key(kTab, false, false, false, 1));
    frame();
    CHECK(c.state["scrollX"] == 0);
    CHECK(c.key(kTab, false, false, false, 2));
    frame();
    CHECK(c.state["scrollX"] == 100);
}

TEST_CASE("focus: Tab through instances in tree order, then out; entering lands on the first, or the last coming back", "[core][focus]")
{
    Core c;
    c.fillArea = true;
    c.stepHeadless(three, area, cells, 1, 1, 0);
    const auto at = [&] { return c.focusState().focus; };
    CHECK(c.key(kTab, false, false, false, 1));
    const std::string first = at();
    CHECK(c.key(kTab, false, false, false, 2));
    const std::string second = at();
    CHECK(second != first);
    CHECK(c.key(kTab, false, false, false, 3));
    CHECK(at() != second);
    CHECK(c.takeFocusLeft() == 0);
    CHECK(c.key(kTab, false, false, false, 4));
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == 1);
    CHECK(c.focusIn(true));
    const std::string last = at();
    CHECK(last != first);
    CHECK(c.focusState().visible);   // (the host's Shift+Tab, into it)
    CHECK_FALSE(c.focusIn(false));
    CHECK(at() == last);   // (focused already: stays)
    c.focusOut();
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == 0);   // (the host took it away: nothing to report)
    CHECK(c.focusIn(false));
    CHECK(at() == first);
    CHECK(c.key(kTab, true, false, false, 5));
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == -1);
}

TEST_CASE("focus: Tab out of an edit commits it and moves on", "[core][focus]")
{
    const json f = json::parse(
        R"J({ "size": [40, 20], "focusable": true, "state": { "t": "ab" }, "layers": [ { "runs": [ { "text": "s.t" } ], "box": [0, 0, 40, 20], "input": { "text": true, "value": "s.t", "commit": "({ t: v })" } } ] })J");
    Core c;
    layout(c, f, 0);
    c.pointerDown(5, 5, 1);
    c.pointerUp(5, 5, 2);
    REQUIRE(c.editing());
    CHECK(c.key(kTab, false, false, false, 3));
    CHECK_FALSE(c.editing());
    CHECK_FALSE(c.focusState().set);
    CHECK(c.takeFocusLeft() == 1);
}

TEST_CASE("focus: with nothing focusable Tab is not used", "[core][focus]")
{
    Core c;
    layout(c, toggle, 0);
    CHECK_FALSE(c.key(kTab, false, false, false, 1));
    CHECK(c.takeFocusLeft() == 0);
    CHECK_FALSE(c.focusIn(false));
}

TEST_CASE("svg: a shape's effects as elements, shared with native's document", "[svg]")
{
    const std::vector<float> square{ 0, 0, 10, 0, 10, 10, 0, 10 };
    const std::vector<json> es{ json::parse(R"({ "type": "fill", "color": "#ff0000" })"), json::parse(R"({ "type": "dropShadow", "color": "#00000080", "blur": 2, "y": 1 })") };
    const auto m = ooidget::svgShapeEffects(es, square, { 0, 0, 10, 10 }, 1, "p", "");
    CHECK(m.out.find(R"(<path d="M0 0L10 0L10 10L0 10Z" fill="#ff0000" opacity="1"/>)") != std::string::npos);
    CHECK(m.out.find(R"J(filter="url(#pe1f)")J") != std::string::npos);
    CHECK(m.defs.find(R"(<filter id="pe1f")") != std::string::npos);
    CHECK(ooidget::svgNum(1.2304) == "1.23");
    CHECK(ooidget::svgNum(-0.0001) == "0");
    CHECK(ooidget::svgNum(10) == "10");
}

TEST_CASE("invalid root dimensions report an error instead of accessing missing array values", "[core]")
{
    for (const json size : { json::array(), json::array({ 24 }), json(), json::array({ "{missing.width}", 24 }) }) {
        CAPTURE(size.dump());
        ooidget::Core core;
        CHECK_THROWS_AS(core.frame(json{ { "size", size } }, { 0, 0, 100, 100 }, {}, 1, 1, 0), std::runtime_error);
    }
}

TEST_CASE("svg: joinContours - a flat path layer's contours one path, as the web writes them; each its own otherwise", "[svg]")
{
    const json def = json::parse(R"J({ "size": [20, 10], "layers": [
      { "shape": "path", "d": "M0 0L4 0L4 4ZM10 0L14 0L14 4Z", "effects": [ { "type": "fill", "color": "#ff0000", "opacity": 0.5 }, { "type": "stroke", "position": "center", "color": "#00ff00" } ] },
      { "shape": "path", "d": "M0 6L4 6L4 10ZM10 6L14 6L14 10Z", "effects": [ { "type": "dropShadow", "color": "#000000" } ] } ] })J");
    const auto shapes = [&](bool join) {
        Core c;
        c.joinContours = join;
        const ooidget::Frame f = c.frame(def, { 0, 0, 20, 10 }, none, 1, 1, 0);
        std::vector<ooidget::ShapeOp> out;
        for (const auto& s : *f.roots[0].body)
            for (const auto& op : *s.ops)
                if (const auto* sh = std::get_if<ooidget::ShapeOp>(&op.as)) out.push_back(*sh);
        return out;
    };
    CHECK(shapes(false).size() == 4);
    const auto joined = shapes(true);
    REQUIRE(joined.size() == 3);   // (the first layer's two contours one op; the shadowed one's each its own)
    CHECK(joined[0].contours == std::vector<uint32_t>{ 6 });
    const auto m = ooidget::svgShapeEffects({ joined[0].effects[0], joined[0].effects[1] }, joined[0].outline, joined[0].box, 1, "p", "", {}, joined[0].contours);
    CHECK(m.out.find(R"(<path d="M0 0L4 0L4 4ZM10 0L14 0L14 4Z" fill="#ff0000" opacity="0.5"/>)") != std::string::npos);
    CHECK(m.out.find(R"(<path d="M0 0L4 0L4 4ZM10 0L14 0L14 4Z" fill="none" stroke="#00ff00")") != std::string::npos);
}

TEST_CASE("svg: a shape's scale in full, as the page's own: a fractional zoom's edges where Chrome puts them", "[svg]")
{ CHECK(ooidget::svgShapeGroup(0.8333333f, 0, 0, 0, 1, {}).find("scale(0.83333331") != std::string::npos); }

TEST_CASE("a key event is the spec's object: key, code and modifiers as a KeyboardEvent, its text the key's name", "[input]")
{
    Core c;
    c.fillArea = true;
    c.clearText = false;
    const json def = json::parse(R"J({ "size": [40, 40], "focusable": true, "state": { "seen": "", "text": "", "loose": false, "strict": false, "table": 0 },
      "interaction": "({ key(s, k) { return { seen: JSON.stringify(k), text: '' + k, loose: k == 'Enter', strict: k === 'Enter', table: { Enter: 1 }[k] || 0 } } })" })J");
    const auto none = [](const std::string&) -> const json* { return nullptr; };
    const auto seen = [&] { return json::parse(c.state["seen"].get<std::string>()); };
    c.frame(def, { 0, 0, 40, 40 }, none, 1, 1, 0);
    c.key(0x09, false, false, false, 1);   // (on it)
    c.key(0x0D, false, false, false, 2);
    CHECK(seen() == json::parse(R"({ "key": "Enter", "code": "Enter", "shift": false, "ctrl": false, "alt": false, "meta": false })"));
    CHECK(c.state["text"] == "Enter");
    CHECK(c.state["loose"] == true);
    CHECK(c.state["table"] == 1);
    CHECK(c.state["strict"] == false);   // (=== of an object and a string: no generic means holds it; handlers that use it read k.key)
    c.key('A', true, false, false, 3);
    CHECK(seen() == json::parse(R"({ "key": "A", "code": "KeyA", "shift": true, "ctrl": false, "alt": false, "meta": false })"));
    c.key(0x20, false, false, true, 4);
    CHECK(seen() == json::parse(R"({ "key": " ", "code": "Space", "shift": false, "ctrl": false, "alt": true, "meta": false })"));
    c.key(ooidget::KeyEvent{ 0, "!", "Digit1", true, false, false, false }, 5);   // (what a browser says goes as it says it: a key no virtual key names)
    CHECK(seen() == json::parse(R"({ "key": "!", "code": "Digit1", "shift": true, "ctrl": false, "alt": false, "meta": false })"));
    c.key(ooidget::KeyEvent{ 'K', "k", "KeyK", false, false, false, true }, 6);
    CHECK(seen()["meta"] == true);
    CHECK(seen()["ctrl"] == false);
}

TEST_CASE("the native context menu key reaches the focused component on press and release", "[core][input]")
{
    Core c;
    c.fillArea = true;
    const json def = json::parse(R"J({"size":[80,30],"focusable":true,"state":{"open":false,"released":false,"code":""},
      "interaction":"({key(s,k){if(k.key==='ContextMenu')return {open:true,code:k.code}},keyUp(s,k){if(k.key==='ContextMenu')return {released:true,code:k.code}}})"})J");
    const auto none = [](const std::string&) -> const json* { return nullptr; };
    c.frame(def, { 0, 0, 80, 30 }, none, 1, 1, 0);
    c.key(0x09, false, false, false, 1);
    REQUIRE(c.key(0x5D, false, false, false, 2));
    CHECK(c.state["open"] == true);
    CHECK(c.state["code"] == "ContextMenu");
    REQUIRE(c.keyUp(ooidget::KeyEvent{ 0x5D }, 3));
    CHECK(c.state["released"] == true);
    CHECK(c.state["code"] == "ContextMenu");
}

TEST_CASE("what the host shows of a part: its cursor, by the part pressed or under the pointer or the nearest above", "[core]")
{
    Core c;
    c.fillArea = true;
    const json kid = json::parse(R"J({ "size": [20, 20], "cursor": "ui.down ? 'grabbing' : 'pointer'", "interaction": "({ press() {} })", "layers": [] })J");
    const json def = json::parse(R"J({ "size": [40, 20], "cursor": "'grab'", "state": {}, "children": [ { "use": "kid", "x": 20, "y": 0 } ], "layers": [] })J");
    const Core::Resolve res = [&](const std::string& n) -> const json* { return n == "kid" ? &kid : nullptr; };
    c.frame(def, { 0, 0, 40, 20 }, res, 1, 1, 0);
    CHECK(c.cursor().empty());
    c.pointerMove(5, 5, 1);
    CHECK(c.cursor() == "grab");
    c.pointerMove(25, 5, 2);
    CHECK(c.cursor() == "pointer");
    c.pointerDown(25, 5, 3);
    CHECK(c.cursor() == "grabbing");
}

TEST_CASE("reduced motion: each motion at its target at once, nothing left running", "[motion]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "on": false }, "motions": { "m": { "follow": "s.on ? 1 : 0", "duration": 60000, "easing": "linear" } },
      "layers": [ { "shape": "rect", "boxExpr": "[0, 0, 40 * m.m, 20]", "effects": [ { "type": "fill", "color": "#ffffff" } ] } ] })J");
    const auto none = [](const std::string&) -> const json* { return nullptr; };
    Core moving, still;
    still.reducedMotion = true;
    for (Core* c : { &moving, &still }) {
        c->frame(def, { 0, 0, 40, 20 }, none, 1, 1, 0);
        c->applyPatch({ { "on", true } });
        c->frame(def, { 0, 0, 40, 20 }, none, 1, 1, 100);
    }
    CHECK(moving.animating());
    CHECK_FALSE(still.animating());
    CHECK(still.boxes().is_object());
}

TEST_CASE("accessibility: \"aria\" as its values are now", "[core]")
{
    Core c;
    c.fillArea = true;
    const json def = json::parse(R"J({ "size": [40, 20], "role": "slider", "state": { "value": 0.25 }, "aria": { "valuenow": "s.value", "valuetext": "'at ' + s.value" }, "layers": [] })J");
    c.frame(def, { 0, 0, 40, 20 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
    const json t = c.accessibility();
    CHECK(t["aria"]["valuenow"] == "0.25");
    CHECK(t["aria"]["valuetext"] == "at 0.25");
}

TEST_CASE("accessibility: authored checked state overrides legacy storage without conflating value", "[core][accessibility]")
{
    for (const std::string role : { "checkbox", "switch", "radio", "menuitemcheckbox", "menuitemradio" })
        for (const bool enabled : { false, true }) {
            Core c;
            c.fillArea = true;
            const json def = {
                { "size", { 40, 20 } }, { "role", role }, { "state", { { "value", enabled ? 1 : 0 }, { "on", !enabled } } }, { "aria", { { "checked", "s.value > .5" } } }, { "layers", json::array() }
            };
            c.frame(def, { 0, 0, 40, 20 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
            CHECK(c.accessibility()["checked"] == enabled);
        }
    for (const auto& [role, expression, expected] : std::vector<std::tuple<std::string, std::string, json>>{
             { "checkbox", "'mixed'", "mixed" }, { "menuitemcheckbox", "'mixed'", "mixed" }, { "switch", "'mixed'", false }, { "checkbox", "'invalid'", false } }) {
        Core c;
        c.fillArea = true;
        const json def = { { "size", { 40, 20 } }, { "role", role }, { "state", { { "on", false }, { "value", 1 } } }, { "aria", { { "checked", expression } } }, { "layers", json::array() } };
        c.frame(def, { 0, 0, 40, 20 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
        CHECK(c.accessibility()["checked"] == expected);
    }
}

TEST_CASE("accessibility: null authored checked state removes the role default", "[core][accessibility]")
{
    Core c;
    c.fillArea = true;
    const json def = { { "size", { 40, 20 } }, { "role", "checkbox" }, { "state", { { "on", true } } }, { "aria", { { "checked", nullptr } } }, { "layers", json::array() } };
    c.frame(def, { 0, 0, 40, 20 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
    CHECK_FALSE(c.accessibility().contains("checked"));
}

TEST_CASE("layout profiles: stable child identities retain bindings, state, focus and hit targets", "[core][profiles]")
{
    json def = json::parse(
        R"J({"size":[240,160],"state":{"profile":"wide","count":0},"layoutProfile":"s.profile","layoutProfiles":{"wide":{"items":{"a":{"frame":{"l":8,"t":8}}}},"compact":{"items":{"a":{"frame":{"l":24,"t":40}},"b":{"frame":{"l":100,"t":40}}}},"bad":{"items":{"a":{"bind":{"value":"wrong"}}}}},"children":[{"id":"a","size":[40,20],"focusable":true,"state":{"value":0},"bind":{"value":"count"},"frame":{"l":8,"t":8,"w":40,"h":20},"interaction":"({click(s){return {value:s.value+1}},key(s,k){if(k.key==='Enter')return this.click(s)}})"},{"id":"b","size":[40,20],"frame":{"l":80,"t":8,"w":40,"h":20}}]})J");
    for (size_t i = 0; i < def["children"].size(); ++i) def["children"][i]["use"] = std::to_string(i);
    const auto none = [&](const std::string& name) -> const json* {
        if (name.empty()) return nullptr;
        const size_t i = std::stoul(name);
        return i < def["children"].size() ? &def["children"][i] : nullptr;
    };
    Core c;
    c.fillArea = true;
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 0);
    CHECK(c.kidBoxes(0)[0].x == 8);
    c.pointerDown(12, 12, 1);
    c.pointerUp(12, 12, 2);
    CHECK(c.state["count"] == 1);
    const auto focus = c.focusState();
    c.state["profile"] = "compact";
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 3);
    CHECK(c.kidBoxes(0)[0].x == 24);
    CHECK(c.kidBoxes(0)[0].y == 40);
    CHECK(c.kidBoxes(1)[0].x == 100);
    CHECK(c.focusState().focus == focus.focus);
    CHECK(c.focusState().set == focus.set);
    CHECK(c.state["count"] == 1);
    CHECK(c.key(13, false, false, false, 4));
    CHECK(c.state["count"] == 2);
    c.state["profile"] = "bad";
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 5);
    CHECK(c.kidBoxes(0)[0].x == 8);
    CHECK(c.state["count"] == 2);
    CHECK(c.error.find("cannot override bind") != std::string::npos);
}

TEST_CASE("layout profiles: invalid patches are atomic and unknown names use the base", "[core][profiles]")
{
    const json base = json::parse(
        R"J({"layout":{"dir":"row","gap":8},"children":[{"id":"a","frame":{"l":8,"t":8,"w":40,"h":20},"bind":{"value":"sound"}}],"layoutProfiles":{"bad":{"layout":{"gap":99},"items":{"a":{"frame":{"l":2},"props":{"param":"other"}}}},"good":{"layout":{"gap":4},"items":{"a":{"frame":{"l":12}}}}}})J");
    json result;
    std::string error;
    CHECK_FALSE(ooidget::layout::applyProfile(base, "bad", result, error));
    CHECK(result == base);
    CHECK(ooidget::layout::applyProfile(base, "unknown", result, error));
    CHECK(result == base);
    CHECK(ooidget::layout::applyProfile(base, "good", result, error));
    CHECK(result["children"][0]["frame"]["l"] == 12);
    CHECK(result["children"][0]["frame"]["w"] == 40);
    CHECK(result["children"][0]["bind"] == base["children"][0]["bind"]);
}

TEST_CASE("root references invalidate cached ancestor groups and visible sibling views", "[core][bindings]")
{
    const json root = json::parse(R"J({"size":[240,100],"state":{},"children":[{"use":"group","frame":{"l":0,"t":0,"w":100,"h":80}},{"use":"group","frame":{"l":120,"t":0,"w":100,"h":80}}]})J");
    const json group =
        json::parse(R"J({"size":[100,80],"children":[{"use":"knob","props":{"parameter":"amount"},"bindRoot":{"value":{"keyExpr":"s.parameter"}},"frame":{"l":0,"t":0,"w":80,"h":60}}]})J");
    const json knob = json::parse(
        R"J({"size":[80,60],"state":{"value":0,"parameter":""},"interaction":"({drag(s,dx,dy){return {value:s.value-dy*.01}}})","layers":[{"shape":"rect","frame":{"l":0,"t":0,"w":"s.value*80","h":20},"effects":[{"type":"fill","color":"#fecb06"}]}]})J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "group" ? &group : name == "knob" ? &knob : nullptr; };
    Core core;
    core.fillArea = true;
    core.state["amount"] = .25;
    const auto frame = [&] { core.frame(root, { 0, 0, 240, 100 }, resolve, 1, 1, 0); };
    const auto check = [&](double value) {
        const auto instances = core.findAll("parameter");
        REQUIRE(instances.size() == 2);
        for (const auto& [view, box] : instances) CHECK(view["value"].get<double>() == Catch::Approx(value));
    };
    frame();
    frame();
    check(.25);
    core.pointerDown(30, 30, 1);
    core.pointerMove(30, 20, 2);
    core.pointerUp(30, 20, 3);
    frame();
    check(.35);
    core.pointerDown(150, 30, 4);
    core.pointerMove(150, 20, 5);
    core.pointerUp(150, 20, 6);
    frame();
    check(.45);
    core.state["amount"] = .13;
    frame();
    check(.13);
    core.state.erase("amount");
    frame();
    check(0);
    core.state["amount"] = .7;
    frame();
    check(.7);
}

TEST_CASE("retained root-reference groups track nested values, null and deletion", "[core][bindings]")
{
    const json root = json::parse(
        R"J({"size":[240,100],"state":{},"children":[{"use":"literal","when":"s.show","frame":{"l":0,"t":0,"w":100,"h":80}},{"use":"dynamic","when":"s.show","frame":{"l":120,"t":0,"w":100,"h":80}}]})J");
    const json literal = json::parse(R"J({"size":[100,80],"children":[{"use":"control","props":{"parameter":"payload"},"bindRoot":{"data":"payload"},"frame":{"l":0,"t":0,"w":80,"h":60}}]})J");
    json dynamic = literal;
    dynamic["children"][0]["bindRoot"]["data"] = { { "keyExpr", "s.parameter" } };
    const json control = { { "size", { 80, 60 } }, { "state", { { "data", "fallback" }, { "tag", "linked" } } } };
    const auto resolve = [&](const std::string& name) -> const json* { return name == "literal" ? &literal : name == "dynamic" ? &dynamic : name == "control" ? &control : nullptr; };
    Core core;
    core.fillArea = true;
    core.state["show"] = true;
    const auto frame = [&] { core.frame(root, { 0, 0, 240, 100 }, resolve, 1, 1, 0); };
    const auto check = [&](const json& expected) {
        const auto instances = core.findAll("tag");
        REQUIRE(instances.size() == 2);
        for (const auto& item : instances) CHECK(item.first["data"] == expected);
    };
    core.state["payload"] = { { "nested", std::vector<double>(2048, .25) }, { "label", "first" } };
    frame();
    frame();
    check(core.state["payload"]);
    // Warm successful ancestor validation, then exercise every invalidation below.
    for (int i = 0; i < 6; ++i) {
        frame();
        check(core.state["payload"]);
    }
    core.state["payload"]["nested"][19] = .7;
    frame();
    check(core.state["payload"]);
    core.state["unrelated"] = 1;
    frame();
    check(core.state["payload"]);
    core.state["payload"] = nullptr;
    frame();
    check(nullptr);
    frame();
    frame();
    check(nullptr);
    core.state.erase("payload");
    core.state["replacement"] = true;
    frame();
    check("fallback");
    core.state["payload"] = json::array({ 1, 2, 3 });
    frame();
    check(core.state["payload"]);
    core.state["show"] = false;
    frame();
    CHECK(core.findAll("tag").empty());
    core.state["payload"] = json::array({ 9, 8 });
    frame();
    core.state["unrelated"] = 2;
    frame();
    core.state["show"] = true;
    frame();
    check(core.state["payload"]);
}

TEST_CASE("static root view reuse preserves absence, local state and binding policy changes", "[core][bindings]")
{
    json root = json::parse(
        R"J({"size":[100,100],"state":{"alternate":0.8,"other":9},"children":[{"use":"control","props":{"tag":"static"},"bindRoot":{"value":"gain"},"frame":{"l":0,"t":0,"w":100,"h":100}}]})J");
    json control = json::parse(R"J({"size":[100,100],"state":{"value":0.1,"count":0,"tag":""},"interaction":"({click(s){return {count:s.count+1}}})"})J");
    Core core;
    core.fillArea = true;
    core.state["gain"] = .25;
    const auto resolve = [&](const std::string& name) -> const json* { return name == "control" ? &control : nullptr; };
    const auto frame = [&] { core.frame(root, { 0, 0, 100, 100 }, resolve, 1, 1, 0); };
    const auto view = [&] {
        const auto found = core.findAll("tag");
        REQUIRE(found.size() == 1);
        return found[0].first;
    };
    frame();
    frame();
    CHECK(view()["value"] == .25);
    core.state["unrelated"] = 123;
    frame();
    CHECK(view()["value"] == .25);
    core.pointerDown(20, 20, 1);
    core.pointerUp(20, 20, 2);
    frame();
    CHECK(view()["count"] == 1);
    core.state.erase("gain");
    frame();
    CHECK(view()["value"] == .1);
    core.state["gain"] = nullptr;
    frame();
    CHECK(view()["value"].is_null());
    core.state["gain"] = .41;
    frame();
    CHECK(view()["value"] == .41);
    // Definition reloads reconstruct declared root defaults. Keep this value
    // declared while testing changes to the binding policy itself.
    root["state"]["gain"] = .41;
    root["children"][0]["bindRoot"]["value"] = { { "keyExpr", "'alternate'" } };
    frame();
    CHECK(view()["value"] == .8);
    root["children"][0]["bindRoot"]["value"] = "gain";
    frame();
    CHECK(view()["value"] == .41);
    root["children"][0]["bind"] = { { "count", "other" } };
    frame();
    CHECK(view()["count"] == 9);
    core.state["other"] = 10;
    frame();
    CHECK(view()["count"] == 10);
    CHECK(view()["value"] == .41);
    root["children"][0]["bind"]["count"] = "unlisted";
    frame();
    CHECK(view()["count"] == 1);
    core.state["unlisted"] = 11;
    frame();
    CHECK(view()["count"] == 11);
    core.state.erase("unlisted");
    frame();
    CHECK(view()["count"] == 1);
    core.state["unlisted"] = nullptr;
    frame();
    CHECK(view()["count"].is_null());
    root["children"][0].erase("bind");
    frame();
    CHECK(view()["count"] == 1);
    root["children"][0]["props"]["tag"] = "changed";
    frame();
    CHECK(view()["tag"] == "changed");
    root["children"][0]["bindRoot"]["value"] = "absent";
    control["state"]["value"] = .33;
    frame();
    CHECK(view()["value"] == .33);
}

TEST_CASE("empty root bindings preserve inherited and ordinary view semantics", "[core][bindings]")
{
    const json control = json::parse(R"J({"size":[40,40],"state":{"value":0.1,"local":7},"layers":[{"shape":"rect","frame":{"l":0,"t":0,"w":"s.value*40","h":20}}]})J");
    for (const bool inherited : { false, true }) {
        json root = json::parse(R"J({"size":[100,100],"state":{"value":0.5,"rootOnly":3},"children":[{"use":"control","props":{"propOnly":8},"frame":{"l":0,"t":0,"w":40,"h":40}}]})J");
        if (inherited) root["children"][0]["bind"] = "*";
        const auto run = [&](bool empty) {
            Core core;
            core.fillArea = true;
            json d = root;
            if (empty) d["children"][0]["bindRoot"] = json::object();
            const auto resolver = [&](const std::string&) -> const json* { return &control; };
            std::vector<json> views;
            for (const double value : { .5, .7, .2 }) {
                core.state["value"] = value;
                core.frame(d, { 0, 0, 100, 100 }, resolver, 1, 1, 0);
                const auto found = core.findAll("value");
                REQUIRE(found.size() == 2);
                views.push_back(found[1].first);
            }
            return views;
        };
        CHECK(run(true) == run(false));
    }
}

TEST_CASE("inherited same-named root references preserve edits and refreshed values", "[core][bindings]")
{
    const json control = json::parse(R"J({"size":[40,40],"interaction":"({click(s){return {gain:s.gain+1}}})"})J");
    const auto run = [&](bool explicitRef) {
        json root = json::parse(R"J({"size":[100,100],"state":{"gain":0.25},"children":[{"use":"control","bind":"*","frame":{"l":0,"t":0,"w":40,"h":40}}]})J");
        if (explicitRef) root["children"][0]["bindRoot"] = { { "gain", "gain" } };
        Core core;
        core.fillArea = true;
        const auto resolve = [&](const std::string&) -> const json* { return &control; };
        const auto frame = [&] { core.frame(root, { 0, 0, 100, 100 }, resolve, 1, 1, 0); };
        frame();
        core.pointerDown(10, 10, 1);
        core.pointerUp(10, 10, 2);
        frame();
        CHECK(core.state["gain"] == 1.25);
        core.state["gain"] = .7;
        frame();
        const auto found = core.findAll("gain");
        REQUIRE(found.size() == 2);
        CHECK(found[1].first["gain"] == .7);
        return found[1].first;
    };
    CHECK(run(true) == run(false));
}

TEST_CASE("modal overlay consumes outside presses and restores focus without clicking through", "[core][overlays]")
{
    const json root = json::parse(
        R"J({"size":[240,160],"state":{"open":false,"count":0},"children":[{"use":"button","frame":{"l":0,"t":0,"w":100,"h":100},"bind":{"count":"count"}},{"use":"popup","when":"s.open","overlay":true,"modal":true,"dismiss":{"open":false},"frame":{"l":120,"t":20,"w":100,"h":100}}]})J");
    const json button = json::parse(R"J({"size":[100,100],"focusable":true,"interaction":"({click(s){return {count:s.count+1}}})"})J");
    const json popup = json::parse(R"J({"size":[100,100],"focusable":true,"interaction":"({shown(){return {$focus:true}},key(s,e){if(e.key==='Escape')return {$dismiss:true,$focus:false}}})"})J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "button" ? &button : name == "popup" ? &popup : nullptr; };
    Core core;
    core.fillArea = true;
    const auto frame = [&] { core.frame(root, { 0, 0, 240, 160 }, resolve, 1, 1, 0); };
    frame();
    core.pointerDown(20, 20, 1);
    core.pointerUp(20, 20, 2);
    CHECK(core.state["count"] == 1);
    const auto focus = core.focusState();
    core.state["open"] = true;
    frame();
    frame();
    CHECK(core.modalOpen());
    core.pointerDown(20, 20, 3);
    core.pointerUp(20, 20, 4);
    frame();
    frame();
    CHECK_FALSE(core.modalOpen());
    CHECK(core.state["count"] == 1);
    CHECK(core.focusState().focus == focus.focus);
    core.state["open"] = true;
    frame();
    frame();
    CHECK(core.key(27, false, false, false, 5));
    frame();
    frame();
    CHECK_FALSE(core.modalOpen());
    CHECK(core.focusState().focus == focus.focus);
}

TEST_CASE("an overlay shown is told when its box changes size", "[core][overlays]")
{
    const json root = json::parse(R"J({"size":[240,160],"minSize":[100,100],"state":{"open":false},"children":[{"use":"sheet","when":"s.open","overlay":true,"frame":{"l":0,"t":0,"r":0,"b":0}}]})J");
    // (it closes itself once too narrow, by its own command)
    const json sheet = json::parse(
        R"J({"size":[100,100],"state":{"shows":0,"sizes":""},"interaction":"({shown(s){return {shows:s.shows+1}},resized(s,ui){return ui.w<200?{$cmd:\"close\",$args:{w:ui.w,h:ui.h}}:{sizes:s.sizes+ui.w+\"x\"+ui.h+\";\"}}})"})J");
    const auto resolve = [&](const std::string& name) -> const json* { return name == "sheet" ? &sheet : nullptr; };
    Core core;
    core.fillArea = true;
    float w = 240, h = 160;
    double now = 0;
    const auto frame = [&] { core.frame(root, { 0, 0, w, h }, resolve, 0, 1, now += 1000); };
    const auto state = [&] { return core.findAll("sizes").front().first; };
    frame();
    w = 300;   // (not shown: no one to tell)
    frame();
    core.state["open"] = true;
    frame();
    frame();
    CHECK(state()["shows"] == 1);
    CHECK(state()["sizes"] == "");
    w = 260;
    frame();
    frame();
    h = 150;
    frame();
    frame();
    CHECK(state()["shows"] == 1);
    CHECK(state()["sizes"] == "260x160;260x150;");
    CHECK(core.takeCommands().empty());
    w = 190;
    frame();
    const auto commands = core.takeCommands();
    REQUIRE(commands.size() == 1);
    CHECK(commands[0]["method"] == "close");
    CHECK(commands[0]["params"]["w"] == 190);
    // (its size the same: nothing again)
    frame();
    CHECK(core.takeCommands().empty());
}

TEST_CASE("layout regions: generic strips share auto tracks and keep a flat child tree", "[core][regions]")
{
    json def = json::parse(
        R"J({"size":[240,160],"state":{"rows":3},"layout":{"dir":"column","gap":0,"tracks":{"fields":["auto","1fr",24]},"regions":[{"id":"primary","basis":28},{"id":"secondary","basis":24,"when":"s.rows>1","layout":{"grid":{"columns":"fields"},"pad":[0,8],"gap":4}},{"id":"tertiary","basis":24,"when":"s.rows>2","layout":{"grid":{"columns":"fields"},"pad":[0,8],"gap":4}},{"id":"content","basis":0,"flex":1}]},"children":[{"id":"content","region":"content","frame":{"l":0,"t":0,"r":0,"b":0}},{"id":"short","size":[50,20],"region":"secondary","cell":{"column":1,"row":1}},{"id":"field","size":[20,20],"region":"secondary","cell":{"column":2,"row":1}},{"id":"long","size":[90,20],"region":"tertiary","cell":{"column":1,"row":1}},{"id":"other","size":[20,20],"region":"tertiary","cell":{"column":2,"row":1}},{"id":"overlay","frame":{"l":220,"t":0,"w":20,"h":20}}]})J");
    for (size_t i = 0; i < def["children"].size(); ++i) def["children"][i]["use"] = std::to_string(i);
    const auto none = [&](const std::string& name) -> const json* {
        if (name.empty()) return nullptr;
        const size_t i = std::stoul(name);
        return i < def["children"].size() ? &def["children"][i] : nullptr;
    };
    Core c;
    c.fillArea = true;
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 0);
    CHECK(c.kidBoxes(0)[0].y == 76);
    CHECK(c.kidBoxes(0)[0].h == 84);
    CHECK(c.kidBoxes(1)[0].w == 90);
    CHECK(c.kidBoxes(3)[0].w == 90);
    CHECK(c.kidBoxes(2)[0].x == c.kidBoxes(4)[0].x);
    CHECK(c.kidBoxes(5)[0].x == 220);
    c.state["rows"] = 1;
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 1);
    CHECK(c.kidBoxes(0)[0].y == 28);
    CHECK(c.kidBoxes(0)[0].h == 132);
    CHECK(c.kidBoxes(1).empty());
    CHECK(c.kidBoxes(2).empty());
    CHECK(c.kidBoxes(3).empty());
    c.state["rows"] = 2;
    c.frame(def, { 0, 0, 240, 160 }, none, 1, 1, 2);
    CHECK(c.kidBoxes(0)[0].y == 52);
    CHECK(c.kidBoxes(1)[0].w == 50);
    CHECK(c.kidBoxes(3).empty());
}

TEST_CASE("svg: a painter's calls as elements", "[svg]")
{
    const json calls = json::parse(R"([["fill",[1,2,3,4],"#ff0000",0.5,2],["pushOpacity",0.5],["circle",5,6,7,16711680],["arc",0,0,10,0,90,"#fff"],["text",[0,0,10,10],"a<b"]])");
    const std::string s = ooidget::svgPaintCalls(calls, "i", ooidget::SvgWriter{});
    CHECK(s.find(R"(<rect x="1" y="2" width="3" height="4" rx="2" fill="#ff0000" opacity="0.5"/>)") != std::string::npos);
    CHECK(s.find(R"(<circle cx="5" cy="6" r="7" fill="#ff0000"/>)") != std::string::npos);
    CHECK(s.find("a&lt;b") != std::string::npos);
    CHECK(s.rfind("</g>") == s.size() - 4);   // (what it left open: closed)
}

TEST_CASE("svg: markup diffs say an attribute or a text; anything else means the whole", "[svg]")
{
    const auto diff = [](const std::string& a, const std::string& b, std::string& r) {
        r.clear();
        return ooidget::svgMarkupDiff(a, b, 7, r);
    };
    std::string r;
    REQUIRE(diff(R"(<g><path d="M0 0" fill="#111111"/></g>)", R"(<g><path d="M0 0" fill="#222222"/></g>)", r));
    CHECK(r == "e\x1f"
               "7\x1f"
               "1\x1f"
               "fill\x1f#222222\x1e");
    REQUIRE(diff(R"(<text x="1">ab</text>)", R"(<text x="1">cd</text>)", r));
    CHECK(r == "t\x1f"
               "7\x1f"
               "0\x1f"
               "cd\x1e");
    REQUIRE(diff(R"(<rect rx="1" x="0"/>)", R"(<rect x="0"/>)", r));
    CHECK(r == "e\x1f"
               "7\x1f"
               "0\x1f"
               "rx\x1e");
    CHECK_FALSE(diff(R"(<g><a/></g>)", R"(<g><a/><a/></g>)", r));   // (another element)
    CHECK_FALSE(diff(R"(<g x="1"/>)", R"(<h x="1"/>)", r));   // (another name)
    CHECK_FALSE(diff(R"(<text>a</text>)", R"(<text>a&amp;b</text>)", r));   // (an entity: the browser's to read)
    CHECK_FALSE(diff(R"(<g><text>a<b/>c</text></g>)", R"(<g><text>x<b/>c</text></g>)", r));   // (a text beside an element)
    CHECK_FALSE(diff(R"(<style>a</style>)", R"(<style>b</style>)", r));
}

TEST_CASE("svg: frame to frame, only what changed is sent", "[svg]")
{
    const json def =
        json::parse(R"J({ "size": [40, 20], "state": { "w": 10, "show": true }, "layers": [ { "shape": "rect", "boxExpr": "[0, 0, s.w, 20]", "effects": [ { "type": "fill", "color": "#ffffff" } ] } ],
      "children": [ { "use": "cell", "frame": [20, 0, 10, 20], "when": "s.show" } ] })J");
    static const json shapeCell = json::parse(R"J({ "layers": [ { "shape": "rect", "effects": [ { "type": "fill", "color": "#00ff00" } ] } ] })J");
    const Core::Resolve kid = [](const std::string& n) -> const json* { return n == "cell" ? &shapeCell : nullptr; };
    Core c;
    c.fillArea = true;
    ooidget::SvgWriter writer;
    ooidget::SvgDiff diff("t_");
    double now = 0;
    const auto next = [&] {
        now += 16;
        const auto f = c.frame(def, area, kid, 1, 1, now);
        const auto b = c.bounds();
        return diff.update(f, b.w, b.h, writer);
    };
    const std::string first = next();
    CHECK(first.find("#00ff00") != std::string::npos);
    CHECK(first.find("s\x1f"
                     "40\x1f"
                     "20") != std::string::npos);
    CHECK(next().empty());   // (nothing changed: nothing said)
    c.applyPatch({ { "w", 12 } });
    const std::string one = next();
    CHECK(one.find("<path") == std::string::npos);
    CHECK(one.rfind("e\x1f", 0) == 0);
    CHECK(one.find("L12 ") != std::string::npos);
    c.applyPatch({ { "show", false } });
    const std::string gone = next();
    CHECK(gone.find("\x1e"
                    "d\x1f") != std::string::npos);
    CHECK(gone.find("<path") == std::string::npos);
    diff.reset();
    const std::string again = next();
    CHECK(again.rfind("x\x1e", 0) == 0);
    CHECK(again.find("<path") != std::string::npos);
}

TEST_CASE("core: motions move by the time given, not by a clock", "[core]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "on": false }, "motions": { "m": { "follow": "s.on ? 1 : 0", "duration": 100, "easing": "linear" } }, "layers": [] })J");
    Core c;
    layout(c, def, 1000);
    CHECK_FALSE(c.animating());
    c.applyPatch({ { "on", true } });
    layout(c, def, 1000);
    CHECK(c.animating());
    layout(c, def, 1050);
    CHECK(c.animating());
    layout(c, def, 1050);
    CHECK(c.animating());   // (no time passed: still on its way, however many frames)
    layout(c, def, 1101);
    CHECK_FALSE(c.animating());
}

TEST_CASE("core: a motion goes on and off by its own durations, a duration may be a token, a way may jump; all reported by animating()", "[core][motion]")
{
    const auto make = [](const char* motion) { return json::parse(std::string(R"J({ "size": [40, 20], "state": { "on": false }, "motions": { "m": )J") + motion + R"J( }, "layers": [] })J"); };
    {   // (on over 100 ms, off over 300)
        const json def = make(R"J({ "follow": "s.on ? 1 : 0", "duration": 100, "easing": "linear", "off": { "duration": 300 } })J");
        Core c;
        layout(c, def, 1000);
        c.applyPatch({ { "on", true } });
        layout(c, def, 1000);
        CHECK(c.animating());
        layout(c, def, 1099);
        CHECK(c.animating());
        layout(c, def, 1101);
        CHECK_FALSE(c.animating());
        c.applyPatch({ { "on", false } });
        layout(c, def, 1200);
        CHECK(c.animating());
        layout(c, def, 1450);
        CHECK(c.animating());
        layout(c, def, 1501);
        CHECK_FALSE(c.animating());
    }
    {   // (a duration named by a token the runtime provides: slow, 240 ms; and by the host's own, which wins)
        const json def = make(R"J({ "follow": "s.on ? 1 : 0", "duration": "{motion.duration.slow}", "easing": "linear" })J");
        Core c;
        layout(c, def, 0);
        c.applyPatch({ { "on", true } });
        layout(c, def, 0);
        layout(c, def, 200);
        CHECK(c.animating());
        layout(c, def, 241);
        CHECK_FALSE(c.animating());
        Core d;
        d.tokens = { { "motion.duration.slow", 1000 } };
        layout(d, def, 0);
        d.applyPatch({ { "on", true } });
        layout(d, def, 0);
        layout(d, def, 241);
        CHECK(d.animating());
        layout(d, def, 1001);
        CHECK_FALSE(d.animating());
    }
    {   // (jump going off: no motion; going on still eased)
        const json def = make(R"J({ "follow": "s.on ? 1 : 0", "duration": 100, "easing": "linear", "off": { "jump": true } })J");
        Core c;
        layout(c, def, 0);
        c.applyPatch({ { "on", true } });
        layout(c, def, 0);
        CHECK(c.animating());
        layout(c, def, 101);
        CHECK_FALSE(c.animating());
        c.applyPatch({ { "on", false } });
        layout(c, def, 200);
        CHECK_FALSE(c.animating());
    }
}

TEST_CASE("core: token overrides: none declared, resolution as it was; declared, only below them", "[core][tokens]")
{
    const json swatch = json::parse(R"J({ "size": [10, 20], "layers": [ { "shape": "rect", "effects": [ { "type": "fill", "color": "{color.ink}" } ] } ] })J");
    const auto panel = [](const char* second) { return json::parse(std::string(R"J({ "size": [20, 20], "layout": { "dir": "row" }, "children": [ { "use": "swatch" }, )J") + second + " ] }"); };
    const auto ops = [&](const json& root) {
        Core c;
        c.fillArea = true;
        c.tokens = { { "color.ink", "#ffffff" }, { "color.muted", "#808080" } };
        const Core::Resolve r = [&](const std::string& n) -> const json* { return n == "swatch" ? &swatch : nullptr; };
        return ooidget::toJson(c.frame(root, { 0, 0, 20, 20 }, r, 1, 1, 0))["ops"].dump();
    };
    const std::string plain = ops(panel(R"J({ "use": "swatch" })J"));
    CHECK(ops(panel(R"J({ "use": "swatch", "tokenOverrides": {} })J")) == plain);   // (none to apply)
    CHECK(ops(panel(R"J({ "use": "swatch", "tokenOverrides": { "color.ink": "{no.such}" } })J")) == plain);   // (one that resolves to nothing)
    CHECK(ops(panel(R"J({ "use": "swatch", "tokenOverrides": { "color.ink": "{color.muted}" } })J")) != plain);
    CHECK(ops(panel(R"J({ "use": "swatch", "tokenOverrides": { "color.ink": "{color.muted}" } })J")).find("#808080") != std::string::npos);
    CHECK(plain.find("#808080") == std::string::npos);
}

TEST_CASE("core: a double click is by the times given", "[core]")
{
    const json def =
        json::parse(R"J({ "size": [40, 20], "focusable": true, "state": { "t": "abc" }, "layers": [ { "text": "s.t", "box": [0, 0, 40, 20], "input": { "text": true, "value": "s.t" } } ] })J");
    Core c;
    layout(c, def, 0);
    c.pointerDown(5, 5, 0);
    c.pointerUp(5, 5, 1);
    REQUIRE(c.editing());
    c.pointerDown(5, 5, 1000);
    c.pointerUp(5, 5, 1001);   // (long after: the caret placed, not the whole selected)
    c.editCommand("delete", 1002);
    CHECK(c.state["t"] == "abc");
    c.pointerDown(5, 5, 1100);
    c.pointerUp(5, 5, 1101);   // (soon after: all of it)
    CHECK(c.editCommand("delete", 1102));
}

TEST_CASE("core: the accessibility tree is the spec's", "[core]")
{
    const json kid = json::parse(R"J({ "size": [10, 10], "role": "slider", "label": "'Gain'", "state": { "value": 3, "min": 0, "max": 9 } })J");
    const json plain = json::parse(R"J({ "size": [10, 10], "children": [ { "use": "kid" } ] })J");
    const json root = json::parse(R"J({ "size": [40, 20], "children": [ { "use": "plain" }, { "use": "toggle" } ] })J");
    const Core::Resolve r = [&](const std::string& n) -> const json* { return n == "kid" ? &kid : n == "plain" ? &plain : n == "toggle" ? &toggle : nullptr; };
    Core c;
    c.fillArea = true;
    c.stepHeadless(root, area, r, 1, 1, 0);
    const json a = c.accessibility();
    CHECK(a["role"] == "group");
    CHECK(a["path"] == "");
    REQUIRE(a["children"].size() == 2);   // (the plain one left out, its child in its place)
    CHECK(a["children"][0]["role"] == "slider");
    CHECK(a["children"][0]["name"] == "Gain");
    CHECK(a["children"][0]["value"]["now"] == 3);
    CHECK(a["children"][0]["path"] == "0/0");
    CHECK(a["children"][1]["role"] == "switch");
    CHECK(a["children"][1]["checked"] == false);
    CHECK(a["children"][1]["name"] == "Power");
}

TEST_CASE("core: a token reference that resolves to nothing - missing, or a cycle - leaves its member absent, its default applying; nothing thrown", "[core][tokens]")
{
    // (styles-tokens.md: an unresolved reference is treated as an absent value)
    const json def = json::parse(R"J({ "size": [40, 20], "layers": [
      { "name": "r", "shape": "rect", "radius": "{radius.field}", "effects": [ { "type": "fill", "color": "{color.none}" }, "{shadow.none}" ] },
      { "name": "e", "shape": "rect", "box": [0, 0, 10, 10], "effects": [ { "type": "fill", "colorExpr": "{a.b} || '#123456'" } ] },
      { "name": "c", "shape": "rect", "box": [0, 0, 10, 10], "radius": "{loop.a}", "effects": [ { "type": "fill", "color": "{loop.b}" } ] } ] })J");
    for (const json& tokens : { json::object(), json{ { "radius.other", 4 } }, json{ { "loop.a", "{loop.b}" }, { "loop.b", "{loop.a}" } } }) {
        INFO(tokens.dump());
        Core c;
        c.tokens = tokens;
        std::string out;
        REQUIRE_NOTHROW(layout(c, def, 0));
        REQUIRE_NOTHROW(out = ooidget::toJson(c.frame(def, area, none, 1, 1, 16)).dump());
        CHECK(out.find("{radius.field}") == std::string::npos);
        CHECK(out.find("{color.none}") == std::string::npos);
        CHECK(out.find("{shadow.none}") == std::string::npos);
        CHECK(out.find("{loop.") == std::string::npos);
        CHECK(out.find("#123456") != std::string::npos);   // (the expression read the missing token as nothing)
    }
    // the absent member's default: a resolved radius drawn, an unresolved one as none given
    const json one = json::parse(R"J({ "size": [40, 20], "layers": [ { "shape": "rect", "radius": "{radius.field}", "effects": [ { "type": "fill", "color": "#808080" } ] } ] })J");
    const auto radius = [&](const json& tokens) {
        Core c;
        c.tokens = tokens;
        layout(c, one, 0);
        const json j = ooidget::toJson(c.frame(one, area, none, 1, 1, 16));
        json r;
        std::function<void(const json&)> walk = [&](const json& v) {
            if (v.is_object()) {
                if (v.contains("radius")) r = v["radius"];
                for (const auto& [k, x] : v.items()) walk(x);
            } else if (v.is_array())
                for (const auto& x : v) walk(x);
        };
        walk(j);
        return r;
    };
    CHECK(radius({ { "radius.field", 6 } }) == 6);
    CHECK(radius(json::object()) == 0);
}

TEST_CASE("core: a script's measure without a port is an estimate, with one the port's", "[core]")
{
    struct Fixed final : ooidget::TextMeasure {
        void style(const json*) override {}
        void family(const std::string&) override {}
        Line line(float s, bool) override { return { s, s, s, 0 }; }
        Ink ink(std::wstring_view, float, bool) override { return { 0, 7, 7 }; }
    } fixed;
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "w": 0 }, "interaction": "({ click(s) { return { w: measure('abc', 10, '') } } })" })J");
    Core c;
    layout(c, def, 0);
    c.pointerDown(1, 1, 1);
    c.pointerUp(1, 1, 2);
    CHECK(c.state["w"].get<double>() == Catch::Approx(15));
    c.measure = &fixed;
    c.pointerDown(1, 1, 3);
    c.pointerUp(1, 1, 4);
    CHECK(c.state["w"].get<double>() == Catch::Approx(21));
}

TEST_CASE("core: a script's capHeight(size, family) - the face's outlines when they are here, else the port's, else an estimate", "[core]")
{
    struct Fixed final : ooidget::TextMeasure {
        void style(const json*) override {}
        void family(const std::string&) override {}
        Line line(float s, bool) override { return { s, s, s * .6f, 0 }; }
        Ink ink(std::wstring_view, float, bool) override { return { 0, 7, 7 }; }
    } fixed;
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "cap": 0 }, "interaction": "({ click(s) { return { cap: capHeight(20, 'Inter') } } })" })J");
    const auto cap = [&](Core& c) {
        c.pointerDown(1, 1, 1);
        c.pointerUp(1, 1, 2);
        return c.state["cap"].get<double>();
    };
    Core a;
    layout(a, def, 0);
    CHECK(cap(a) == Catch::Approx(14));   // (no port: 0.7 em)
    a.measure = &fixed;
    CHECK(cap(a) == Catch::Approx(12));
    std::ifstream in(std::string(OOIDGET_CORE_SOURCE) + "/tests/fonts/InterVariable.ttf", std::ios::binary);
    auto outlines = std::make_shared<ooidget::FontOutlines>();
    REQUIRE(outlines->add("Inter", { std::istreambuf_iterator<char>(in), {} }));
    a.outlines = outlines;
    CHECK(cap(a) == Catch::Approx(*outlines->capHeight("Inter", 20, 400)));
    CHECK(cap(a) == Catch::Approx(20 * 1490. / 2048).margin(.01));   // (Inter's H: 1490 units of 2048)
}

namespace {
struct Fixed final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return { 1, 9, 10 }; }
};
const json field = json::parse(
    R"J({ "size": [100, 20], "focusable": true, "state": { "t": "abcd" }, "layers": [ { "runs": [ { "text": "s.t" } ], "box": [0, 0, 100, 20], "align": "left", "alignBy": "advance", "input": { "text": true, "value": "s.t", "commit": "({ t: v })" } } ] })J");
const ooidget::Rect wide{ 0, 0, 100, 20 };
}

TEST_CASE("core: a caret is placed through the measure port, nothing drawn", "[core]")
{
    Fixed m;
    Core c;
    c.measure = &m;
    c.fillArea = true;
    c.frame(field, wide, none, 1, 1, 0);
    c.pointerDown(21, 5, 1);
    c.pointerUp(21, 5, 2);
    REQUIRE(c.editing());   // (past two glyphs of 10)
    c.frame(field, wide, none, 1, 1, 3);   // (the click's place, once its glyphs are known)
    c.character(L'X', 4);
    c.key(0x0D, false, false, false, 5);
    c.frame(field, wide, none, 1, 1, 6);
    CHECK(c.state["t"] == "abXcd");
}

TEST_CASE("core: a shared interaction carried as its component's own interaction or behaviour, or its widget's", "[core]")
{
    const std::string counter = "(o) => ({ click: s => ({ n: (s.n || 0) + o.by }) })";
    for (const json comp : { json{ { "about", "a bundle's, no imports" }, { "interaction", counter } }, json{ { "behaviour", counter } }, json{ { "widget", { { "interaction", counter } } } } }) {
        CHECK(Core::sharedInteraction(comp) == counter);
        const json def = { { "size", { 20, 20 } }, { "state", { { "n", 0 } } }, { "behaviour", { { "use", "counter" }, { "by", 2 } } }, { "layers", json::array() } };
        Core c;
        c.behaviourOf = [&](const std::string& n) { return n == "counter" ? Core::sharedInteraction(comp) : std::string(); };
        c.frame(def, { 0, 0, 20, 20 }, none, 1, 1, 0);
        c.pointerDown(10, 10, 1);
        c.pointerUp(10, 10, 2);
        CHECK(c.state["n"] == 2);
    }
    CHECK(Core::sharedInteraction(json{ { "about", "none" } }).empty());
}

TEST_CASE("glyph ink from the font's outlines: as the font says, at any size, its variations applied", "[core][text]")
{
    std::ifstream in(std::string(OOIDGET_CORE_SOURCE) + "/tests/fonts/InterVariable.ttf", std::ios::binary);
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 1000);
    ooidget::FontOutlines fonts;
    REQUIRE(fonts.add("Inter", std::move(bytes)));
    CHECK(fonts.has("Inter"));
    CHECK_FALSE(fonts.has("Nope"));
    const auto one = fonts.ink("Inter", U'1', 17, 400);   // (fontTools' bounds of its outline, opsz 14 - its default - and wght 400)
    REQUIRE(one);
    CHECK(one->left == Catch::Approx(.7969).margin(1e-3));
    CHECK(one->right == Catch::Approx(5.4204).margin(1e-3));
    CHECK(one->advance == Catch::Approx(6.9146).margin(1e-3));
    const auto twice = fonts.ink("Inter", U'1', 34, 400);
    CHECK(twice->right == Catch::Approx(one->right * 2).margin(1e-3));
    const auto bold = fonts.ink("Inter", U'1', 17, 700);
    CHECK(bold->advance > one->advance + .1f);   // (its weight axis set)
    CHECK_FALSE(fonts.ink("Nope", U'1', 17, 400));
}

TEST_CASE("runs layout: glyphs placed by the outlines' ink where the face is there, by the port's otherwise", "[core][text]")
{
    std::ifstream in(std::string(OOIDGET_CORE_SOURCE) + "/tests/fonts/InterVariable.ttf", std::ios::binary);
    auto fonts = std::make_shared<ooidget::FontOutlines>();
    fonts->add("Inter", { (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>() });
    const json def =
        json::parse(R"J({ "size": [100, 20], "state": { "t": "13" }, "layers": [ { "runs": [ { "text": "s.t" } ], "box": [0, 0, 100, 20], "size": 17, "align": "left", "alignBy": "advance" } ] })J");
    const auto xs = [&](bool withOutlines) {
        Fixed m;
        Core c;
        c.measure = &m;
        if (withOutlines) c.outlines = fonts;
        const ooidget::Frame f = c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 0);
        std::vector<float> out;
        const auto take = [&](const ooidget::DrawSegments& segs) {
            for (const auto& s : segs)
                for (const auto& op : *s.ops)
                    if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as))
                        for (const auto& g : r->glyphs) out.push_back(g.at.x);
        };
        take(*f.roots[0].body);
        take(f.roots[0].text);
        return out;
    };
    CHECK(xs(false)[1] - xs(false)[0] == Catch::Approx(10));   // (the port's: every advance 10)
    CHECK(xs(true)[1] - xs(true)[0] == Catch::Approx(fonts->ink("Inter", U'1', 17, 400)->advance).margin(1e-3));   // ("1"'s own advance)
}

TEST_CASE("draw list: a text's colour named \"$key\" is the state's, kept or not", "[core][drawlist]")
{
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "hue": "#336699" }, "layers": [
      { "text": "'F'", "box": [0, 0, 100, 20], "size": 12, "color": "$hue" },
      { "text": "'G'", "box": [0, 20, 100, 20], "size": 12, "runs": [ { "text": "G", "color": "$hue" } ] } ] })J");
    const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };
    const ooidget::Rect at{ 0, 0, 100, 40 };
    for (const bool retain : { true, false }) {
        Core c;
        c.retain = retain;
        const json a = ooidget::toJson(c.frame(def, at, none, 1, 1, 0));
        REQUIRE(a["ops"].size() == 2);
        CHECK(a["ops"][0]["color"] == "#336699");
        c.applyPatch({ { "hue", "#aa0000" } });
        const json b = ooidget::toJson(c.frame(def, at, none, 1, 1, 1));
        CHECK(b["ops"][0]["color"] == "#aa0000");   // (a change of the state reaches the text's colour)
        CHECK(b.dump().find("$hue") == std::string::npos);   // (and nothing is drawn with the name itself)
    }
}

TEST_CASE("draw list: rotation-only state invalidates retained geometry", "[core][drawlist]")
{
    const json def =
        json::parse(R"J({"size":[130,130],"state":{"value":0.5},"layers":[{"shape":"rect","box":[0,0,130,130],"rotate":"-148+296*s.value","effects":[{"type":"fill","color":"#fff"}]}]})J");
    Core kept, live;
    live.retain = false;
    const ooidget::Rect at{ 0, 0, 130, 130 };
    for (const double value : { .5, .5, 0., 0., 1., 1., .5 }) {
        kept.applyPatch({ { "value", value } });
        live.applyPatch({ { "value", value } });
        const auto a = ooidget::toJson(kept.frame(def, at, none, 1, 1, 0));
        const auto b = ooidget::toJson(live.frame(def, at, none, 1, 1, 0));
        CHECK(a == b);
        CHECK(a["ops"][0].value("rotate", 0.0) == Catch::Approx(-148 + 296 * value).margin(.001));
    }
}

TEST_CASE("draw list: static SVG rotates around its resolved frame with state", "[core][drawlist]")
{
    const json def = json::parse(R"J({"size":[100,80],"state":{"angle":0},"layers":[{"svg":"<path d='M0 0L10 0L10 5Z' fill='#fff'/>","frame":{"l":10,"t":20,"w":40,"h":20},"rotate":"s.angle"}]})J");
    Core kept, live;
    live.retain = false;
    const ooidget::Rect at{ 0, 0, 100, 80 };
    for (const int angle : { 0, 0, 15, 15, -45, -45, 0 }) {
        kept.applyPatch({ { "angle", angle } });
        live.applyPatch({ { "angle", angle } });
        const auto a = ooidget::toJson(kept.frame(def, at, none, 1, 1, 0));
        const auto b = ooidget::toJson(live.frame(def, at, none, 1, 1, 0));
        CHECK(a == b);
        const auto doc = a["ops"][0]["svg"].get<std::string>();
        if (angle) CHECK(doc.find("rotate(" + std::to_string(angle) + " 30 30)") != std::string::npos);
        else CHECK(doc.find("rotate(") == std::string::npos);
    }
}

TEST_CASE("draw list: the same frame is the same list, kept or not", "[core][drawlist]")
{
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "v": 0.5, "label": "Hi", "c": "#102030" }, "layers": [
      { "shape": "rect", "radius": 4, "box": [0, 0, 100, 40], "effects": [ { "type": "fill", "color": "$c" } ] },
      { "shape": "ellipse", "boxExpr": "[s.v * 50, 0, 20, 20]", "rotate": "s.v * 90", "effects": [ { "type": "fill", "color": "#fff" } ] },
      { "text": "s.label", "box": [10, 10, 80, 20], "size": 12, "color": "#ff0000", "align": "right" },
      { "svgExpr": "'<rect width=\"' + s.v * 10 + '\" height=\"4\"/>'" }, { "image": "a.png", "box": [0, 0, 8, 8] }, { "slot": "stage", "box": [0, 20, 8, 8] }, { "primitive": "lcd", "box": [0, 30, 8, 8] } ],
      "children": [ { "use": "kid", "x": 50, "y": 20 } ] })J");
    const json kid = json::parse(R"J({ "size": [10, 10], "clip": true, "layers": [ { "shape": "rect", "effects": [ { "type": "fill", "color": "#00ff00" } ] } ] })J");
    const Core::Resolve r = [&](const std::string& n) -> const json* { return n == "kid" ? &kid : nullptr; };
    const ooidget::Rect at{ 0, 0, 100, 40 };
    Core kept, live;
    live.retain = false;
    json first;
    for (int f = 0; f < 4; ++f) {
        const json a = ooidget::toJson(kept.frame(def, at, r, 1, 1, f)), b = ooidget::toJson(live.frame(def, at, r, 1, 1, f));
        CHECK(a == b);
        if (f == 0) first = a;
        else CHECK(a == first);   // (frame after frame, its plan reused)
    }
    const json& ops = first["ops"];
    REQUIRE(ops.size() == 8);
    CHECK(ops[0]["op"] == "shape");
    CHECK(ops[0]["effects"][0]["color"] == "#102030");
    CHECK(ops[0]["radius"] == 4);
    CHECK(ops[1]["rect"] == json::array({ 25, 0, 20, 20 }));
    CHECK(ops[1]["rotate"].get<double>() > 44.9);
    CHECK(ops[2]["op"] == "text");
    CHECK(ops[2]["text"] == "Hi");
    CHECK(ops[2]["align"] == "right");
    CHECK(ops[3]["op"] == "svg");
    CHECK(ops[4]["op"] == "image");
    CHECK(ops[4]["name"] == "a.png");
    CHECK(ops[5]["kind"] == "slot");
    CHECK(ops[6]["kind"] == "primitive");
    CHECK(ops[7]["op"] == "group");
    CHECK(ops[7]["path"] == "0");
    CHECK(ops[7]["clip"] == true);
    CHECK(ops[7]["ops"][0]["op"] == "shape");
    // (a change shows in the list, and nowhere else)
    kept.applyPatch({ { "label", "Yo" } });
    const json changed = ooidget::toJson(kept.frame(def, at, r, 1, 1, 9));
    CHECK(changed["ops"][2]["text"] == "Yo");
    CHECK(changed["ops"][0] == ops[0]);
    if (std::getenv("OOIDGET_DRAWLIST_SHOW")) std::printf("%s\n", first.dump(1).c_str());
}

TEST_CASE("a node drawn live is planned again only when what it reads changes; its slot's state is always the state now", "[core][drawlist]")
{
    const json def = { { "size", { 100, 40 } },
                       { "state", { { "label", "a" }, { "other", 0 } } },
                       { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#808080" } } }) } },
                                                 { { "slot", "scope" }, { "box", { 0, 0, 50, 40 } } },
                                                 { { "text", "s.label" }, { "box", { 50, 0, 50, 40 } } } }) } };
    Headless t(def, 100, 40);
    const auto slotState = [](const ooidget::Frame& f) {
        for (const auto& s : *f.roots[0].body)
            for (const auto& op : *s.ops)
                if (const auto* h = std::get_if<ooidget::HostOp>(&op.as)) return *h->state;
        return json();
    };
    const auto textOf = [](const ooidget::Frame& f) {
        for (const auto& s : *f.roots[0].body)
            for (const auto& op : *s.ops)
                if (const auto* x = std::get_if<ooidget::TextOp>(&op.as)) return x->text;
        return std::wstring();
    };
    t.frame();
    t.frame();
    const ooidget::Frame a = t.frame(), b = t.frame();
    REQUIRE_FALSE(a.roots[0].keepable);
    CHECK(a.roots[0].body == b.roots[0].body);   // (still: its plan as it was - nothing evaluated)
    t.core.state["label"] = "b";
    const ooidget::Frame c = t.frame();
    CHECK(textOf(c) == L"b");
    t.core.state["other"] = 7;
    const ooidget::Frame e = t.frame();
    CHECK(slotState(e)["other"] == 7);   // (what the host reads of it: never a frame behind)
    const ooidget::Frame g = t.frame(), h = t.frame();
    CHECK(g.roots[0].body == h.roots[0].body);
    CHECK(textOf(h) == L"b");
    CHECK(slotState(h)["other"] == 7);
    Core live;
    live.retain = false;
    live.state = t.core.state;
    CHECK(ooidget::toJson(live.frame(def, { 0, 0, 100, 40 }, none, 1, 1, t.now)) == ooidget::toJson(h));   // (the same list as one planned afresh)
}

TEST_CASE("findWhere: the part whose state, as laid out, holds a value - its own, or bound from its parent's", "[core]")
{
    const json leaf = { { "size", { 10, 10 } }, { "state", { { "id", "" } } }, { "layers", kBoxLayer } };
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "picked": "b" },
      "children": [ { "use": "leaf", "props": { "id": "a" } }, { "use": "leaf", "x": 30, "props": { "id": "b" } }, { "use": "leaf", "x": 60, "bind": { "id": "picked" } } ] })J");
    Headless t(def, 100, 40);
    t.kids["leaf"] = leaf;
    t.frame();
    CHECK(t.core.findWhere("id", "a").x == 0);
    CHECK(t.core.findWhere("id", "b").x == 30);   // (the first in drawing order)
    CHECK(t.core.findWhere("picked", "b").w == 100);   // (the root's own)
    t.core.state["picked"] = "c";
    t.frame();
    CHECK(t.core.findWhere("id", "c").x == 60);   // (bound: the parent's value)
    CHECK(t.core.findWhere("id", "zz").w == 0);
}

namespace {
// (a switch and a checkbox drawn alike: a click flips "on", kept as the child's own state - nothing binds it)
json flipper() { return { { "size", { 20, 10 } }, { "state", { { "on", false } } }, { "layers", kBoxLayer }, { "interaction", "({ click(s) { return { on: !s.on } } })" } }; }

// (a child's entry: its component, "on" off in its props, and more of its fields)
json child(const std::string& use, const json& more = json::object())
{
    json e = { { "use", use }, { "props", { { "on", false } } } };
    e.update(more);
    return e;
}

// (a page of such children, each at 0, 30, 60 ...: clicked by place, their "on" read as drawn, in order)
struct Switches : Headless {
    explicit Switches(const json& entries) : Headless({ { "size", { 100, 40 } } }, 100, 40)
    {
        kids["switch"] = kids["check"] = flipper();
        place(entries);
    }
    void place(json entries)   // (the host's page drawn anew: each child at 0, 30, 60 ...)
    {
        for (size_t i = 0; i < entries.size(); ++i) entries[i]["x"] = 30 * (int)i;
        def["children"] = std::move(entries);
        frame();
    }
    void click(int i)
    {
        core.pointerDown(30.f * (float)i + 5, 5, now + 1);
        core.pointerUp(30.f * (float)i + 5, 5, now + 2);
        frame();
    }
    std::vector<bool> on() const
    {
        std::vector<bool> out;
        for (const auto& [view, box] : core.findAll("on")) out.push_back(view["on"].get<bool>());
        return out;
    }
};
}

TEST_CASE("a child's own state is its identity's: a different component or key at its place starts without it", "[core][own]")
{
    SECTION("a tab's switch flipped, the next tab's control at that place - another component - draws its own props")
    {
        Switches t(json::array({ child("switch") }));
        t.click(0);
        CHECK(t.on() == std::vector<bool>{ true });
        CHECK(t.core.state["#children"].contains("0|switch"));   // (its place, then its component)
        t.place(json::array({ child("check") }));
        CHECK(t.on() == std::vector<bool>{ false });
        t.click(0);
        CHECK(t.on() == std::vector<bool>{ true });
        t.click(0);
        t.place(json::array({ child("switch") }));   // (the first tab's switch back: its own state, kept by its identity)
        CHECK(t.on() == std::vector<bool>{ true });
    }
    SECTION("the same component at the same place, another key or id: Bluetooth is not Wi-Fi's switch")
    {
        Switches t(json::array({ child("switch", { { "key", "wifi" } }) }));
        t.click(0);
        CHECK(t.on() == std::vector<bool>{ true });
        t.place(json::array({ child("switch", { { "key", "bluetooth" } }) }));
        CHECK(t.on() == std::vector<bool>{ false });
        t.place(json::array({ child("switch", { { "id", 7 } }) }));   // (an id - a number too - when it has no key)
        CHECK(t.on() == std::vector<bool>{ false });
        t.place(json::array({ child("switch", { { "key", "wifi" } }) }));
        CHECK(t.on() == std::vector<bool>{ true });
    }
}

TEST_CASE("a child's own state with its identity unchanged: kept across frames and redrawn pages, over its props, as before", "[core][own]")
{
    Switches t(json::array({ child("switch"), child("switch", { { "id", "b" } }) }));
    t.click(0);
    t.click(1);
    for (int i = 0; i < 3; ++i) t.frame();
    CHECK(t.on() == std::vector<bool>{ true, true });
    t.place(json::array({ child("switch", { { "props", { { "on", false }, { "label", "Wi-Fi" } } } }), child("switch", { { "id", "b" } }) }));
    CHECK(t.on() == std::vector<bool>{ true, true });   // (the page made anew, its props changed: its own state still outranks them)
    t.click(0);
    CHECK(t.on() == std::vector<bool>{ false, true });
}

TEST_CASE("a keyed child's own state follows its key among its siblings; a repeated one's stays with its item", "[core][own]")
{
    Switches t(json::array({ child("switch", { { "key", "a" } }), child("switch", { { "key", "b" } }), child("switch") }));
    t.click(0);
    CHECK(t.on() == std::vector<bool>{ true, false, false });
    t.place(json::array({ child("switch", { { "key", "b" } }), child("switch", { { "key", "a" } }), child("switch") }));
    CHECK(t.on() == std::vector<bool>{ false, true, false });
    t.def["state"] = { { "rows", json::array({ json::object(), json::object() }) } };
    t.place(json::array({ child("switch", { { "key", "row" }, { "each", "rows" } }) }));
    t.click(0);   // (both items at 0: the last drawn, item 1, on top)
    CHECK(t.on() == std::vector<bool>{ false, true });
    CHECK(t.core.state["#children"].contains("/key:row.1|switch"));
}

TEST_CASE("a value moving at the root builds again only the parts that read it, not the tree under the root", "[core][layout]")
{
    const json leaf = { { "size", { 10, 10 } }, { "state", { { "v", 0 } } }, { "layers", kBoxLayer } };
    const json group = { { "size", { 40, 20 } }, { "children", json::array({ { { "use", "leaf" } }, { { "use", "leaf" }, { "x", 20 } } }) } };
    const json def = { { "size", { 100, 40 } },
                       { "state", { { "v", 0 } } },
                       { "children", json::array({ { { "use", "leaf" }, { "bind", { { "v", "v" } } } }, { { "use", "group" }, { "y", 20 } } }) } };
    Headless t(def, 100, 40);
    t.kids["leaf"] = leaf;
    t.kids["group"] = group;
    t.frame();
    t.frame();
    const size_t planned = t.core.nodesPlanned;
    t.frame();
    CHECK(t.core.nodesPlanned == planned);   // (still: the containers, with no layers, plan nothing; the leaves are kept)
    const size_t built = t.core.subtreesBuilt;
    t.core.state["v"] = 1;
    const json moved = ooidget::toJson(t.frame());
    CHECK(t.core.subtreesBuilt - built == 2);   // (the root and the leaf bound to v; the group and its leaves kept)
    Headless fresh(def, 100, 40);
    fresh.kids = t.kids;
    fresh.core.state["v"] = 1;
    CHECK(ooidget::toJson(fresh.frame()) == moved);   // (the same frame as one built whole)
}

TEST_CASE("one core shown to two people in turn, each with a state of their own: each one's tree kept, nothing built again at rest", "[core][layout]")
{
    // (the authoring tool's interface hosts: one core each, every person's frame made on it with that person's state - a frame of one
    // keeps what that one's last built; another's frame in between costs it nothing)
    const json leaf = { { "size", { 10, 10 } }, { "state", { { "v", 0 } } }, { "layers", kBoxLayer } };
    const json def = { { "size", { 100, 40 } },
                       { "state", { { "v", 0 }, { "w", 0 } } },
                       { "children",
                         json::array({ { { "use", "leaf" }, { "bind", { { "v", "v" } } } }, { { "use", "leaf" }, { "x", 20 }, { "bind", { { "v", "w" } } } }, { { "use", "leaf" }, { "x", 40 } } }) } };
    Headless t(def, 100, 40);
    t.kids["leaf"] = leaf;
    json ada = def["state"], grace = def["state"];
    grace["v"] = 1;
    grace["w"] = 2;
    const auto as = [&](const char* who, json& s) {
        t.core.treeFor(who);
        t.core.state = s;
        const json f = ooidget::toJson(t.frame());
        s = t.core.state;
        return f;
    };
    as("ada", ada);
    const json graceFrame = as("grace", grace);
    const json adaFrame = as("ada", ada);
    as("grace", grace);
    const size_t built = t.core.subtreesBuilt, planned = t.core.nodesPlanned;
    for (int i = 0; i < 4; ++i) {
        CHECK(as("ada", ada) == adaFrame);
        CHECK(as("grace", grace) == graceFrame);
    }
    CHECK(t.core.subtreesBuilt - built == 0);   // (each one's frame as theirs last was: kept whole)
    CHECK(t.core.nodesPlanned - planned == 0);
    grace["w"] = 3;
    as("grace", grace);
    CHECK(t.core.subtreesBuilt - built == 2);   // (the root and the leaf bound to w; the others kept)
    t.core.treeDrop("grace");
    as("grace", grace);
    CHECK(t.core.subtreesBuilt - built == 6);   // (dropped: built whole again, as a new person's)
    Headless fresh(def, 100, 40);
    fresh.kids = t.kids;
    fresh.core.state = grace;
    CHECK(ooidget::toJson(fresh.frame()) == as("grace", grace));   // (the same frame as one built whole)
}

TEST_CASE("a row narrowed and widened again, children shown and gone by their when: each frame the one built whole", "[core][layout]")
{
    // (the authoring tool's sides: a strip, a list that gives way first, a gap, a cube - its window narrowed and widened, the list's
    // items arriving after it first laid out; whatever the core kept from an earlier frame, the same frame as a fresh core's)
    const json row = { { "size", { 20, 20 } }, { "state", { { "label", "" } } }, { "layers", json::array({ { { "text", "s.label" } } }) } };
    const json column = { { "size", { 156, 300 } },
                          { "state", { { "items", json::array() } } },
                          { "layout", { { "dir", "column" } } },
                          { "children", json::array({ { { "use", "row" }, { "each", "items" }, { "basis", 20 }, { "bindItem", { { "label", "name" } } } } }) } };
    const json box = { { "size", { 10, 10 } }, { "layers", kBoxLayer } };
    json def = json::parse(R"J({ "size": [800, 500], "state": { "items": [], "cube": [] }, "layout": { "dir": "row", "gap": 8, "align": "start" },
      "children": [ { "use": "box", "basis": 40, "align": "stretch" },
                    { "use": "column", "basis": 156, "min": 112, "importance": 1, "yield": "shrink", "align": "stretch", "bind": { "items": "items" }, "when": "s.items.length" },
                    { "use": "box", "basis": 400, "flex": 1 },
                    { "use": "box", "basis": 64, "importance": 2, "when": "s.cube.length" } ] })J");
    Headless t(def, 800, 500);
    t.kids = { { "row", row }, { "column", column }, { "box", box } };
    const auto same = [&](float w, const json& st) {
        t.w = w;
        t.def["size"] = { w, 500 };
        t.core.state = st;
        t.frame();
        const json kept = ooidget::toJson(t.frame());
        Headless fresh(t.def, w, 500);
        fresh.kids = t.kids;
        fresh.core.state = st;
        fresh.frame();
        INFO("at " << w);
        CHECK(ooidget::toJson(fresh.frame()) == kept);
        const ooidget::Rect a = t.core.findWhere("label", "Box 1"), b = fresh.core.findWhere("label", "Box 1");   // (a part of a child gone: found by neither)
        CHECK(a.x == b.x);
        CHECK(a.w == b.w);
    };
    same(1400, { { "items", json::array({ { { "name", "Box 1" } } }) }, { "cube", json::array() } });
    same(1400, { { "items", json::array() }, { "cube", json::array() } });   // (the list gone by its when: its rows with it)
    const json none = { { "items", json::array() }, { "cube", json::array() } };
    const json full = { { "items", json::array({ { { "name", "Box 1" } }, { { "name", "Fillet 1" } } }) }, { "cube", json::array({ 1 }) } };
    same(1400, none);
    same(1400, full);
    for (const float w : { 780.f, 680.f, 1000.f, 900.f, 800.f, 700.f, 660.f, 1400.f }) same(w, full);
    same(680, none);
    same(680, full);
    same(1400, full);
}

TEST_CASE("a slot is the host's to draw every frame it is shown: never in a kept picture, its neighbours kept", "[core][drawlist]")
{
    // (host.md: the host receives each slot's name and box every frame - a slot drawn into a picture is the host's drawing of
    // the frame it was made in, its own cached drawings inside it stale)
    const json fill = json::array({ { { "type", "fill" }, { "color", "#808080" } } });
    const json def = { { "size", { 100, 40 } },
                       { "layers", json::array({ { { "shape", "rect" }, { "effects", fill } },
                                                 { { "shape", "rect" }, { "box", { 0, 0, 50, 40 } }, { "effects", fill } },
                                                 { { "slot", "scope" }, { "box", { 10, 10, 20, 20 } } },
                                                 { { "shape", "rect" }, { "box", { 50, 0, 50, 40 } }, { "effects", fill } } }) } };
    Core core;
    for (int f = 0; f < 4; ++f) {
        const ooidget::Frame fr = core.frame(def, { 0, 0, 100, 40 }, none, 1, 1, f);
        REQUIRE(fr.roots.size() == 1);
        REQUIRE(fr.roots[0].body);
        CHECK_FALSE(fr.roots[0].keep);
        int slots = 0, keptShapes = 0;
        for (const auto& s : *fr.roots[0].body)
            for (const auto& op : *s.ops) {
                if (const auto* h = std::get_if<ooidget::HostOp>(&op.as); h && h->kind == "slot") {
                    ++slots;
                    CHECK_FALSE(s.keep);
                    CHECK(s.count == 1);
                } else if (s.keep) ++keptShapes;
            }
        CHECK(slots == 1);
        if (f > 0) CHECK(keptShapes == 3);   // (the shapes unchanged: kept by their runs, either side of it)
    }
}

TEST_CASE("a slot's component is never taken for another with the same expressions: a plain shape's picture is not its", "[core][drawlist]")
{
    // (two components with nothing computed have the same script; what their layers are - a shape, a slot - is each one's own:
    // the slot drawn live every frame, wherever the shape came first)
    const json shape = json::parse(R"J({ "size": [40, 20], "layers": [ { "shape": "rect", "frame": { "l": 0, "t": 0, "r": 0, "b": 0 }, "effects": [ { "type": "fill", "color": "#808080" } ] } ] })J");
    const json slot = json::parse(R"J({ "size": [40, 20], "layers": [ { "slot": "scope", "frame": { "l": 0, "t": 0, "r": 0, "b": 0 } } ] })J");
    const json def = json::parse(R"J({ "size": [100, 20], "children": [ { "use": "shape" }, { "use": "slot", "x": 50 } ] })J");
    Headless t(def, 100, 20);
    t.kids["shape"] = shape;
    t.kids["slot"] = slot;
    for (int f = 0; f < 4; ++f) {
        const ooidget::Frame fr = t.frame();
        REQUIRE(fr.roots[0].kids.size() == 2);
        const ooidget::DrawNode& s = fr.roots[0].kids[1];
        CHECK_FALSE(s.keepable);
        CHECK_FALSE(s.keep);
        int slots = 0;
        for (const auto& seg : *s.body)
            for (const auto& op : *seg.ops)
                if (const auto* h = std::get_if<ooidget::HostOp>(&op.as); h && h->kind == "slot") {
                    ++slots;
                    CHECK_FALSE(seg.keep);
                }
        CHECK(slots == 1);
        CHECK(fr.roots[0].kids[0].keepable);   // (the shape kept as ever)
    }
}

TEST_CASE("slot: \"$key\" takes its name from the view, a missing name draws nothing", "[core][drawlist]")
{
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "page": "fx" }, "layers": [ { "slot": "$page", "box": [0, 0, 50, 40] } ] })J");
    const ooidget::Rect at{ 0, 0, 100, 40 };
    Core c;
    json ops = ooidget::toJson(c.frame(def, at, nullptr, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["kind"] == "slot");
    CHECK(ops[0]["name"] == "fx");
    CHECK(c.slotAt(10, 10) == "fx");
    c.applyPatch({ { "page", "init" } });
    ops = ooidget::toJson(c.frame(def, at, nullptr, 1, 1, 1))["ops"];
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["name"] == "init");
    CHECK(c.slotAt(10, 10) == "init");
    c.applyPatch({ { "page", 3 } });
    ops = ooidget::toJson(c.frame(def, at, nullptr, 1, 1, 2))["ops"];
    CHECK(ops.empty());
    CHECK(c.slotAt(10, 10).empty());
    // (its box from its frame, as any layer's: anchored to the node's edges)
    const json framed = json::parse(R"J({ "size": [100, 40], "layers": [ { "slot": "s", "frame": { "l": 10, "t": 5, "r": 10, "b": 5 } } ] })J");
    Core f;
    ops = ooidget::toJson(f.frame(framed, at, nullptr, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["rect"] == json::array({ 10, 5, 80, 30 }));
    Core fb;
    fb.slotFallbacks = true;
    const json framedFb = json::parse(R"J({ "size": [100, 40], "layers": [ { "slot": "s", "frame": { "l": 10, "t": 5, "r": 10, "b": 5 }, "fallback": { "image": "a.svg" } } ] })J");
    ops = ooidget::toJson(fb.frame(framedFb, at, nullptr, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["rect"] == json::array({ 10, 5, 80, 30 }));
}

TEST_CASE("slot: a host that draws no slots draws each one's fallback, in its box", "[core][drawlist]")
{
    const json def = json::parse(R"J({ "size": [100, 40], "layers": [
      { "slot": "stage", "box": [10, 5, 50, 30], "fallback": { "image": "stage.svg" } },
      { "slot": "bare", "box": [0, 0, 8, 8] } ] })J");
    const ooidget::Rect at{ 0, 0, 100, 40 };
    Core hosted;
    json ops = ooidget::toJson(hosted.frame(def, at, nullptr, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["kind"] == "slot");
    CHECK(ops[1]["kind"] == "slot");
    Core preview;
    preview.slotFallbacks = true;
    ops = ooidget::toJson(preview.frame(def, at, nullptr, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["op"] == "image");
    CHECK(ops[0]["name"] == "stage.svg");
    CHECK(ops[0]["rect"] == json::array({ 10, 5, 50, 30 }));
    CHECK(ops[1]["kind"] == "slot");   // (none to draw: still the host's)
    // (a used component's slots too, and the tokens still applied)
    const json kid = json::parse(R"J({ "size": [20, 20], "layers": [ { "slot": "k", "fallback": { "shape": "rect", "effects": [ { "type": "fill", "color": "{c}" } ] } } ] })J");
    const json parent = json::parse(R"J({ "size": [40, 40], "layers": [], "children": [ { "use": "kid" } ] })J");
    const Core::Resolve r = [&](const std::string& n) -> const json* { return n == "kid" ? &kid : nullptr; };
    Core tok;
    tok.slotFallbacks = true;
    tok.tokens = { { "c", "#123456" } };
    const json kidOps = ooidget::toJson(tok.frame(parent, at, r, 1, 1, 0))["ops"][0]["ops"];
    REQUIRE(kidOps.size() == 1);
    CHECK(kidOps[0]["op"] == "shape");
    CHECK(kidOps[0]["effects"][0]["color"] == "#123456");
}

TEST_CASE("draw list: an extension contributes ops, absent a host op stands in", "[core][drawlist]")
{
    struct Lcd final : ooidget::Extension {
        bool emit(const std::string& kind, const json&, ooidget::Rect box, const json&, ooidget::DrawOps& out) override
        {
            if (kind != "lcd") return false;
            ooidget::DrawOp o;
            o.rect = box;
            o.as = ooidget::ImageOp{ "lcd.png" };
            out.push_back(std::move(o));
            return true;
        }
    } lcd;
    const json def = json::parse(R"J({ "size": [10, 10], "layers": [ { "primitive": "lcd" }, { "primitive": "other" } ] })J");
    Core c;
    c.extension = &lcd;
    const json ops = ooidget::toJson(c.frame(def, { 0, 0, 10, 10 }, none, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["name"] == "lcd.png");
    CHECK(ops[1]["kind"] == "primitive");
}

namespace {
// a root laid out in W x H, each of its items a component of its size
ooidget::Frame layOut(Core& core, const json& root, std::vector<json>& parts, float W, float H)
{
    const Core::Resolve r = [&](const std::string& n) -> const json* {
        const size_t k = (size_t)std::stoul(n);
        return k < parts.size() ? &parts[k] : nullptr;
    };
    core.fillArea = true;
    return core.frame(root, { 0, 0, W, H }, r, 0, 1, 16);
}
json part(int w, int h) { return { { "size", json::array({ w, h }) }, { "role", "group" }, { "layers", json::array() } }; }
}

TEST_CASE("layout in the tree: a collapsing child is drawn scaled about its centre, faint, and takes no input below half", "[layout]")
{
    std::vector<json> parts{ part(100, 20), part(100, 20) };
    // (a fade of .8: 20 of its 100 given up - its minScale of .5 keeps it - and opacity ((.8 - .5) / .5)^2)
    json root = { { "size", json::array({ 180, 20 }) },
                  { "layout", { { "dir", "row" } } },
                  { "children", json::array({ { { "use", "0" }, { "importance", 0 }, { "minScale", 0.5 } }, { { "use", "1" } } }) } };
    Core core;
    const auto f = layOut(core, root, parts, 180, 20);
    const json ops = ooidget::toJson(f)["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["scale"].get<double>() == Catch::Approx(.8));
    CHECK(ops[0]["opacity"].get<double>() == Catch::Approx(.36));
    CHECK(ops[0]["rect"] == json::array({ 0, 2, 80, 16 }));
    CHECK(ops[1]["opacity"].get<double>() == 1);
    CHECK(core.boxes()["0"] == json::array({ 0, 2, 80, 16 }));
}

TEST_CASE("slots: each slot's box as laid out, in design units, whether or not the host draws it", "[layout]")
{
    json a = part(40, 20), b = part(30, 20);
    a["layers"] = json::array({ { { "slot", "left" } } });
    b["layers"] = json::array({ { { "slot", "right" }, { "box", json::array({ 2, 4, 10, 8 }) } } });
    std::vector<json> parts{ a, b };
    json root = { { "size", json::array({ 100, 20 }) }, { "layout", { { "dir", "row" }, { "gap", 6 }, { "pad", 2 } } }, { "children", json::array({ { { "use", "0" } }, { { "use", "1" } } }) } };
    const Core::Resolve r = [&](const std::string& n) -> const json* { return &parts[(size_t)std::stoul(n)]; };
    Core core;
    core.frame(root, { 0, 0, 200, 40 }, r, 2, 1, 16);   // (drawn at twice its size: the slots still in its own units)
    CHECK(core.slots() == json{ { "left", json::array({ 2, 2, 40, 16 }) }, { "right", json::array({ 50, 6, 10, 8 }) } });
}

TEST_CASE("layout in the tree: a collapsing child takes input over its full box, as drawn scaled its own children too", "[layout]")
{
    // (a fade of .8: drawn at [0, 2, 80, 16], its full box [-10, 0, 100, 20] about the same centre; its part in the top row of that box)
    const json top = { { "size", json::array({ 100, 2 }) }, { "role", "group" }, { "layers", json::array() } };
    json shrinks = part(100, 20);
    shrinks["children"] = json::array({ { { "use", "2" }, { "frame", { { "l", 0 }, { "t", 0 }, { "r", 0 }, { "h", 2 } } } } });
    std::vector<json> parts{ shrinks, part(100, 20), top };
    json root = { { "size", json::array({ 180, 20 }) },
                  { "layout", { { "dir", "row" } } },
                  { "children", json::array({ { { "use", "0" }, { "importance", 0 }, { "minScale", 0.5 } }, { { "use", "1" } } }) } };
    Core core;
    layOut(core, root, parts, 180, 20);
    std::string path;
    REQUIRE(core.hit(40, 1, path));
    CHECK(path == "0/0");   // (above what is drawn of it, inside its full box: its own part)
    REQUIRE(core.hit(40, 10, path));
    CHECK(path == "0");   // (what is drawn of it, below that part)
    REQUIRE(core.hit(40, 19, path));
    CHECK(path == "0");   // (below what is drawn, still its full box)
}

namespace {
const json noOther = json::object();
json firstOp(Core& core, const json& def, const json& tokens = noOther)
{
    core.fillArea = true;
    core.tokens = tokens;
    const json ops = ooidget::toJson(core.frame(def, { 0, 0, 40, 20 }, none, 1, 1, 16))["ops"];
    REQUIRE(!ops.empty());
    return ops[0];
}
const Core::ModuleOf modulesOf(const std::map<std::string, std::string>& m)
{
    return [m](const std::string& n) {
        const auto it = m.find(n);
        return it == m.end() ? std::string() : it->second;
    };
}
}

TEST_CASE("tokens: references inside drawn markup are their values, others as written", "[core][tokens]")
{
    const json tokens = { { "color.ink", "#102030" }, { "size.gap", 3 } };
    CHECK(Core::tokenMarkup(R"(<a f="{color.ink}" g="{size.gap}" h="{color.none}"/>{x} {not a.ref})", tokens) == R"(<a f="#102030" g="3" h="{color.none}"/>{x} {not a.ref})");
    const json computed = json::parse(R"({ "size": [40, 20], "layers": [ { "svgExpr": "'<rect fill=\"{color.ink}\"/>'" } ] })");
    {
        Core c;
        const std::string doc = firstOp(c, computed, tokens)["svg"];
        CHECK(doc.find(R"(fill="#102030")") != std::string::npos);
    }
    const json written =
        json::parse(R"({ "size": [40, 20], "defs": "<linearGradient id=\"g\"><stop stop-color=\"{color.ink}\"/></linearGradient>", "layers": [ { "svg": "<rect fill=\"{color.ink}\"/>" } ] })");
    {
        Core c;
        const std::string doc = firstOp(c, written, tokens)["svg"];
        CHECK(doc.find("{color.ink}") == std::string::npos);
    }
    // (one layer's defs, seen by another's document: resolved there too)
    const json two =
        json::parse(R"({ "size": [40, 20], "layers": [ { "svgExpr": "'<rect/>'" }, { "svgExpr": "'<defs><linearGradient id=\"g\"><stop stop-color=\"{color.ink}\"/></linearGradient></defs>'" } ] })");
    {
        Core c;
        const std::string doc = firstOp(c, two, tokens)["svg"];
        CHECK(doc.find("{color.ink}") == std::string::npos);
        CHECK(doc.find("#102030") != std::string::npos);
    }
}

TEST_CASE("code modules: a bare { fn } is the component's own module's, else the one module that exports it", "[core][modules]")
{
    const json comp = json::parse(R"({ "widget": { "size": [40, 20], "layers": [ { "text": { "fn": "label" } } ] } })");
    const auto textOf = [&](const std::string& name, const std::map<std::string, std::string>& m) {
        std::vector<std::string> names;
        for (const auto& [n, s] : m) names.push_back(n);
        const json def = Core::runtimeWidget(comp, name, modulesOf(m), names);
        Core c;
        return firstOp(c, def).value("text", std::string());
    };
    CHECK(textOf("own", { { "own", "export const label = () => 'own'" }, { "other", "export const label = () => 'other'" } }) == "own");
    CHECK(textOf("user", { { "maker", "export function label() { return 'maker' }" }, { "unrelated", "export const more = 1" } }) == "maker");
    CHECK(textOf("user", { { "a", "export const label = () => 'a'" }, { "b", "const label = () => 'b'; export { label }" } }).empty());   // (two: name its module)
    CHECK(textOf("user", { { "a", "export const more = 1" } }).empty());
    // (a module not asked for by its name is not loaded: the one that exports it comes in with its imports)
    CHECK(textOf("user", { { "maker", "import { w } from './word'\nexport const label = () => w" }, { "word", "export const w = 'joined'" } }) == "joined");
    // (imports and exports are found where their words are, and only there: not inside a longer name)
    CHECK(textOf("user",
                 { { "maker",
                     "const reexport = 'a', export_default = 'b'\nimport d from './dep'\nimport { w as x } from './dep'\nconst label = () => reexport + export_default + d + x\nexport { label }" },
                   { "dep", "export const w = 'w'\nexport default 'd'" } }) == "abdw");
}

TEST_CASE("svg text: tspans are spans on one line, each with its own fill, none as raw markup", "[core][svg]")
{
    const json def = json::parse(
        R"({ "size": [40, 20], "layers": [ { "svgExpr": "'<text x=\"20\" y=\"10\" text-anchor=\"middle\" font-size=\"10\" font-weight=\"800\" letter-spacing=\"2\" fill=\"#111111\">one<tspan fill=\"#222222\">two &amp; </tspan><tspan fill=\"#333333\" fill-opacity=\"0.5\" font-size=\"8\" dx=\"4\">three</tspan></text>'" } ] })");
    Core c;
    const json op = firstOp(c, def);
    REQUIRE(op["op"] == "svg");
    REQUIRE(op.contains("texts"));
    const json& t = op["texts"];
    REQUIRE(t.size() == 3);
    CHECK(t[0]["content"] == "one");
    CHECK(t[0]["fill"] == 0x111111);
    CHECK(t[0]["joined"] == false);
    CHECK(t[0]["x"] == 20);
    CHECK(t[0]["anchor"] == "middle");
    CHECK(t[1]["content"] == "two & ");
    CHECK(t[1]["fill"] == 0x222222);
    CHECK(t[1]["joined"] == true);
    CHECK(t[1]["weight"] == 800);
    CHECK(t[1]["spacing"] == 2);
    CHECK(t[2]["content"] == "three");
    CHECK(t[2]["fill"] == 0x333333);
    CHECK(t[2]["alpha"].get<double>() == Catch::Approx(.5));
    CHECK(t[2]["size"] == 8);
    CHECK(t[2]["x"] == 4);
    // (a text with none, one span as ever; a tspan with an x of its own starts a line anchored afresh)
    const json lines = json::parse(R"({ "size": [40, 20], "layers": [ { "svgExpr": "'<text x=\"1\" y=\"2\">a<tspan x=\"1\" y=\"12\">b</tspan></text>'" } ] })");
    Core d;
    const json l = firstOp(d, lines)["texts"];
    REQUIRE(l.size() == 2);
    CHECK(l[1]["joined"] == false);
    CHECK(l[1]["y"] == 12);
}

TEST_CASE("svg text: placed and sized through its ancestors' transforms and viewports, their styles inherited", "[core][svg]")
{
    // (a drawing in mm fitted to the layer: a nested viewport, a group moved and scaled, the text's own transform; fill and size from a group)
    const json def = json::parse(
        R"({ "size": [200, 100], "layers": [ { "svgExpr": "'<svg x=\"10\" y=\"20\" width=\"100\" height=\"50\" viewBox=\"0 0 20 10\"><g font-size=\"2\" fill=\"#444444\"><g transform=\"translate(1 2) scale(2)\"><text x=\"3\" y=\"1\">a</text></g><text x=\"4\" y=\"5\" transform=\"translate(1,1)\">b</text></g></svg><g transform=\"matrix(1 0 0 1 7 8)\"><text x=\"1\" y=\"1\" font-size=\"6\">c</text></g><text x=\"9\" y=\"9\">d</text>'" } ] })");
    Core c;
    const json t = firstOp(c, def)["texts"];
    REQUIRE(t.size() == 4);
    // (the viewport: 20 x 10 into 100 x 50 at 10, 20 - a scale of 5)
    CHECK(t[0]["content"] == "a");
    CHECK(t[0]["x"].get<double>() == Catch::Approx(10 + 5 * (1 + 2 * 3)));
    CHECK(t[0]["y"].get<double>() == Catch::Approx(20 + 5 * (2 + 2 * 1)));
    CHECK(t[0]["size"].get<double>() == Catch::Approx(2 * 2 * 5));
    CHECK(t[0]["fill"] == 0x444444);
    CHECK(t[1]["x"].get<double>() == Catch::Approx(10 + 5 * 5));
    CHECK(t[1]["y"].get<double>() == Catch::Approx(20 + 5 * 6));
    CHECK(t[1]["size"].get<double>() == Catch::Approx(10));
    CHECK(t[1]["fill"] == 0x444444);
    // (out of the viewport and its group: nothing of theirs)
    CHECK(t[2]["x"].get<double>() == Catch::Approx(8));
    CHECK(t[2]["y"].get<double>() == Catch::Approx(9));
    CHECK(t[2]["size"] == 6);
    CHECK(t[2]["fill"] != 0x444444);
    CHECK(t[3]["x"] == 9);
    CHECK(t[3]["y"] == 9);
    CHECK(t[3]["size"] == 12);
    // (a viewport of another shape: fitted whole and centred, as the browser's default preserveAspectRatio does)
    const json wide = json::parse(R"({ "size": [200, 100], "layers": [ { "svgExpr": "'<svg width=\"100\" height=\"100\" viewBox=\"0 0 20 10\"><text x=\"0\" y=\"0\">e</text></svg>'" } ] })");
    Core d;
    const json e = firstOp(d, wide)["texts"];
    REQUIRE(e.size() == 1);
    CHECK(e[0]["x"].get<double>() == Catch::Approx(0));
    CHECK(e[0]["y"].get<double>() == Catch::Approx(25));
    CHECK(e[0]["size"].get<double>() == Catch::Approx(60));
}

TEST_CASE("layout in the tree: past its minScale a child is gone, the rest take its room", "[layout]")
{
    std::vector<json> parts{ part(100, 20), part(100, 20) };
    json root = { { "size", json::array({ 110, 20 }) },
                  { "layout", { { "dir", "row" } } },
                  { "children", json::array({ { { "use", "0" }, { "importance", 0 } }, { { "use", "1" }, { "flex", 1 } } }) } };
    Core core;
    layOut(core, root, parts, 110, 20);
    const json b = core.boxes();
    CHECK_FALSE(b.contains("0"));
    CHECK(b["1"] == json::array({ 0, 0, 110, 20 }));
}

TEST_CASE("layout in the tree: a column that scrolls is laid out as long as its items need, not squeezed", "[layout]")
{
    std::vector<json> parts{ part(50, 40) };
    json kids = json::array();
    for (int k = 0; k < 5; ++k) kids.push_back({ { "use", "0" } });
    json root = { { "size", json::array({ 50, 100 }) }, { "scroll", { { "y", "10" } } }, { "layout", { { "dir", "column" } } }, { "children", kids } };
    Core core;
    layOut(core, root, parts, 50, 100);
    const json b = core.boxes();
    CHECK(b["1"] == json::array({ 0, 30, 50, 40 }));
    CHECK(b["4"] == json::array({ 0, 150, 50, 40 }));
}

TEST_CASE("layout in the tree: a root without a layout fits by its scaling, minSize and aspect, centred", "[layout]")
{
    std::vector<json> parts;
    json root = { { "size", json::array({ 100, 100 }) }, { "minSize", json::array({ 60, 60 }) }, { "maxSize", json::array({ 200, 200 }) } };
    Core core;
    layOut(core, root, parts, 400, 300);
    CHECK(core.boxes()[""] == json::array({ 0, 0, 200, 200 }));
    CHECK(core.zoom() == 1);
    layOut(core, root, parts, 30, 30);   // (under its minSize: the picture smaller)
    CHECK(core.zoom() == Catch::Approx(.5));
}

TEST_CASE("a state put back from before the first layout gets its definition's defaults, its own values kept", "[state]")
{
    // (the authoring tool keeps each person's state and puts it back; one kept before anything was laid out had none of the defaults, and the
    // definition unchanged, they were never added: a frame sized from them came out empty)
    const json def = { { "size", { 100, 40 } }, { "state", { { "rowH", 26 }, { "label", "" } } } };
    Core c;
    layout(c, def, 0);
    CHECK(c.state["rowH"] == 26);
    c.state = { { "label", "mine" } };
    layout(c, def, 16);
    CHECK(c.state.value("rowH", json()) == 26);
    CHECK(c.state["label"] == "mine");
}

// The spacing audit: a row's gaps off the scale and uneven, a neighbour off the row's centre line, a padding uneven -
// each found, and named by the components concerned
TEST_CASE("Spacing audit finds gaps off the scale, a neighbour off centre, uneven padding", "[spacing]")
{
    const nlohmann::json nodes = {
        { "0", { { "r", { 0, 0, 200, 120 } }, { "use", "panel" } } },      { "0/0", { { "r", { 8, 8, 20, 104 } }, { "use", "toggle" } } },
        { "0/1", { { "r", { 36, 8, 40, 104 } }, { "use", "title" } } },   // (gap 8)
        { "0/2", { { "r", { 82, 11, 30, 104 } }, { "use", "chooser" } } },   // (gap 6, its centre 3 low)
        { "0/3", { { "r", { 120, 8, 70, 104 } }, { "use", "tabs" } } },   // (gap 8; right padding 10)
    };
    const auto found = ooidget::auditSpacing(nodes);
    const auto has = [&](const std::string& kind, const std::string& where) {
        return std::any_of(found.begin(), found.end(), [&](const ooidget::SpacingFinding& f) { return f.kind == kind && f.where.find(where) != std::string::npos; });
    };
    CHECK(has("off-scale gap", "title | chooser"));
    CHECK(has("uneven gaps", "panel"));
    CHECK(has("off centre", "chooser | tabs"));
    CHECK(has("uneven padding", "panel"));
    CHECK_FALSE(has("off-scale gap", "toggle | title"));
    nlohmann::json clean = nodes;
    clean["0/2"]["r"] = { 84, 8, 30, 104 };
    clean["0/3"]["r"] = { 122, 8, 70, 104 };
    CHECK(ooidget::auditSpacing(clean).empty());
    // (a control's insides - smaller than a panel - and centred content are not padding)
    const nlohmann::json knob = { { "0", { { "r", { 0, 0, 66, 70 } }, { "use", "knob" } } }, { "0/0", { { "r", { 7, 0, 52, 52 } }, { "use", "dial" } } } };
    CHECK(ooidget::auditSpacing(knob).empty());
}

TEST_CASE("the root grid as laid out: its inner box and each track, on the canvas, for a tool to draw its lines", "[layout]")
{
    const json cell = json::parse(R"J({ "size": [10, 10], "layers": [] })J");
    const Core::Resolve resolve = [&](const std::string& n) -> const json* { return n == "cell" ? &cell : nullptr; };
    const json def = json::parse(R"J({ "size": [200, 100], "layout": { "pad": 10, "gap": 10, "grid": { "columns": [40, "1fr", "2fr"], "rows": ["1fr", "1fr"] } },
        "children": [ { "use": "cell" }, { "use": "cell", "cell": { "column": 3, "row": 2 } } ] })J");
    Core core;
    core.fillArea = true;
    core.frame(def, { 5, 0, 200, 100 }, resolve, 0, 1, 16);
    const auto& g = core.rootGrid();
    REQUIRE(g.on);
    CHECK(g.inner.x == 15);
    CHECK(g.inner.w == 180);
    REQUIRE(g.columns.size() == 3);
    REQUIRE(g.rows.size() == 2);
    CHECK(g.columns[0].first == 15);
    CHECK(g.columns[0].second == 40);
    CHECK(g.columns[1].first == 65);
    CHECK(g.columns[1].second == Catch::Approx(40));
    CHECK(g.columns[2].second == Catch::Approx(80));
    CHECK(g.rows[1].first == Catch::Approx(55));
    const json flat = json::parse(R"J({ "size": [50, 50], "layers": [] })J");
    core.frame(flat, { 0, 0, 50, 50 }, resolve, 0, 1, 32);
    CHECK_FALSE(core.rootGrid().on);
}

TEST_CASE("core: clipped formatted inputs keep their caret visible without truncating state", "[core][textclip]")
{
    Fixed m;
    Core c;
    c.measure = &m;
    c.fillArea = true;
    c.retain = false;
    const json def = json::parse(
        R"J({"size":[100,20],"focusable":true,"state":{"t":"abcdefghijklmnopqrstuvwxyz1234"},"layers":[{"runs":[{"text":"s.t"}],"box":[10,0,60,20],"clip":true,"align":"left","alignBy":"advance","input":{"text":true,"value":"s.t","selectAll":true,"commit":"({ t: v })"}}]})J");
    const auto take = [](const ooidget::Frame& frame) {
        ooidget::RunsOp result;
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* run = std::get_if<ooidget::RunsOp>(&op.as)) result = *run;
        };
        for (const auto& node : frame.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return result;
    };
    auto frame = c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 0);
    auto run = take(frame);
    REQUIRE(run.clip);
    CHECK(run.clipBox.x == 10);
    CHECK(run.clipBox.w == 60);
    CHECK(run.glyphs.size() == 30);
    int exported = 0;
    const std::function<void(const json&)> inspect = [&](const json& j) {
        if (j.is_object() && j.value("op", json()) == "runs") {
            CHECK(j.value("clip", false));
            ++exported;
        }
        if (j.is_structured())
            for (const auto& value : j) inspect(value);
    };
    inspect(ooidget::toJson(frame));
    CHECK(exported == 1);
    ooidget::SvgWriter writer;
    std::vector<ooidget::SvgWriter::Host> hosts;
    CHECK(writer.nodeMarkup(frame.roots[0], "clipped", hosts).find("overflow=\"hidden\"") != std::string::npos);
    c.pointerDown(20, 5, 1);
    c.pointerUp(20, 5, 2);
    REQUIRE(c.editing());
    c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 3);
    c.key(0x23, false, false, false, 4);
    frame = c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 5);
    run = take(frame);
    CHECK(run.glyphs.front().at.x < 10);
    bool caret = false;
    for (const auto& fill : run.fills)
        if (fill.r.w <= 1.1f) {
            caret = true;
            CHECK(fill.r.x >= 10);
            CHECK(fill.r.x + fill.r.w <= 70);
        }
    CHECK(caret);
    c.key(0x24, false, false, false, 6);
    frame = c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 7);
    run = take(frame);
    CHECK(run.glyphs.front().at.x >= 10);
    c.character(L'X', 8);
    c.key(0x0D, false, false, false, 9);
    c.frame(def, { 0, 0, 100, 20 }, none, 1, 1, 10);
    CHECK(c.state["t"] == "Xabcdefghijklmnopqrstuvwxyz1234");
}

// A layout with kerning, as a renderer's whole line has it: each letter's advance, and a pair's kerning on the first's
// advance - "AV" closer than A's and V's advances alone. Its ink edges are not its advances, so a caret placed by ink
// shows. Text inputs on text layers are placed by its stops (TextMeasure::stops), as their text op is drawn; each call
// counted, so a frame's cost shows.
namespace {
struct Kerned final : ooidget::TextMeasure {
    static float advance(wchar_t c) { return c == L'A' ? 9 : c == L'V' ? 8 : c == L'T' ? 7 : c == L'R' ? 8 : c == L' ' ? 3 : 6; }
    static float kern(wchar_t a, wchar_t b)
    {
        const std::wstring p{ a, b };
        return p == L"AV" || p == L"VA" ? -2.f : p == L"AT" || p == L"TA" ? -1.f : 0.f;
    }
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float, bool) override { return { 12, 16, 9, 4 }; }
    Ink ink(std::wstring_view g, float, bool) override { return { 1, advance(g[0]) - 2, advance(g[0]) }; }
    std::vector<float> stops(std::wstring_view s, float, bool) override
    {
        ++stopsCalls;
        std::vector<float> at(s.size() + 1, 0.f);
        for (size_t k = 0; k < s.size(); ++k) at[k + 1] = at[k] + advance(s[k]) + (k + 1 < s.size() ? kern(s[k], s[k + 1]) : 0);
        return at;
    }
    // (where character k of s starts, and the line's width)
    float x(std::wstring_view s, size_t k) { return Kerned::stops(s, 13, false)[k]; }
    float width(std::wstring_view s) { return x(s, s.size()); }
    int stopsCalls = 0;
};
// (a text-layer input's def: its text "s.t", in [10, 0, 200, 20], as `extra` adds to its layer - "align", "wrap")
json textInputDef(const std::string& extra, bool input = true)
{
    return json::parse(R"J({"size":[220,20],"focusable":true,"state":{"t":"AVATAR"},"layers":[{"text":"s.t","box":[10,0,200,20],"size":13,"color":"#123456")J" + extra +
                       (input ? R"J(,"input":{"text":true,"live":true,"value":"s.t","commit":"({ t: v })"}}]})J" : "}]}"));
}
// (a frame's ops of the one root: its body's and its text's)
std::vector<ooidget::DrawOp> opsOf(const ooidget::Frame& frame)
{
    std::vector<ooidget::DrawOp> out;
    for (const auto& node : frame.roots)
        for (const auto* ss : { node.body ? &*node.body : nullptr, &node.text })
            if (ss)
                for (const auto& segment : *ss)
                    if (segment.ops) out.insert(out.end(), segment.ops->begin(), segment.ops->end());
    return out;
}
template <class Op> std::vector<Op> opsAs(const ooidget::Frame& frame)
{
    std::vector<Op> out;
    for (const auto& op : opsOf(frame))
        if (const auto* o = std::get_if<Op>(&op.as)) out.push_back(*o);
    return out;
}
void useKerned(Core& c, Kerned& m)
{
    c.measure = &m;
    c.fillArea = true;
    c.retain = false;
}
}

// Unfocused, a text layer's single-line input is drawn as the text it shows: the same draw list as the layer without its
// input - one text op, laid out whole by the renderer -, a wrapped one wrapped
TEST_CASE("core: an unfocused text-layer input draws as its text", "[core][caret]")
{
    Kerned m;
    for (const std::string extra : { std::string(), std::string(R"(,"wrap":true)"), std::string(R"(,"align":"right","valign":"bottom")") }) {
        Core a, b;
        useKerned(a, m);
        useKerned(b, m);
        const auto withInput = a.frame(textInputDef(extra), { 0, 0, 220, 20 }, none, 1, 1, 0);
        const auto without = b.frame(textInputDef(extra, false), { 0, 0, 220, 20 }, none, 1, 1, 0);
        CHECK(ooidget::toJson(withInput).dump() == ooidget::toJson(without).dump());
        const auto texts = opsAs<ooidget::TextOp>(withInput);
        REQUIRE(texts.size() == 1);
        CHECK(texts[0].text == L"AVATAR");
        CHECK(texts[0].wrap == (extra.find("wrap") != std::string::npos));
        CHECK(opsAs<ooidget::RunsOp>(withInput).empty());
    }
}

// Edited, it stays the same text op (nothing moves as the edit begins), its caret and selection under it where the
// renderer's whole line places each character: a click in the middle puts the caret between the characters there, the
// kerning of the pair either side in its place
TEST_CASE("core: an edited text-layer input's caret and selection follow its whole line", "[core][caret]")
{
    Kerned m;
    Core c;
    useKerned(c, m);
    const json def = textInputDef("");
    const auto before = opsAs<ooidget::TextOp>(c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0));
    // (character k's place: the line's width less its tail's - "AV|ATAR" at 9 - 2 + 8 - 2 = 13 from the text's left: the
    //  first two's widths alone, 15, would miss the V-A kerning; their ink, 17 by advance, misses both)
    const std::wstring text = L"AVATAR";
    const auto place = [&](size_t k) { return 10 + m.x(text, k); };
    REQUIRE(place(2) == Catch::Approx(23));
    c.pointerDown(place(2) + 1, 10, 1);
    c.pointerUp(place(2) + 1, 10, 2);
    REQUIRE(c.editing());
    auto frame = c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    REQUIRE(c.editState());
    CHECK(c.editState()->caret == 2);
    const auto texts = opsAs<ooidget::TextOp>(frame);
    REQUIRE(texts.size() == 1);
    REQUIRE(before.size() == 1);
    CHECK(texts[0].text == before[0].text);
    CHECK(texts[0].box.x == before[0].box.x);
    CHECK(texts[0].box.w == before[0].box.w);
    CHECK(texts[0].size == before[0].size);
    auto marks = opsAs<ooidget::RunsOp>(frame);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].glyphs.empty());
    REQUIRE(marks[0].fills.size() == 1);
    const auto caret = marks[0].fills[0].r;
    CHECK(caret.x + caret.w / 2 == Catch::Approx(place(2)));
    CHECK(caret.y == Catch::Approx(2));   // (the 16-high line centred in the 20-high box)
    CHECK(caret.h == Catch::Approx(16));
    CHECK(marks[0].fills[0].rgb == 0x123456u);   // (the text's colour: no caret colour given)
    // a selection, to the end: from the caret's place to the line's end, in the selection colour
    c.key(0x23, true, false, false, 4);   // (Shift+End)
    marks = opsAs<ooidget::RunsOp>(c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 4));
    REQUIRE(marks.size() == 1);
    REQUIRE(marks[0].fills.size() == 1);
    CHECK(marks[0].fills[0].r.x == Catch::Approx(place(2)));
    CHECK(marks[0].fills[0].r.x + marks[0].fills[0].r.w == Catch::Approx(place(6)));
    CHECK(marks[0].fills[0].rgb == 0x3d7bd9u);
    // typed over: the text op shows the edit's text, the caret after it
    c.character(L'X', 5);
    frame = c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 5);
    CHECK(opsAs<ooidget::TextOp>(frame).at(0).text == L"AVX");
    marks = opsAs<ooidget::RunsOp>(frame);
    REQUIRE(marks.size() == 1);
    REQUIRE(marks[0].fills.size() == 1);
    CHECK(marks[0].fills[0].r.x + marks[0].fills[0].r.w / 2 == Catch::Approx(10 + m.width(L"AVX")));
}

// Its line placed as the renderer aligns it: centred at its whole width, or ending at the box's right
TEST_CASE("core: an edited text-layer input's caret follows its alignment", "[core][caret]")
{
    Kerned m;
    const float width = m.width(L"AVATAR");   // (44: 49 by advances, less the four kerned pairs)
    REQUIRE(width == Catch::Approx(44));
    for (const auto& [align, start] : { std::pair{ std::string("center"), 10 + (200 - width) / 2 }, std::pair{ std::string("right"), 210 - width } }) {
        Core c;
        useKerned(c, m);
        const json def = textInputDef(R"(,"align":")" + align + "\"");
        c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
        c.pointerDown(start - 3, 10, 1);   // (before the text: its first place)
        c.pointerUp(start - 3, 10, 2);
        REQUIRE(c.editing());
        const auto marks = opsAs<ooidget::RunsOp>(c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3));
        REQUIRE(marks.size() == 1);
        REQUIRE(marks[0].fills.size() == 1);
        CHECK(marks[0].fills[0].r.x + marks[0].fills[0].r.w / 2 == Catch::Approx(start));
    }
}

// A wrapped one ("wrap": true), its text over its line or within it, any alignment: edited, still the renderer's wrapped
// text, and no marks, nothing measured - a renderer lays it out as a paragraph, its lines and their alignment its own -,
// its caret nowhere for an input method, a caret it had before it grew past its line forgotten
TEST_CASE("core: an edited wrapped text-layer input keeps wrapping, with no marks", "[core][caret]")
{
    for (const std::string align : { "left", "center", "right" })
        for (const bool over : { false, true }) {
            Kerned m;
            Core c;
            useKerned(c, m);
            json def = textInputDef(R"(,"wrap":true,"align":")" + align + "\"");
            if (over) def["state"]["t"] = "AVATAR AVATAR AVATAR AVATAR AVATAR";
            c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
            c.pointerDown(20, 10, 1);
            c.pointerUp(20, 10, 2);
            REQUIRE(c.editing());
            m.stopsCalls = 0;
            const auto frame = c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
            const auto texts = opsAs<ooidget::TextOp>(frame);
            REQUIRE(texts.size() == 1);
            CHECK(texts[0].wrap);
            CHECK(opsAs<ooidget::RunsOp>(frame).empty());
            CHECK(m.stopsCalls == 0);
            CHECK_FALSE(c.caretRect());
        }
    // one that had a caret on one line, wrap turned on: its caret forgotten, not left where it was
    Kerned m;
    Core c;
    useKerned(c, m);
    json def = textInputDef("");
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
    c.pointerDown(20, 10, 1);
    c.pointerUp(20, 10, 2);
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    REQUIRE(c.caretRect());
    def["layers"][0]["wrap"] = true;
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 4);
    CHECK_FALSE(c.caretRect());
}

// A long value costs one layout a frame, not one a character: the port's stops asked once, and without a port of its own
// the default's advances asked once a character (O(n), not n squared)
TEST_CASE("core: an edited text-layer input's marks cost one layout a frame", "[core][caret]")
{
    std::string value;
    for (int k = 0; k < 1000; ++k) value += "AVATA";   // (5,000 characters)
    Kerned m;
    Core c;
    useKerned(c, m);
    json def = textInputDef(R"(,"clip":true)");
    def["state"]["t"] = value;
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
    c.pointerDown(20, 10, 1);
    c.pointerUp(20, 10, 2);
    REQUIRE(c.editing());
    m.stopsCalls = 0;
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    CHECK(m.stopsCalls == 1);
    // the default stops: one advance a character
    struct Counted final : ooidget::TextMeasure {
        int inks = 0;
        void style(const json*) override {}
        void family(const std::string&) override {}
        Line line(float, bool) override { return { 12, 16, 9, 4 }; }
        Ink ink(std::wstring_view, float, bool) override
        {
            ++inks;
            return { 1, 5, 7 };
        }
    } counted;
    Core d;
    d.measure = &counted;
    d.fillArea = true;
    d.retain = false;
    d.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
    d.pointerDown(20, 10, 1);
    d.pointerUp(20, 10, 2);
    REQUIRE(d.editing());
    counted.inks = 0;
    d.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    CHECK(counted.inks <= 5000 + 16);
    CHECK(counted.inks >= 5000);
}

// The default stops measure a surrogate pair as its one character - 20 here, its halves alone 5 each - its advance on its
// second unit: the offset between the halves stands where the pair starts, the stops after it are the whole prefix's, and
// a click inside the emoji puts the caret at one of its ends
TEST_CASE("core: the default stops measure a surrogate pair whole", "[core][caret]")
{
    struct Emoji final : ooidget::TextMeasure {
        void style(const json*) override {}
        void family(const std::string&) override {}
        Line line(float, bool) override { return { 12, 16, 9, 4 }; }
        Ink ink(std::wstring_view g, float, bool) override
        {
            const float a = g.size() == 2 ? 20.f : g[0] >= 0xD800 && g[0] <= 0xDFFF ? 5.f : 6.f;
            return { 0, a, a };
        }
    } emoji;
    const std::wstring text{ L'a', L'b', wchar_t(0xD83D), wchar_t(0xDE42), L'c', L'd' };   // (as the core's text has it: UTF-16 units)
    REQUIRE(text.size() == 6);   // (a, b, the pair's two units, c, d)
    const std::vector<float> at = emoji.stops(text, 13, false);
    REQUIRE(at.size() == 7);
    CHECK(at == std::vector<float>{ 0, 6, 12, 12, 32, 38, 44 });   // (inside the pair: where it starts; after it, a + b + the emoji)
    Core c;
    c.measure = &emoji;
    c.fillArea = true;
    c.retain = false;
    json def = textInputDef("");
    def["state"]["t"] = "ab\xF0\x9F\x99\x82"
                        "cd";
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
    c.pointerDown(10 + 12 + 4, 10, 1);   // (just inside the emoji)
    c.pointerUp(10 + 12 + 4, 10, 2);
    REQUIRE(c.editing());
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    REQUIRE(c.editState());
    CHECK(c.editState()->caret == 2);   // (before it: the UTF-8 offset of "ab")
    c.key(0x27, false, false, false, 4);   // (Right: past the emoji, whole)
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 4);
    CHECK(c.editState()->caret == 6);
    const auto marks = opsAs<ooidget::RunsOp>(c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 4));
    REQUIRE(marks.size() == 1);
    REQUIRE(marks[0].fills.size() == 1);
    CHECK(marks[0].fills[0].r.x + marks[0].fills[0].r.w / 2 == Catch::Approx(10 + 32));
}

// One that commits when its edit ends (not "live") shows what is typed while it is edited, its caret after it
TEST_CASE("core: an edited text-layer input shows its edit's text", "[core][caret]")
{
    Kerned m;
    Core c;
    useKerned(c, m);
    json def = textInputDef("");
    def["layers"][0]["input"].erase("live");
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 0);
    c.pointerDown(200, 10, 1);   // (past the text: its end)
    c.pointerUp(200, 10, 2);
    REQUIRE(c.editing());
    c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 3);
    c.character(L'S', 4);
    const auto frame = c.frame(def, { 0, 0, 220, 20 }, none, 1, 1, 4);
    CHECK(c.state["t"] == "AVATAR");   // (not committed yet)
    CHECK(opsAs<ooidget::TextOp>(frame).at(0).text == L"AVATARS");
    const auto marks = opsAs<ooidget::RunsOp>(frame);
    REQUIRE(marks.size() == 1);
    REQUIRE(marks[0].fills.size() == 1);
    CHECK(marks[0].fills[0].r.x + marks[0].fills[0].r.w / 2 == Catch::Approx(10 + m.width(L"AVATARS")));
}

TEST_CASE("open path strokes retain endpoints, explicit closure and mixed contours", "[core][openpath]")
{
    const auto shapes = [](const std::string& d, bool join = false) {
        Core c;
        c.joinContours = join;
        const json layer = {
            { "shape", "path" }, { "box", { 0, 0, 100, 40 } }, { "d", d }, { "effects", json::array({ { { "type", "stroke" }, { "position", "center" }, { "width", 2 }, { "color", "#00ff00" } } }) }
        };
        auto f = c.frame(json{ { "size", { 100, 40 } }, { "layers", json::array({ layer }) } }, { 0, 0, 100, 40 }, none, 1, 1, 0);
        std::vector<ooidget::ShapeOp> result;
        for (const auto& segment : *f.roots[0].body)
            for (const auto& op : *segment.ops)
                if (const auto* s = std::get_if<ooidget::ShapeOp>(&op.as)) result.push_back(*s);
        return result;
    };
    const auto line = shapes("M10 20 L90 20");
    REQUIRE(line.size() == 1);
    CHECK_FALSE(line[0].closed);
    CHECK(line[0].outline == std::vector<float>{ 10, 20, 90, 20 });
    const auto closed = shapes("M10 20 L90 20 Z \n");
    REQUIRE(closed.size() == 1);
    CHECK(closed[0].closed);
    const auto returnToStart = shapes("M10 10 L40 10 L10 10");
    REQUIRE(returnToStart.size() == 1);
    CHECK_FALSE(returnToStart[0].closed);
    CHECK(returnToStart[0].outline.size() == 6);
    const auto joined = shapes("M10 10 L40 10 M60 30 L90 30", true);
    REQUIRE(joined.size() == 1);
    CHECK_FALSE(joined[0].closed);
    CHECK(joined[0].contours == std::vector<uint32_t>{ 4 });
    const auto mixed = shapes("M0 0 L20 0 L0 20 Z M40 10 L90 10", true);
    REQUIRE(mixed.size() == 2);
    CHECK(mixed[0].closed);
    CHECK_FALSE(mixed[1].closed);
    const auto curve = shapes("M10 10 C20 40 80 40 90 10");
    REQUIRE(curve.size() == 1);
    CHECK_FALSE(curve[0].closed);
    CHECK(curve[0].outline.size() > 6);
    CHECK(ooidget::svgPathD({ 10, 10, 40, 10, 60, 30, 90, 30 }, { 4 }, false) == "M10 10L40 10M60 30L90 30");
    const auto markup = ooidget::svgShapeEffects({ { { "type", "stroke" }, { "color", "#00ff00" }, { "width", 2 }, { "position", "inside" }, { "inset", 8 } } }, line[0].outline, line[0].box, 1,
                                                 "line", "", {}, {}, {}, false);
    CHECK(markup.out.find("M10 20L90 20\"") != std::string::npos);
    CHECK(markup.out.find("Z\"") == std::string::npos);
    CHECK(markup.out.find("stroke-width=\"2\"") != std::string::npos);
    const auto snap = ooidget::svgShapeEffects({ { { "type", "stroke" }, { "color", "#00ff00" }, { "width", 1 } } }, { 10, 20, 90, 20 }, { 0, 0, 100, 40 }, 1, "snap", "", {}, {},
                                               ooidget::SvgDevice{ 1, 0, 0, true }, false);
    CHECK(snap.out.find("Z\"") == std::string::npos);
    CHECK(snap.out.find("stroke=\"#00ff00\"") != std::string::npos);
}

TEST_CASE("state-bound effect widths keep their resolved picture reach", "[core][openpath]")
{
    Core c;
    const json def = {
        { "size", { 100, 40 } },
        { "state", { { "width", 32 } } },
        { "layers", json::array({ { { "shape", "path" }, { "d", "M0 20 L100 20" }, { "effects", json::array({ { { "type", "stroke" }, { "color", "#ffffff" }, { "width", "$width" } } }) } } }) }
    };
    auto frame = c.frame(def, { 0, 0, 100, 40 }, none, 1, 1, 0);
    REQUIRE(frame.roots.size() == 1);
    CHECK(frame.roots[0].margin >= 36);
    CHECK(c.error.empty());
    frame = c.frame(def, { 0, 0, 100, 40 }, none, 1, 1, 0);
    CHECK(frame.roots[0].margin >= 36);
    c.state["width"] = 2;
    frame = c.frame(def, { 0, 0, 100, 40 }, none, 1, 1, 0);
    CHECK(frame.roots[0].margin == 8);
    CHECK(c.error.empty());
}

TEST_CASE("named root shortcuts toggle current state once per physical press", "[core][input][shortcut]")
{
    Core c;
    const json def = json::parse(R"J({"size":[100,40],"state":{"expanded":false,"calls":0,"key":"","alt":false},
      "keys":{"alt+f":"toggle","ctrl+s":{"$cmd":"save"},"alt+x":"missing"},
      "interaction":"({toggle(s,k,ui){return {expanded:!s.expanded,calls:s.calls+1,key:k.key,alt:k.alt}}})"})J");
    c.frame(def, { 0, 0, 100, 40 }, none, 1, 1, 0);
    CHECK(c.hasShortcut(ooidget::KeyEvent{ 'F', {}, {}, false, false, true, false }));
    CHECK_FALSE(c.focusState().set);
    CHECK(c.key('F', false, false, true, 1));
    CHECK(c.state["expanded"] == true);
    CHECK(c.state["calls"] == 1);
    CHECK(c.state["key"] == "f");
    CHECK(c.state["alt"] == true);
    CHECK(c.key('F', false, false, true, 2));
    CHECK(c.state["calls"] == 1);
    CHECK(c.keyUp(ooidget::KeyEvent{ 'F' }, 3));
    CHECK(c.key('F', false, false, true, 4));
    CHECK(c.state["expanded"] == false);
    CHECK(c.state["calls"] == 2);
    c.focusOut();
    CHECK(c.key('F', false, false, true, 5));
    CHECK(c.state["calls"] == 3);
    c.keyUp(ooidget::KeyEvent{ 'F' }, 6);
    CHECK_FALSE(c.key('X', false, false, true, 7));
    CHECK(c.error.empty());
    CHECK(c.key('S', false, true, false, 8));
    const auto commands = c.takeCommands();
    REQUIRE(commands.size() == 1);
    CHECK(commands[0]["method"] == "save");
}

TEST_CASE("named root shortcuts do not interrupt modal or text input", "[core][input][shortcut]")
{
    Core c;
    const json popup = { { "size", { 40, 20 } }, { "layers", json::array({ { { "shape", "rect" } } }) } };
    const json def = json::parse(R"J({"size":[100,40],"state":{"expanded":false,"open":true},"keys":{"alt+f":"toggle"},
      "interaction":"({toggle(s){return {expanded:!s.expanded}}})",
      "children":[{"use":"popup","when":"s.open","overlay":true,"modal":true,"frame":{"l":0,"t":0,"w":40,"h":20}}]})J");
    c.frame(def, { 0, 0, 100, 40 }, [&](const std::string&) -> const json* { return &popup; }, 1, 1, 0);
    REQUIRE(c.modalOpen());
    CHECK_FALSE(c.key('F', false, false, true, 1));
    CHECK(c.state["expanded"] == false);
    Core text;
    const json field = json::parse(R"J({"size":[100,40],"state":{"expanded":false,"text":"abc"},"keys":{"alt+f":"toggle"},
      "interaction":"({toggle(s){return {expanded:!s.expanded}}})",
      "layers":[{"text":"s.text","input":{"text":true,"value":"s.text","commit":"({text:v})"},"frame":{"l":0,"t":0,"r":0,"b":0}}]})J");
    text.frame(field, { 0, 0, 100, 40 }, none, 1, 1, 0);
    text.pointerDown(10, 10, 1);
    text.pointerUp(10, 10, 2);
    REQUIRE(text.editing());
    text.key('F', false, false, true, 3);
    CHECK(text.state["expanded"] == false);
}

TEST_CASE("key releases return to the original handler and focus loss releases held keys", "[core][input]")
{
    Core c;
    c.fillArea = true;
    const json def = json::parse(R"J({"size":[80,40],"focusable":true,"state":{"pressed":0,"released":0,"code":""},
      "interaction":"({key(s,k){if(k.key==='a'||k.key==='b')return {pressed:s.pressed+1}},keyUp(s,k){return {released:s.released+1,code:k.code}}})",
      "children":[{"use":"child","frame":{"l":40,"t":0,"w":40,"h":40}}]})J");
    const json child = json::parse(R"J({"size":[40,40],"focusable":true,"interaction":"({key(){return {$cmd: 'wrong-press'}},keyUp(){return {$cmd: 'wrong-release'}}})"})J");
    c.frame(def, { 0, 0, 80, 40 }, [&](const std::string& name) -> const json* { return name == "child" ? &child : nullptr; }, 1, 1, 0);
    REQUIRE(c.focusIn(false));
    REQUIRE(c.key('A', false, false, false, 1));
    REQUIRE(c.key('A', false, false, false, 2));   // repeated down still has one release recipient
    REQUIRE(c.key(9, false, false, false, 3));   // move to another focusable instance
    REQUIRE(c.key('A', false, false, false, 3.5));
    CHECK(c.state["pressed"] == 3);
    REQUIRE(c.keyUp(ooidget::KeyEvent{ 'A' }, 4));
    CHECK(c.state["released"] == 1);
    CHECK(c.state["code"] == "KeyA");
    CHECK(c.takeCommands().empty());
    CHECK_FALSE(c.keyUp(ooidget::KeyEvent{ 'A' }, 5));
    c.focusOut();
    REQUIRE(c.focusIn(false));
    REQUIRE(c.key('B', false, false, false, 6));
    c.focusOut();
    CHECK(c.state["released"] == 2);
    CHECK(c.state["code"] == "KeyB");
    CHECK_FALSE(c.keyUp(ooidget::KeyEvent{ 'B' }, 7));
}

TEST_CASE("held keys release before reset, replacement or tree disposal", "[core][input]")
{
    const json def =
        json::parse(R"J({"size":[40,40],"focusable":true,"state":{"held":false},"interaction":"({key(s,k){if(k.code==='KeyA')return {held:true}},keyUp(){return {held:false,$cmd:'released'}}})"})J");
    const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };
    for (const std::string action : { "reset", "forget", "switch", "drop", "definition", "tokens" }) {
        INFO(action);
        Core c;
        c.fillArea = true;
        c.frame(def, { 0, 0, 40, 40 }, none, 1, 1, 0);
        REQUIRE(c.focusIn(false));
        REQUIRE(c.key('A', false, false, false, 1));
        CHECK(c.state["held"] == true);
        if (action == "reset") c.reset();
        else if (action == "forget") c.forget();
        else if (action == "switch") c.treeFor("other");
        else if (action == "drop") c.treeDrop("");
        else {
            auto replacement = def;
            if (action == "definition") replacement["size"][0] = 50;
            else c.tokens = { { "theme", 1 } };
            c.frame(replacement, { 0, 0, 40, 40 }, none, 1, 1, 2);
        }
        const auto commands = c.takeCommands();
        REQUIRE(commands.size() == 1);
        CHECK(commands[0]["method"] == "released");
        CHECK_FALSE(c.keyUp(ooidget::KeyEvent{ 'A' }, 3));
        CHECK(c.takeCommands().empty());
    }
}

TEST_CASE("adopting a replacement bundle releases the old document before disposal", "[core][input]")
{
    ooidget::Embed c;
    c.fillArea = true;
    c.adopt(
        std::make_shared<ooidget::Bundle>(json::parse(
            R"J({"components":{"key":{"widget":{"size":[40,40],"focusable":true,"state":{"held":false},"interaction":"({key(){return {held:true}},keyUp(){return {held:false,$cmd:'old-note-up',$args:{note:60}}}})"}}}})J")),
        "key");
    c.frame(*c.widget("key"), { 0, 0, 40, 40 }, c.resolver(), 1, 1, 0);
    REQUIRE(c.focusIn(false));
    REQUIRE(c.key('A', false, false, false, 1));
    c.adopt(std::make_shared<ooidget::Bundle>(json::parse(R"J({"components":{"next":{"widget":{"size":[40,40]}}}})J")), "next");
    const auto commands = c.takeCommands();
    REQUIRE(commands.size() == 1);
    CHECK(commands[0]["method"] == "old-note-up");
    CHECK(commands[0]["params"]["note"] == 60);
    CHECK_FALSE(c.keyUp(ooidget::KeyEvent{ 'A' }, 2));
}

TEST_CASE("pointer interruption releases without movement or click activation", "[core][input]")
{
    const json def = json::parse(
        R"J({"size":[40,40],"state":{"held":false},"interaction":"({press(){return {held:true,$cmd:'down'}},cancel(){return {held:false,$cmd:'cancelled'}},release(){return {held:false,$cmd:'released'}},click(){return {$cmd:'clicked'}}})"})J");
    const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };
    for (const std::string action : { "cancel", "focus", "reset", "forget", "definition", "outside" }) {
        INFO(action);
        Core c;
        c.fillArea = true;
        c.frame(def, { 0, 0, 40, 40 }, none, 1, 1, 0);
        REQUIRE(c.pointerDown(20, 20, 1));
        CHECK(c.state["held"] == true);
        REQUIRE(c.takeCommands().size() == 1);
        if (action == "cancel") REQUIRE(c.pointerCancel(2));
        else if (action == "focus") c.focusOut();
        else if (action == "reset") c.reset();
        else if (action == "forget") c.forget();
        else if (action == "outside") REQUIRE(c.pointerUp(100, 100, 2));
        else {
            auto replacement = def;
            replacement["size"][0] = 50;
            c.frame(replacement, { 0, 0, 40, 40 }, none, 1, 1, 2);
        }
        const auto commands = c.takeCommands();
        REQUIRE(commands.size() == 1);
        CHECK(commands[0]["method"] == (action == "outside" ? "released" : "cancelled"));
        CHECK(c.state["held"] == false);
        CHECK_FALSE(c.pointerUp(20, 20, 3));
        CHECK(c.takeCommands().empty());
    }
}

TEST_CASE("pointer cancellation falls back to release with an outside pointer", "[core][input]")
{
    Core c;
    c.fillArea = true;
    const json def = json::parse(
        R"J({"size":[40,40],"state":{"held":false},"interaction":"({press(){return {held:true}},release(s,ui){return {held:false,$cmd:'released',$args:{inside:ui.px>=0&&ui.py>=0&&ui.px<ui.w&&ui.py<ui.h}}},click(){return {$cmd:'clicked'}}})"})J");
    c.frame(def, { 0, 0, 40, 40 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
    REQUIRE(c.pointerDown(20, 20, 1));
    REQUIRE(c.pointerCancel(2));
    const auto commands = c.takeCommands();
    REQUIRE(commands.size() == 1);
    CHECK(commands[0]["method"] == "released");
    CHECK(commands[0]["params"]["inside"] == false);
    CHECK(c.state["held"] == false);
}

TEST_CASE("a stationary pointer click releases its held state exactly once", "[core][input]")
{
    Core c;
    c.fillArea = true;
    const auto def = json::parse(
        R"J({"size":[40,40],"state":{"held":false,"releases":0,"clicks":0},"interaction":"({press(){return {held:true}},click(s){return {clicks:s.clicks+1}},release(s){return {held:false,releases:s.releases+1}}})"})J");
    c.frame(def, { 0, 0, 40, 40 }, [](const std::string&) -> const json* { return nullptr; }, 1, 1, 0);
    REQUIRE(c.pointerDown(20, 20, 1));
    CHECK(c.state["held"] == true);
    REQUIRE(c.pointerUp(20, 20, 2));
    CHECK(c.state["held"] == false);
    CHECK(c.state["releases"] == 1);
    CHECK(c.state["clicks"] == 1);
    CHECK_FALSE(c.pointerUp(20, 20, 3));
    CHECK(c.state["releases"] == 1);
}

TEST_CASE("focusable click controls activate with Enter and Space unless a key handler owns input", "[core][input][commands]")
{
    auto def = json::parse(R"J({"size":[46,48],"state":{"clicked":0},"focusable":true,"role":"button",
      "interaction":"({click(s){return {clicked:s.clicked+1,$cmd:'activated'}}})"})J");
    Core c;
    c.fillArea = true;
    c.stepHeadless(def, { 0, 0, 46, 48 }, none, 1, 1, 0);
    REQUIRE(c.key(9, false, false, false, 1));
    REQUIRE(c.key(13, false, false, false, 2));
    CHECK(c.state["clicked"] == 1);
    REQUIRE(c.key(32, false, false, false, 3));
    CHECK(c.state["clicked"] == 2);
    auto commands = c.takeCommands();
    REQUIRE(commands.size() == 2);
    CHECK(commands[0]["method"] == "activated");
    CHECK(commands[1]["method"] == "activated");
    CHECK_FALSE(c.key(13, false, true, false, 4));
    CHECK(c.state["clicked"] == 2);
    def["interaction"] = "({click(s){return {clicked:s.clicked+1}},key(){return {}}})";
    Core explicitKey;
    explicitKey.fillArea = true;
    explicitKey.stepHeadless(def, { 0, 0, 46, 48 }, none, 1, 1, 0);
    REQUIRE(explicitKey.key(9, false, false, false, 1));
    REQUIRE(explicitKey.key(13, false, false, false, 2));
    CHECK(explicitKey.state["clicked"] == 0);
}

TEST_CASE("wheel: Shift turns it across, over a part that takes it across before it takes it up and down", "[core][input][scroll][script]")
{
    // (a page that scrolls; in it a wide part with only a wheel across, in that a knob with only a wheel, and a part
    // with both)
    const json page = json::parse(R"J({"size":[100,100],"state":{"y":0,"across":0,"knob":0,"both":"","wide":true},"clip":true,
      "scroll":{"y":"s.y"},"wheelScroll":{"y":"y"},
      "children":[{"use":"table","frame":{"l":0,"t":0,"w":100,"h":40},"bind":{"across":"across","knob":"knob","wide":"wide"}},
                  {"use":"both","frame":{"l":0,"t":40,"w":100,"h":20},"bind":{"both":"both"}},
                  {"use":"cell","frame":{"l":0,"t":280,"w":100,"h":20}}]})J");
    const json table = json::parse(R"J({"size":[100,40],"state":{"across":0,"knob":0,"wide":true},
      "interaction":"({wheelAcross(s,n){if(s.wide)return {across:s.across+n}}})",
      "children":[{"use":"knob","frame":{"l":80,"t":0,"w":20,"h":20},"bind":{"knob":"knob"}}]})J");
    const json knob = json::parse(R"J({"size":[20,20],"state":{"knob":0},
      "interaction":"({wheel(s,n,ui){return {knob:s.knob+n*(ui.shift?0.25:1)}}})"})J");
    const json both = json::parse(R"J({"size":[100,20],"state":{"both":""},
      "interaction":"({wheel(){return {both:'down'}},wheelAcross(s,n){return {both:'across '+n}}})"})J");
    const Core::Resolve resolve = [&](const std::string& name) -> const json* { return name == "table" ? &table : name == "knob" ? &knob : name == "both" ? &both : name == "cell" ? &cell : nullptr; };
    Core c;
    c.fillArea = true;
    const auto frame = [&] { c.stepHeadless(page, { 0, 0, 100, 100 }, resolve, 1, 1, 0); };
    const auto wheel = [&](float x, float y, float notches) {
        const bool used = c.wheel(x, y, notches, 1);
        frame();
        return used;
    };
    frame();
    c.setModifiers(true, false);
    CHECK(wheel(10, 10, -1));   // (down: to the right)
    CHECK(c.state["across"] == 1);
    CHECK(wheel(10, 10, 1));
    CHECK(c.state["across"] == 0);
    CHECK(c.state["y"] == 0);
    CHECK(wheel(90, 10, -1));   // (the knob in it keeps Shift: its fine step)
    CHECK(c.state["knob"] == -0.25);
    CHECK(c.state["across"] == 0);
    CHECK(wheel(10, 50, -1));
    CHECK(c.state["both"] == "across 1");
    c.setModifiers(true, true);   // (Ctrl or Alt with it: the part's to read)
    CHECK(wheel(10, 50, -1));
    CHECK(c.state["both"] == "down");
    c.state["both"] = "";
    c.setModifiers(true, false, true);
    frame();
    CHECK(wheel(10, 50, -1));
    CHECK(c.state["both"] == "down");
    c.state["both"] = "";
    c.setModifiers(false, false);
    frame();
    CHECK(wheel(10, 50, -1));
    CHECK(c.state["both"] == "down");
    CHECK(c.state["y"] == 0);
    CHECK(wheel(10, 10, -1));   // (no Shift over the wide part: the page scrolls, as before)
    CHECK(c.state["across"] == 0);
    CHECK(c.state["y"] == 48);
    c.state["y"] = 0;
    c.state["wide"] = false;
    c.setModifiers(true, false);
    frame();
    CHECK(wheel(10, 10, -1));   // (nothing to go across: declined, and the wheel is what it was)
    CHECK(c.state["across"] == 0);
    CHECK(c.state["y"] == 48);
}

TEST_CASE("wheel: an exhausted nested viewport hands scrolling to its ancestor", "[core][input][scroll]")
{
    const json inner = json::parse(R"J({"size":[100,50],"state":{"scrollY":0,"rows":[]},"clip":true,
      "scroll":{"y":"s.scrollY"},"wheelScroll":{"y":"scrollY"},"layout":{"dir":"column"},
      "children":[{"use":"cell","each":"rows","basis":20}]})J");
    const json outer = json::parse(R"J({"size":[100,100],"state":{"outerY":0,"innerY":0,"rows":[1,2,3,4,5,6]},
      "clip":true,"scroll":{"y":"s.outerY"},"wheelScroll":{"y":"outerY"},
      "children":[{"use":"inner","frame":{"l":0,"t":0,"w":100,"h":50},"bind":{"scrollY":"innerY","rows":"rows"}},
                  {"use":"cell","frame":{"l":0,"t":180,"w":100,"h":20}}]})J");
    const Core::Resolve resolve = [&](const std::string& name) -> const json* { return name == "inner" ? &inner : name == "cell" ? &cell : nullptr; };
    Core c;
    c.fillArea = true;
    const auto frame = [&] { c.stepHeadless(outer, { 0, 0, 100, 100 }, resolve, 1, 1, 0); };
    frame();
    CHECK(c.wheel(10, 10, -1, 1));
    frame();
    CHECK(c.state["innerY"] == 48);
    CHECK(c.state["outerY"] == 0);
    CHECK(c.wheel(10, 10, -1, 2));
    frame();
    CHECK(c.state["innerY"] == 70);
    CHECK(c.state["outerY"] == 0);
    CHECK(c.wheel(10, 10, -1, 3));
    frame();
    CHECK(c.state["innerY"] == 70);
    CHECK(c.state["outerY"] == 48);
    c.state["outerY"] = 0;
    c.state["innerY"] = 0;
    c.state["rows"] = json::array({ 1 });
    frame();
    CHECK(c.wheel(10, 10, -1, 4));
    frame();
    CHECK(c.state["innerY"] == 0);
    CHECK(c.state["outerY"] == 48);
    c.state["outerY"] = 0;
    frame();
    CHECK_FALSE(c.wheel(10, 10, 1, 5));
    CHECK(c.state["outerY"] == 0);
}

TEST_CASE("project libraries retain source ownership and reject resource conflicts", "[core][project-sources]")
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("ooidget-project-sources-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    struct Cleanup {
        fs::path root;
        ~Cleanup()
        {
            std::error_code e;
            if (root.filename().string().starts_with("ooidget-project-sources-") && fs::equivalent(root.parent_path(), fs::temp_directory_path(), e)) fs::remove_all(root, e);
        }
    } cleanup{ root };
    const auto write = [&](const fs::path& file, const std::string& value) {
        fs::create_directories((root / file).parent_path());
        std::ofstream(root / file, std::ios::binary) << value;
    };
    write("app/components/root.json", R"({"widget":{"children":[{"use":"knob"}]}})");
    write("app/project.json", R"({"componentLibraries":[{"path":"../shared","components":["knob"]}]})");
    write("shared/project.json", "{}");
    write("shared/components/knob.json", R"({"widget":{"size":[40,40]}})");
    write("shared/resources/icons/knob.svg", "shared icon");
    write("app/resources/readme.txt", "local notice");
    const auto sources = ooidget::project::projectComponentSources(root / "app");
    REQUIRE(sources.size() == 2);
    CHECK(sources[1].name == "knob");
    CHECK(sources[1].imported);
    CHECK(fs::equivalent(sources[1].file, root / "shared/components/knob.json"));
    auto assets = ooidget::project::projectResourceSources(root / "app", sources);
    REQUIRE(assets.size() == 2);
    CHECK(fs::equivalent(assets.at("icons/knob.svg"), root / "shared/resources/icons/knob.svg"));
    write("app/resources/icons/knob.svg", "shared icon");
    CHECK(ooidget::project::projectResourceSources(root / "app", sources).size() == 2);
    write("app/resources/icons/knob.svg", "different icon");
    CHECK_THROWS_WITH(ooidget::project::projectResourceSources(root / "app", sources), "Conflicting project resource: icons/knob.svg");
    write("shared/project.json", R"({"componentLibraries":[{"path":"../app","components":["root"]}]})");
    CHECK_THROWS(ooidget::project::projectComponentSources(root / "app"));
    write("shared/project.json", "{}");
    write("app/components/knob.json", "{}");
    CHECK_THROWS_WITH(ooidget::project::projectComponentSources(root / "app"), "Component defined twice: knob");
}

TEST_CASE("literal root resolution preserves fallback fields and synchronized pointer writes", "[core][bindings][literal-root-copy]")
{
    const json control = {
        { "size", { 40, 40 } },
        { "state",
          { { "tag", "literal-audit" }, { "value", .1 }, { "nullValue", 7 }, { "absent", 8 }, { "prohibited", 9 }, { "empty", 10 }, { "local", 0 }, { "payload", std::vector<double>(4096, .25) } } },
        { "interaction", "({press(s){return {value:s.value+.1,local:s.local+1}}})" }
    };
    const json refs = { { "value", "gain" }, { "nullValue", "nullable" }, { "absent", "missing" }, { "prohibited", "#children" }, { "empty", "" } };
    json root = { { "size", { 120, 50 } },
                  { "state", { { "ordinary", 99 } } },
                  { "children", json::array({ { { "use", "control" }, { "props", { { "local", 2 } } }, { "bind", { { "value", "ordinary" } } }, { "bindRoot", refs }, { "frame", { 0, 0, 40, 40 } } },
                                              { { "use", "control" }, { "bindRoot", refs }, { "frame", { 50, 0, 40, 40 } } } }) } };
    Core core;
    core.state["gain"] = .2;
    core.state["nullable"] = nullptr;
    core.fillArea = true;
    const auto resolve = [&](const std::string&) -> const json* { return &control; };
    const auto frame = [&] { core.frame(root, { 0, 0, 120, 50 }, resolve, 1, 1, 0); };
    const auto views = [&] { return core.findAll("tag"); };
    frame();
    REQUIRE(views().size() == 2);
    for (const auto& view : views()) {
        CHECK(view.first["value"] == .2);
        CHECK(view.first["nullValue"].is_null());
        CHECK(view.first["absent"] == 8);
        CHECK(view.first["prohibited"] == 9);
        CHECK(view.first["empty"] == 10);
        CHECK(view.first["payload"].size() == 4096);
    }
    core.pointerDown(10, 10, 1);
    core.pointerUp(10, 10, 2);
    frame();
    CHECK(core.state["gain"].get<double>() == Catch::Approx(.3));
    for (const auto& view : views()) CHECK(view.first["value"].get<double>() == Catch::Approx(.3));
    core.state.erase("nullable");
    core.state["replacement"] = true;
    core.state["gain"] = .7;
    frame();
    for (const auto& view : views()) {
        CHECK(view.first["nullValue"] == 7);
        CHECK(view.first["value"] == .7);
    }
    core.state["nullable"] = nullptr;
    frame();
    for (const auto& view : views()) CHECK(view.first["nullValue"].is_null());
    CHECK(control["state"]["value"] == .1);
    CHECK(control["state"]["payload"][0] == .25);
}

TEST_CASE("literal root copy shortcut preserves inherited and mixed pre-reference addresses", "[core][bindings][literal-root-copy]")
{
    const json control = { { "size", { 40, 40 } }, { "state", { { "value", .1 }, { "parameter", "gain" } } }, { "interaction", "({press(s){return {value:s.value+.1}}})" } };
    for (const bool mixed : { false, true }) {
        json entry = { { "use", "control" }, { "props", { { "parameter", "gain" } } }, { "frame", { 0, 0, 40, 40 } } };
        if (mixed) entry["bindRoot"] = { { "parameter", "other" }, { "value", { { "keyExpr", "s.parameter" } } } };
        else {
            entry["bind"] = "*";
            entry["bindRoot"] = { { "value", "gain" } };
        }
        json root = { { "size", { 50, 50 } }, { "state", { { "value", 5 }, { "gain", .2 }, { "other", "missing" }, { "marker", 1 } } }, { "children", json::array({ entry }) } };
        Core core;
        core.fillArea = true;
        const auto resolve = [&](const std::string&) -> const json* { return &control; };
        const auto frame = [&] { core.frame(root, { 0, 0, 50, 50 }, resolve, 1, 1, 0); };
        frame();
        const auto value = core.findAll("value");
        REQUIRE(value.size() == 2);
        CHECK(value[1].first["value"] == .2);
        if (mixed) CHECK(value[1].first["parameter"] == "missing");
        core.pointerDown(10, 10, 1);
        core.pointerUp(10, 10, 2);
        frame();
        CHECK(core.state["gain"].get<double>() == Catch::Approx(.3));
        CHECK(core.state["value"] == 5);
        CHECK(core.state["other"] == "missing");
        core.state["gain"] = .8;
        frame();
        CHECK(core.findAll("value")[1].first["value"] == .8);
    }
}

TEST_CASE("resolver callback root mutations remain visible through inherited root aliases", "[core][bindings][resolver-root-mutation]")
{
    const json control = { { "size", { 40, 40 } }, { "state", { { "value", 0 } } } };
    const json entry = { { "use", "control" }, { "bind", "*" }, { "bindRoot", { { "value", "gain" } } }, { "frame", { 0, 0, 40, 40 } } };
    const json root = { { "size", { 50, 50 } }, { "state", { { "value", 5 }, { "gain", .2 }, { "payload", 1 } } }, { "children", json::array({ entry }) } };
    Core core;
    bool mutate = false;
    int calls = 0;
    const auto resolve = [&](const std::string&) -> const json* {
        ++calls;
        if (mutate) core.state["payload"] = 2;
        return &control;
    };
    core.frame(root, { 0, 0, 100, 100 }, resolve, 1, 1, 0);
    auto first = core.findAll("value");
    REQUIRE(first.size() == 2);
    CHECK(first[1].first["payload"] == 1);
    const int callsAfterFirst = calls;
    mutate = true;
    core.frame(root, { 0, 0, 100, 100 }, resolve, 1.1f, 1, 20);
    auto second = core.findAll("value");
    REQUIRE(second.size() == 2);
    CHECK(second[1].first["payload"] == 2);
    CHECK(core.state["payload"] == 2);
    CHECK(calls > callsAfterFirst);
}

TEST_CASE("the state's version: raised by each write, by key and by prefix, by a replacement and a miss; never another core's", "[core][state]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "label": "a" }, "layers": [ { "text": "s.label", "box": [0, 0, 40, 20] } ] })J");
    Core c;
    c.reportsChanges = true;
    c.verifyChanges = false;
    double now = 0;
    const auto frame = [&] { c.frame(def, area, none, 1, 1, now += 16); };
    frame();
    const uint64_t drawn = c.stateVersion();
    frame();
    CHECK(c.stateVersion() == drawn);   // (a frame with nothing written: the same)
    CHECK(c.setState("osc_a_pos", 0.5));
    const uint64_t a = c.stateVersion();
    CHECK(a > drawn);
    CHECK_FALSE(c.setState("osc_a_pos", 0.5));   // (not written: not raised)
    CHECK(c.stateVersion() == a);
    CHECK(c.setState("osc_b_pos", 0.25));
    const uint64_t b = c.stateVersion();
    CHECK(b > a);
    CHECK(c.stateVersion("osc_a_") == a);
    CHECK(c.stateVersion("osc_a_pos") == a);
    CHECK(c.stateVersion("osc_b_") == b);
    CHECK(c.stateVersion("osc_") == b);
    CHECK(c.stateVersion("") == b);
    CHECK(c.stateVersion("filter_") < a);   // (none written: the state's own, from before)
    CHECK(c.eraseState("osc_a_pos"));
    CHECK(c.stateVersion("osc_a_") > b);
    c.stateChanged("osc_b_pos");   // (changed in place)
    CHECK(c.stateVersion("osc_b_") == c.stateVersion());
    Core other;
    CHECK(other.stateVersion() != c.stateVersion());
    CHECK(other.stateVersion("osc_a_") != c.stateVersion("osc_a_"));
    frame();
    const uint64_t before = c.stateVersion("label");
    c.state["label"] = "b";   // (written unreported: raised when verify mode finds it)
    c.verifyChanges = true;
    frame();
    CHECK(c.missedChanges == std::vector<std::string>{ "label" });
    CHECK(c.stateVersion("label") > before);
    c.stateReplaced();
    CHECK(c.stateVersion("filter_") == c.stateVersion());   // (put anew: every key at least as new)
}

TEST_CASE("a host that reports its writes: only those keys fingerprinted again; a missed one named in verify mode", "[core][state]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "label": "a", "other": 1 }, "layers": [ { "text": "s.label", "box": [0, 0, 40, 20] } ] })J");
    Core c;
    c.reportsChanges = true;
    c.verifyChanges = false;
    double now = 0;
    const auto text = [&] { return ooidget::toJson(c.frame(def, area, none, 1, 1, now += 16)).dump(); };
    CHECK(text().find("\"a\"") != std::string::npos);
    CHECK(c.setState("label", "b"));
    CHECK_FALSE(c.setState("label", "b"));   // (the same: not written, not reported)
    CHECK(c.setState("other", 1.0));   // (a number of another type: written)
    CHECK(text().find("\"b\"") != std::string::npos);
    CHECK(c.eraseState("other"));
    CHECK_FALSE(c.eraseState("other"));
    text();
    c.state["label"] = "c";   // (written unreported: the frame does not see it)
    CHECK(text().find("\"b\"") != std::string::npos);
    c.verifyChanges = true;   // (verify: the whole state walked too, the miss named and taken)
    CHECK(text().find("\"c\"") != std::string::npos);
    CHECK(c.missedChanges == std::vector<std::string>{ "label" });
    c.missedChanges.clear();
    c.stateChanged("label");
    c.state["label"] = "d";   // (changed in place, reported)
    CHECK(text().find("\"d\"") != std::string::npos);
    CHECK(c.missedChanges.empty());
    c.reportsChanges = false;   // (a host that does not report: every write seen)
    c.verifyChanges = false;
    text();
    c.state["label"] = "e";
    CHECK(text().find("\"e\"") != std::string::npos);
}

TEST_CASE("a reporting host's state keeps the definition's defaults: one erased, taken out in place or replaced is put back", "[core][state]")
{
    const json def = json::parse(R"J({ "size": [40, 20], "state": { "label": "a", "other": 1 }, "layers": [ { "text": "s.label", "box": [0, 0, 40, 20] } ] })J");
    Core c;
    c.reportsChanges = true;
    c.verifyChanges = false;
    double now = 0;
    const auto frame = [&] { c.stepHeadless(def, area, none, 1, 1, now += 16); };
    frame();
    frame();   // (the defaults held: the merge skipped)
    CHECK(c.setState("label", "b"));
    frame();
    CHECK(c.state["label"] == "b");
    CHECK(c.eraseState("label"));
    frame();
    CHECK(c.state["label"] == "a");
    c.state.erase("other");   // (taken out in place, reported)
    c.stateChanged("other");
    frame();
    CHECK(c.state["other"] == 1);
    c.state = { { "label", "c" } };   // (put anew)
    c.stateReplaced();
    frame();
    CHECK(c.state["label"] == "c");
    CHECK(c.state["other"] == 1);
    c.verifyChanges = true;   // (an erase not reported: missed, and the default back the frame after)
    c.state.erase("other");
    frame();
    CHECK(c.missedChanges == std::vector<std::string>{ "other" });
    frame();
    CHECK(c.state["other"] == 1);
}

TEST_CASE("a node's children are listed again when its repeated entries' counts or the definitions change", "[core][build]")
{
    const json def = json::parse(R"J({ "size": [100, 100], "layout": { "dir": "column" }, "state": { "rows": [1, 2], "other": 0 },
      "children": [ { "use": "row", "each": "rows", "basis": 20 }, { "use": "row", "basis": 20 } ], "layers": [] })J");
    const json first = json::parse(R"J({ "state": { "tag": 1 }, "layers": [] })J");
    const json second = json::parse(R"J({ "state": { "tag": 2 }, "layers": [] })J");
    const json* row = &first;
    const Core::Resolve resolve = [&](const std::string& n) -> const json* { return n == "row" ? row : nullptr; };
    Core c;
    c.reportsChanges = true;
    c.verifyChanges = false;
    c.definitionVersion = 1;
    double now = 0;
    const auto frame = [&] { c.stepHeadless(def, { 0, 0, 100, 100 }, resolve, 1, 1, now += 16); };
    const auto tags = [&] {
        std::vector<int> found;
        for (const auto& [view, box] : c.findAll("tag")) found.push_back(view["tag"].get<int>());
        return found;
    };
    frame();
    CHECK(tags() == std::vector<int>{ 1, 1, 1 });
    CHECK(c.setState("other", 1));   // (the root built again, its children as listed)
    frame();
    CHECK(tags() == std::vector<int>{ 1, 1, 1 });
    CHECK(c.setState("rows", json::array({ 1, 2, 3 })));   // (a repeated entry longer: listed again)
    frame();
    CHECK(tags() == std::vector<int>{ 1, 1, 1, 1 });
    CHECK(c.setState("rows", json::array({ 4, 5, 6 })));   // (as long: as listed)
    frame();
    CHECK(tags() == std::vector<int>{ 1, 1, 1, 1 });
    row = &second;   // (another definition, under a new version: listed again)
    c.definitionVersion = 2;
    CHECK(c.setState("other", 2));
    frame();
    CHECK(tags() == std::vector<int>{ 2, 2, 2, 2 });
}

TEST_CASE("layer runs: a hidden layer draws nothing, so it is kept whatever it reads - an input's, while not edited", "[core][retain]")
{
    const json def = { { "size", { 100, 40 } },
                       { "state", { { "v", 0 }, { "editing", false } } },
                       { "layers",
                         json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "opacityExpr", "s.v" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#808080" } } }) } },
                                       kBoxLayer[0],
                                       { { "when", "s.editing" }, { "runs", json::array({ { { "text", "String(s.v)" } } }) }, { "box", { 0, 20, 100, 20 } } } }) } };
    Headless t(def, 100, 40);
    // (each segment's first layer, and its picture's hash when it is kept: 0 for one drawn as it is)
    const auto runs = [&](double v) {
        t.core.state["v"] = v;
        const ooidget::Frame f = t.frame();
        std::vector<std::pair<size_t, uint64_t>> out;
        for (const auto& s : *f.roots[0].body) out.emplace_back(s.first, s.keep ? s.hash : 0);
        return out;
    };
    for (int k = 0; k < 3; ++k) runs(.1 * k);
    const auto a = runs(.5), b = runs(.6);
    REQUIRE(a.size() == 2);   // (the moving layer's run; the box and the hidden input together)
    CHECK(a[1].first == 1);
    CHECK(a[1].second == b[1].second);   // (the same picture, though what the hidden layer reads moved)
    CHECK(a[0].second != b[0].second);
    t.core.state["editing"] = true;
    runs(.6);
    const auto c = runs(.7);
    REQUIRE(c.size() == 3);   // (shown: an input is never kept, a run of its own)
    CHECK(c[2].first == 2);
}

namespace {
// every place a draw node holds - its box; its ops', a shape's box, clip, outline and opacity, a text's box, a run's
// glyphs, fills and clip; a group's node -, its kids' after it, in order
void placesOf(const ooidget::DrawNode& n, std::vector<float>& out);
void placesOfOp(const ooidget::DrawOp& op, std::vector<float>& out)
{
    const auto rect = [&](const ooidget::Rect& r) { out.insert(out.end(), { r.x, r.y, r.w, r.h }); };
    rect(op.rect);
    if (const auto* sh = std::get_if<ooidget::ShapeOp>(&op.as)) {
        rect(sh->box);
        if (sh->clipped) rect(sh->clip);
        out.insert(out.end(), sh->outline.begin(), sh->outline.end());
        out.push_back(sh->opacity);
    } else if (const auto* t = std::get_if<ooidget::TextOp>(&op.as)) rect(t->box);
    else if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) {
        for (const auto& g : r->glyphs) rect(g.at);
        for (const auto& f : r->fills) rect(f.r);
        if (r->clip) rect(r->clipBox);
    } else if (const auto* g = std::get_if<ooidget::GroupOp>(&op.as); g && g->node) placesOf(*g->node, out);
}
void placesOf(const ooidget::DrawNode& n, std::vector<float>& out)
{
    out.insert(out.end(), { n.rect.x, n.rect.y, n.rect.w, n.rect.h, n.opacity });
    const auto segments = [&](const ooidget::DrawSegments& segs) {
        for (const auto& s : segs)
            if (s.ops)
                for (const auto& op : *s.ops) placesOfOp(op, out);
    };
    if (n.body) segments(*n.body);
    segments(n.text);
    for (const auto& k : n.kids) placesOf(k, out);
}
std::vector<float> placesOf(const ooidget::Frame& f)
{
    std::vector<float> out;
    for (const auto& r : f.roots) placesOf(r, out);
    return out;
}
// what a frame's nodes say and draw as markup: texts (a text op's, a run's glyphs) and SVG documents, in order
std::string wordsOf(const ooidget::Frame& f)
{
    std::string out;
    std::function<void(const ooidget::DrawNode&)> walk = [&](const ooidget::DrawNode& n) {
        for (const auto* segs : { n.body.get(), &n.text })
            for (const auto& s : segs ? *segs : ooidget::DrawSegments{})
                for (const auto& op : s.ops ? *s.ops : ooidget::DrawOps{}) {
                    if (const auto* t = std::get_if<ooidget::TextOp>(&op.as)) out += std::string(t->text.begin(), t->text.end()) + "|";
                    if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as))
                        for (const auto& g : r->glyphs) out += (char)g.ch;
                    if (const auto* v = std::get_if<ooidget::SvgOp>(&op.as)) out += v->doc + "|";
                }
        for (const auto& k : n.kids) walk(k);
    };
    for (const auto& r : f.roots) walk(r);
    return out;
}
// where two lists of places part ("" the same, to a thousandth): the first index that differs, and each one's there
std::string parting(const std::vector<float>& a, const std::vector<float>& b)
{
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i)
        if (i >= a.size() || i >= b.size() || std::fabs(a[i] - b[i]) > 1e-3f)   // (an outline moved, not made there: the same to a float's last bits)
            return "at " + std::to_string(i) + " of " + std::to_string(a.size()) + "/" + std::to_string(b.size()) + ": " + (i < a.size() ? std::to_string(a[i]) : "-") + " " +
                   (i < b.size() ? std::to_string(b[i]) : "-");
    return {};
}

// A list of rows in a virtual pane that scrolls them (scrollY), each row a component - its layers, a dot in it - drawn
// by a core of its own or by a fresh one at the same scroll, to compare
struct Scrolled {
    json row, list;
    json dot = json::parse(R"J({"size":[10,10],"layers":[{"shape":"ellipse","effects":[{"type":"fill","color":"#aa0000"}]}]})J");
    json tokens = json::object();
    Core::Resolve resolve;
    double now = 0;
    explicit Scrolled(const std::string& rowLayers, const std::string& rowMore = "")
        : row(json::parse(R"J({"size":[100,20],"focusable":true,"layers":)J" + rowLayers + rowMore + R"J(,"children":[{"use":"dot","frame":{"l":2,"t":5,"w":10,"h":10}}]})J")),
          list(json::parse(R"J({"size":[100,60],"state":{"scrollY":0},"clip":true,"virtual":true,
            "scroll":{"y":"s.scrollY"},"layout":{"dir":"column"},"children":[{"use":"row","each":"rows","basis":20}]})J"))
    {
        resolve = [this](const std::string& name) -> const json* { return name == "row" ? &row : name == "dot" ? &dot : nullptr; };
    }
    ooidget::Frame at(Core& c, double y, float scale = 1)
    {
        c.tokens = tokens;
        c.state = { { "scrollY", y }, { "rows", json::array({ 1, 2, 3, 4, 5, 6, 7, 8 }) } };
        return c.frame(list, { 0, 0, 100, 60 }, resolve, 1, scale, now += 16);
    }
    ooidget::Frame fresh(double y, float scale = 1)   // (a core of its own laid out there, settled)
    {
        Core c;
        at(c, y, scale);
        return at(c, y, scale);
    }
};
const std::string kRowLayers = R"J([{"shape":"rect","box":[4,2,92,16],"effects":[{"type":"fill","color":"#336699"}]},{"text":"'Row'","box":[16,2,80,16]}])J";
}

TEST_CASE("scrolled whole pixels, a list's rows are kept as built and moved - drawn where a fresh layout draws them", "[core][scroll]")
{
    Scrolled t(kRowLayers);
    Core c;
    t.at(c, 0);
    t.at(c, 0);
    const size_t built = c.subtreesBuilt;
    const ooidget::Frame moved = t.at(c, 10);   // (whole pixels: the rows in sight kept, moved)
    CHECK(c.subtreesBuilt - built <= 2);   // (the list, and a row come into sight)
    CHECK(c.boxes()["0.1"] == json::array({ 0, 10, 100, 20 }));
    CHECK(c.boxes()["0.1/0"] == json::array({ 2, 15, 10, 10 }));
    CHECK(parting(placesOf(moved), placesOf(t.fresh(10))) == "");
    CHECK(wordsOf(moved) == wordsOf(t.fresh(10)));   // (their live text too - Retained::At)

    const size_t before = c.subtreesBuilt;
    const ooidget::Frame half = t.at(c, 10.5);   // (a fraction of a pixel: built again there)
    CHECK(c.subtreesBuilt - before >= 3);
    CHECK(parting(placesOf(half), placesOf(t.fresh(10.5))) == "");
}

// (each image op's outline of a node and its kids, in drawing order)
static void outlinesOf(const ooidget::DrawNode& n, std::vector<std::vector<float>>& out)
{
    if (n.body)
        for (const auto& s : *n.body)
            for (const auto& op : *s.ops)
                if (const auto* i = std::get_if<ooidget::ImageOp>(&op.as)) out.push_back(i->outline);
    for (const auto& k : n.kids) outlinesOf(k, out);
}

TEST_CASE("scrolled: a moved row's rounded picture is clipped where it is drawn", "[core][scroll][image]")
{
    Scrolled t(R"J([{"image":"a.png","box":[4,2,92,16],"radius":6}])J");
    Core c;
    for (int i = 0; i < 3; ++i) t.at(c, 0);
    const size_t built = c.subtreesBuilt;
    std::vector<std::vector<float>> moved, fresh;
    outlinesOf(t.at(c, 10).roots.at(0), moved);
    CHECK(c.subtreesBuilt - built <= 2);   // (the rows kept as built, and moved)
    outlinesOf(t.fresh(10).roots.at(0), fresh);
    REQUIRE(!fresh.empty());
    REQUIRE(moved.size() == fresh.size());
    for (size_t k = 0; k < moved.size(); ++k) {
        CAPTURE(k);
        REQUIRE(moved[k].size() == fresh[k].size());
        // (a point moved and one made there differ by a float's rounding)
        for (size_t i = 0; i < moved[k].size(); ++i) CHECK(moved[k][i] == Catch::Approx(fresh[k][i]).margin(1e-3));
    }
}

TEST_CASE("scrolled at any scale - 1, 1.25, 1.5, 2 -, back and forth and past the top: drawn where a fresh layout draws them", "[core][scroll]")
{
    Scrolled t(kRowLayers);
    for (const float scale : { 1.f, 1.25f, 1.5f, 2.f }) {
        CAPTURE(scale);
        Core c;
        t.at(c, 0, scale);
        t.at(c, 0, scale);
        const size_t kept = c.subtreesKept;
        for (const double y : { 4.0, 8.0, 0.0, 12.0, 4.0, -4.0, -8.0, 16.0, 6.0, 7.0, 9.5 }) {   // (whole device pixels at every scale but the last three)
            CAPTURE(y);
            const ooidget::Frame f = t.at(c, y, scale);
            CHECK(parting(placesOf(f), placesOf(t.fresh(y, scale))) == "");
        }
        CHECK(c.subtreesKept - kept >= 10);   // (the moves by whole pixels kept the rows)
    }
}

TEST_CASE("scrolled whole pixels, a row's view and picture are kept: its script isn't run again", "[core][scroll]")
{
    Scrolled t(R"J([{"svgExpr":"'<rect width=\"' + ui.w + '\" height=\"' + ui.h + '\" fill=\"#336699\"/>'"}])J");
    Core c;
    c.compiled = false;   // (every view from the script)
    for (int i = 0; i < 3; ++i) t.at(c, 0);
    const size_t views = c.scriptViews;
    t.at(c, 10);   // (moved: the rows in sight the same)
    t.at(c, 20);
    CHECK(c.scriptViews - views <= 2);   // (the list's own, and a row come into sight - not each row again)
}

// What a virtual list's rows out of sight cost: their places, no view of them - those in sight as any list's
TEST_CASE("a virtual list makes views for the rows in sight, and for those whose \"when\" it asks", "[core][scroll]")
{
    struct Views : Core {
        size_t childViews() const { return viewCache_.size(); }
    };
    const json row = json::parse(R"J({"size":[100,20],"state":{"index":0,"selected":-1,"name":""},"role":"option","label":"s.name",
        "aria":{"selected":"s.index === s.selected"},"layers":[{"text":"s.name","box":[0,0,100,20]}]})J");
    const Core::Resolve resolve = [&](const std::string& name) -> const json* { return name == "row" ? &row : nullptr; };
    json list = json::parse(R"J({"size":[100,60],"state":{"scrollY":0,"selected":2},"clip":true,"virtual":true,"role":"listbox",
        "scroll":{"y":"s.scrollY"},"layout":{"dir":"column"},"children":[{"use":"row","each":"rows","basis":20,"bind":{"selected":"selected"},"bindItem":{"name":"name"}}]})J");
    json rows = json::array();
    for (int i = 0; i < 1000; ++i) rows.push_back({ { "name", "r" + std::to_string(i) } });
    Views c;
    c.state = list["state"];
    c.state["rows"] = rows;
    double now = 0;
    const auto frame = [&] { c.frame(list, { 0, 0, 100, 60 }, resolve, 1, 1, now += 16); };
    // (each row shown, by name, and whether it is the selected one)
    const auto shown = [&] {
        std::string out;
        const json tree = c.accessibility();
        for (const auto& k : tree["children"]) out += k["name"].get<std::string>() + (k["aria"]["selected"] == "true" ? "* " : " ");
        return out;
    };
    frame();
    CHECK(c.childViews() <= 4);   // (three whole, one touching the foot)
    CHECK(shown() == "r0 r1 r2* r3 ");
    c.applyPatch({ { "scrollY", 10000 }, { "selected", 501 } });
    frame();
    CHECK(c.childViews() <= 10);
    CHECK(shown() == "r499 r500 r501* r502 r503 ");
    c.applyPatch({ { "scrollY", 19940 } });   // (the rows out of sight placed all the same: the end is where they put it)
    frame();
    CHECK(c.boxes()["0.999"] == json::array({ 0, 40, 100, 20 }));

    // (a "when" is every row's to be asked: a hidden one takes no room)
    list["children"][0]["when"] = "s.name !== 'r500'";
    Views d;
    d.state = c.state;
    d.state["scrollY"] = 10000;
    d.frame(list, { 0, 0, 100, 60 }, resolve, 1, 1, 16);
    CHECK(d.childViews() == 1000);
    CHECK(d.boxes()["0.501"] == json::array({ 0, 0, 100, 20 }));
}

TEST_CASE("scrolled: a row that reads where it is (ui.rootBox) is evaluated again there, as a fresh layout has it", "[core][scroll]")
{
    Scrolled t(R"J([{"text":"'at ' + ui.rootBox.y","box":[16,2,80,16]},{"svgExpr":"'<rect y=\"' + ui.rootBox.y + '\" width=\"4\" height=\"4\"/>'"}])J");
    Core c;
    t.at(c, 0);
    t.at(c, 0);
    const ooidget::Frame moved = t.at(c, 10);
    CHECK(wordsOf(moved).find("at 10|") != std::string::npos);   // (row 1: at 20 - 10)
    CHECK(wordsOf(moved) == wordsOf(t.fresh(10)));
    CHECK(parting(placesOf(moved), placesOf(t.fresh(10))) == "");
}

TEST_CASE("scrolled: a row whose functions are given all of ui is evaluated again only where they read its place", "[core][scroll]")
{
    const auto viewsMoved = [](Core& c, Scrolled& t) {
        for (int i = 0; i < 3; ++i) t.at(c, 0);
        REQUIRE(c.scriptViews > 0);   // (a script's view: nothing of it compiled natively)
        const size_t views = c.scriptViews;
        for (const double y : { 2., 4., 6. }) t.at(c, y);
        return c.scriptViews - views;
    };
    // (ui whole, by another name: nothing in the source says what of it is read, only its reading)
    Scrolled still(R"J([{"text":"((u) => JSON.stringify({ wide: u.w }))(ui)","box":[16,2,80,16]}])J");
    Core c;
    CHECK(viewsMoved(c, still) <= 2);   // (a row come into sight)
    CHECK(wordsOf(still.at(c, 8)) == wordsOf(still.fresh(8)));

    Scrolled placed(R"J([{"text":"((u) => JSON.stringify({ at: u['root' + 'Box'].y }))(ui)","box":[16,2,80,16]}])J");
    Core d;
    CHECK(viewsMoved(d, placed) >= 9);   // (three rows, three moves)
    CHECK(wordsOf(placed.at(d, 10)) == wordsOf(placed.fresh(10)));
    CHECK(wordsOf(placed.at(d, 10)).find("\"at\":10") != std::string::npos);

    // (read by a copy of it all)
    Scrolled spread(R"J([{"text":"((u) => JSON.stringify({ ...u }.rootBox))(ui)","box":[16,2,80,16]}])J");
    Core e;
    CHECK(viewsMoved(e, spread) >= 9);
    CHECK(wordsOf(spread.at(e, 10)) == wordsOf(spread.fresh(10)));
}

TEST_CASE("scrolled: a row with a paragraph and a hidden picture is kept, and drawn where a fresh layout draws it", "[core][scroll]")
{
    Scrolled t(R"J([{"runs":[{"text":"'Row'","size":12}],"box":[16,2,80,16]},{"image":"a.png","when":"false","box":[0,0,9,9]}])J");
    Core c;
    for (int i = 0; i < 3; ++i) t.at(c, 0);
    const size_t planned = c.nodesPlanned;
    const ooidget::Frame moved = t.at(c, 2);
    CHECK(c.nodesPlanned - planned <= 2);   // (the list's own, and a row come into sight)
    CHECK(parting(placesOf(moved), placesOf(t.fresh(2))) == "");
    CHECK(wordsOf(moved) == wordsOf(t.fresh(2)));
}

TEST_CASE("scrolled: a row moved under a still pointer reads the pointer from its own corner", "[core][scroll]")
{
    Scrolled t(R"J([{"text":"((u) => JSON.stringify({ py: u.py }))(ui)","box":[16,2,80,16]}])J");
    Core c;
    t.at(c, 0);
    c.pointerMove(50, 10, t.now);
    t.at(c, 0);
    CHECK(wordsOf(t.at(c, 0)).find("\"py\":10") != std::string::npos);
    CHECK(wordsOf(t.at(c, 2)).find("\"py\":12") != std::string::npos);
}

TEST_CASE("scrolled: a moved row is hit and focused where it is drawn", "[core][scroll]")
{
    Scrolled t(kRowLayers);
    Core c;
    t.at(c, 0);
    t.at(c, 0);
    t.at(c, 10);   // (row 1 now 10..30)
    t.at(c, 10);
    CHECK(c.pointerDown(50, 12, t.now));
    c.pointerUp(50, 12, t.now);
    CHECK(c.focusState().set);
    CHECK(c.focusState().focus == "0.1");
    CHECK(c.pointerDown(50, 5, t.now));   // (row 0's last ten pixels)
    c.pointerUp(50, 5, t.now);
    CHECK(c.focusState().focus == "0.0");
}

TEST_CASE("scrolled: tokens changed after a move drawn as a fresh layout draws them", "[core][scroll]")
{
    Scrolled t(R"J([{"svgExpr":"'<rect fill=\"{color.ink}\" width=\"4\" height=\"4\"/>'"}])J");
    t.tokens = { { "color.ink", "#102030" } };
    Core c;
    t.at(c, 0);
    t.at(c, 0);
    t.at(c, 10);
    t.tokens = { { "color.ink", "#405060" } };   // (the theme swapped after the move: every row's picture made again)
    const ooidget::Frame first = t.at(c, 10);
    const ooidget::Frame swapped = t.at(c, 10);
    INFO(wordsOf(first));
    CHECK(wordsOf(swapped).find("#405060") != std::string::npos);
    CHECK(wordsOf(swapped).find("#102030") == std::string::npos);
    CHECK(wordsOf(swapped) == wordsOf(t.fresh(10)));
}

TEST_CASE("scrolled: a moved row's motion runs as a fresh layout's does", "[core][scroll]")
{
    Scrolled t(R"J([{"shape":"rect","box":[4,2,92,16],"opacityExpr":"m.k","effects":[{"type":"fill","color":"#336699"}]}])J", R"J(,"motions":{"k":{"follow":"ui.hover ? 1 : 0.5","duration":50}})J");
    const auto hoverAt = [&](Core& c, double from) {   // (scrolled from there to 10, row 1 hovered where it is, its motion run out)
        t.at(c, from);
        t.at(c, from);
        t.at(c, 10);
        t.at(c, 10);
        CHECK(c.pointerMove(50, 12, t.now));
        for (int i = 0; i < 9; ++i) t.at(c, 10);
        return t.at(c, 10);
    };
    Core moved, still;
    const ooidget::Frame a = hoverAt(moved, 0), b = hoverAt(still, 10);
    CHECK(parting(placesOf(a), placesOf(b)) == "");
}

TEST_CASE("a change elsewhere in the widget keeps a part's picture; a change of its own makes it again", "[core][scroll]")
{
    const json card = json::parse(R"J({"size":[100,20],"layers":[{"shape":"rect","effects":[{"type":"fill","color":"#336699"}]},{"text":"'card ' + s.n","box":[4,2,90,16]}]})J");
    const json badge = json::parse(R"J({"size":[20,20],"layers":[{"text":"'' + s.n","box":[0,0,20,20]}]})J");
    const Core::Resolve resolve = [&](const std::string& name) -> const json* { return name == "card" ? &card : name == "badge" ? &badge : nullptr; };
    const auto widget = [](int cardN, int badgeN) {   // (the props in the widget's own entries: a change of one is a change of the widget)
        return json{ { "size", { 120, 60 } },
                     { "children", json::array({ { { "use", "card" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 100 }, { "h", 20 } } }, { "props", { { "n", cardN } } } },
                                                 { { "use", "card" }, { "frame", { { "l", 0 }, { "t", 20 }, { "w", 100 }, { "h", 20 } } }, { "props", { { "n", 7 } } } },
                                                 { { "use", "badge" }, { "frame", { { "l", 100 }, { "t", 0 }, { "w", 20 }, { "h", 20 } } }, { "props", { { "n", badgeN } } } } }) } };
    };
    Core c;
    double now = 0;
    for (int i = 0; i < 3; ++i) c.frame(widget(1, 1), { 0, 0, 120, 60 }, resolve, 1, 1, now += 16);
    size_t planned = c.nodesPlanned;
    c.frame(widget(1, 2), { 0, 0, 120, 60 }, resolve, 1, 1, now += 16);   // (the badge's alone)
    c.frame(widget(1, 2), { 0, 0, 120, 60 }, resolve, 1, 1, now += 16);
    CHECK(c.nodesPlanned - planned <= 2);   // (the badge, and the root's own body: not the cards')
    planned = c.nodesPlanned;
    const ooidget::Frame changed = c.frame(widget(5, 2), { 0, 0, 120, 60 }, resolve, 1, 1, now += 16);   // (a card's own)
    CHECK(c.nodesPlanned - planned >= 1);
    CHECK(wordsOf(changed).find("card 5|") != std::string::npos);
    CHECK(wordsOf(changed).find("card 1|") == std::string::npos);
}

TEST_CASE("svg: a moved row's kept picture is written again where it is, its markup as a fresh frame's", "[core][scroll][svg]")
{
    Scrolled t(kRowLayers);
    Core c;
    ooidget::SvgWriter writer;
    ooidget::SvgDiff diff("m_");
    diff.update(t.at(c, 0), 100, 60, writer);
    diff.update(t.at(c, 0), 100, 60, writer);
    CHECK(diff.update(t.at(c, 0), 100, 60, writer).empty());   // (still: nothing)
    const ooidget::Frame moved = t.at(c, 10);
    const std::string records = diff.update(moved, 100, 60, writer);
    CHECK(records.find("M4 12L96 12") != std::string::npos);   // (row 1's rect, moved to 10: written again there - not kept at 20 by its hash)
    const ooidget::Frame fresh = t.fresh(10);
    REQUIRE(moved.roots.size() == fresh.roots.size());
    for (size_t i = 0; i < moved.roots.size(); ++i) {   // (the markup a page would hold: the same as a fresh frame's)
        std::vector<ooidget::SvgWriter::Host> a, b;
        // (its numbers to a hundredth: an outline moved, not made there, is the same to a float's last bits - not always to the
        // thousandth the markup writes)
        const auto hundredths = [](const std::string& s) {
            std::string out;
            for (size_t i = 0; i < s.size();) {
                char* end = nullptr;
                const bool num = (std::isdigit((unsigned char)s[i]) || s[i] == '-') && (i == 0 || !std::isalpha((unsigned char)s[i - 1]));
                const double v = num ? std::strtod(s.c_str() + i, &end) : 0;
                if (!num || end == s.c_str() + i) {
                    out += s[i++];
                    continue;
                }
                char buf[32];
                std::snprintf(buf, sizeof buf, "%.2f", v == 0 ? 0.0 : v);
                out += buf;
                i = (size_t)(end - s.c_str());
            }
            return out;
        };
        const std::string x = hundredths(writer.nodeMarkup(moved.roots[i], "n", a)), y = hundredths(writer.nodeMarkup(fresh.roots[i], "n", b));
        size_t k = 0;
        while (k < x.size() && k < y.size() && x[k] == y[k]) ++k;
        INFO("moved: " << x.substr(k > 80 ? k - 80 : 0, 200) << "  fresh: " << y.substr(k > 80 ? k - 80 : 0, 200));
        CHECK(x == y);
    }
}

TEST_CASE("text antialiasing is a per-layer visual parameter", "[core][fidelity]")
{
    json def = json::parse(R"J({ "size": [80, 24], "layers": [
        { "svgExpr": "'<text x=\"0\" y=\"18\">Default</text>'" },
        { "svgExpr": "'<text x=\"40\" y=\"18\">Native</text>'", "textAntialias": "grayscale" }
    ] })J");
    const auto flags = [&](bool allowClearType) {
        Core core;
        core.clearText = allowClearType;
        const auto frame = core.frame(def, { 0, 0, 80, 24 }, none, 1, 1, 0);
        std::vector<bool> result;
        for (const auto& span : *frame.roots.at(0).body)
            for (const auto& op : *span.ops) result.push_back(op.clearText);
        return result;
    };
    CHECK(flags(true) == std::vector<bool>{ true, false });
    CHECK(flags(false) == std::vector<bool>{ false, false });
    def["layers"][1]["textAntialias"] = "cleartype";
    CHECK(flags(true) == std::vector<bool>{ true, true });
    def["layers"][1]["textAntialias"] = "unknown";
    CHECK_THROWS_AS(flags(true), std::runtime_error);
}

TEST_CASE("draw list: text as UTF-8, a surrogate pair one code point, a lone surrogate replaced", "[core][drawlist]")
{
    using ooidget::render::narrow;
    using ooidget::render::wide;
    const std::string text = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";   // (a, e acute, the euro sign, a face past the basic plane)
    CHECK(narrow(wide(text)) == text);
    CHECK(narrow(std::wstring{ (wchar_t)0xD83D, (wchar_t)0xDE00 }) == "\xF0\x9F\x98\x80");
    CHECK(narrow(std::wstring{ (wchar_t)0xD800, L'x' }) == "\xEF\xBF\xBDx");
    CHECK(narrow(std::wstring{ (wchar_t)0xDC00 }) == "\xEF\xBF\xBD");
}

TEST_CASE("draw list: a computed fragment has the widget's defs and its layer's turn, as a given one has; its text where the turn puts it", "[core][drawlist][svg]")
{
    const json def = json::parse(R"J({ "size": [10, 10], "defs": "<linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#ffffff\"/></linearGradient>",
        "layers": [{ "svgExpr": "'<rect width=\"10\" height=\"10\" fill=\"url(#g)\"/><text x=\"5\" y=\"2\">A</text>'", "box": [0, 0, 10, 10], "rotate": 90 }] })J");
    Headless t(def, 10, 10);
    for (int frame = 0; frame < 3; ++frame) {   // (the same op every frame, its text gone live after the first or not)
        CAPTURE(frame);
        const json ops = ooidget::toJson(t.frame())["ops"];
        REQUIRE(ops.size() == 1);
        const std::string doc = ops[0]["svg"];
        CHECK(doc.find("<linearGradient id=\"g\">") != std::string::npos);
        CHECK(doc.find("rotate(90 5 5)") != std::string::npos);
        REQUIRE(ops[0]["texts"].size() == 1);
        CHECK(ops[0]["texts"][0]["x"].get<double>() == Catch::Approx(8).margin(1e-4));   // ((5, 2) a quarter turn clockwise about (5, 5))
        CHECK(ops[0]["texts"][0]["y"].get<double>() == Catch::Approx(5).margin(1e-4));
    }
}

TEST_CASE("draw list: the page's writer composites what the core now gives - an image's blend, a use layer's blend and opacity", "[core][drawlist][svg]")
{
    const json def = json::parse(R"J({ "size": [100, 50], "layers": [
        { "image": "plate.png", "blend": "multiply" },
        { "use": "dot", "box": [50, 0, 50, 50], "blend": "overlay", "opacity": 0.5 }] })J");
    Headless t(def, 100, 50);
    t.kids["dot"] = { { "size", { 10, 10 } }, { "layers", kBoxLayer } };
    const ooidget::Frame f = t.frame();
    ooidget::SvgWriter w;
    std::vector<ooidget::SvgWriter::Host> hosts;
    const std::string m = w.nodeMarkup(f.roots.at(0), "n", hosts);
    const size_t image = m.find("<image "), multiply = m.find("mix-blend-mode:multiply"), overlay = m.find("mix-blend-mode:overlay"), faint = m.find("opacity=\"0.5\"");
    CHECK(multiply < image);
    CHECK(image != std::string::npos);
    CHECK(overlay < faint);
    CHECK(faint != std::string::npos);
}

TEST_CASE("zIndex: the pointer takes siblings in the order they are drawn", "[core][input][zindex]")
{
    const json def = { { "size", { 100, 20 } },
                       { "children", json::array({ { { "use", "top" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 60 }, { "h", 20 } } } },
                                                   { { "use", "under" }, { "frame", { { "l", 40 }, { "t", 0 }, { "w", 60 }, { "h", 20 } } } } }) } };
    Headless t(def, 100, 20);
    t.kids["top"] = { { "size", { 60, 20 } }, { "layers", kBoxLayer }, { "state", { { "z", 1 } } }, { "zIndex", "s.z" } };
    t.kids["under"] = { { "size", { 60, 20 } }, { "layers", kBoxLayer } };
    const json ops = ooidget::toJson(t.frame())["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["path"] == "1");
    CHECK(ops[1]["path"] == "0");
    std::string path;
    REQUIRE(t.core.hit(50, 10, path));
    CHECK(path == "0");
    REQUIRE(t.core.hit(80, 10, path));
    CHECK(path == "1");
}

TEST_CASE("colours as the core reads them, for every renderer: hex, the named colours, rgb(), hsl(), oklch(), color-mix()", "[core][colour]")
{
    using ooidget::render::alphaOf;
    using ooidget::render::colourOf;
    constexpr uint32_t none = 0x123456;
    CHECK(colourOf(json("#336699"), none) == 0x336699);
    CHECK(colourOf(json("#369"), none) == 0x336699);
    CHECK(colourOf(json("red"), none) == 0xff0000);
    CHECK(colourOf(json("RebeccaPurple"), none) == 0x663399);
    CHECK(colourOf(json("rgb(255 128 0)"), none) == 0xff8000);
    CHECK(colourOf(json("rgba(0, 0, 255, 0.5)"), none) == 0x0000ff);
    CHECK(alphaOf(json("rgba(0, 0, 255, 0.5)")) == Catch::Approx(128 / 255.f));
    CHECK(colourOf(json("hsl(120 100% 50%)"), none) == 0x00ff00);
    CHECK(colourOf(json("oklch(1 0 0)"), none) == 0xffffff);
    CHECK(colourOf(json("color-mix(in srgb, #ff0000, #0000ff)"), none) == 0x800080);
    CHECK(alphaOf(json("transparent")) == 0);
    for (const json& no : { json("$key"), json("{color.accent}"), json("nonsense"), json("#12"), json(3), json() }) {
        CAPTURE(no.dump());
        CHECK(colourOf(no, none) == none);
    }
}

namespace {
// an op as the page's writer writes it, in a node at zoom 1
std::string pageMarkup(ooidget::DrawOp op)
{
    ooidget::SvgWriter w;
    std::vector<ooidget::SvgWriter::Host> hosts;
    return w.opMarkup(op, ooidget::DrawNode{}, "x", hosts);
}
double attrOf(const std::string& markup, const std::string& name)
{
    const size_t at = markup.find(" " + name + "=\"");
    REQUIRE(at != std::string::npos);
    return std::stod(markup.substr(at + name.size() + 3));
}
}

TEST_CASE("the page's writer: a text's line where its valign puts it, its colour as the core reads it, its opacity", "[core][svg][text]")
{
    ooidget::TextOp t;
    t.box = { 0, 0, 100, 100 };
    t.text = L"Hg";
    t.size = 10;
    ooidget::DrawOp op;
    op.layer = { { "color", "rgb(255 0 0)" } };
    // (no page measure: Inter's line box, its ascent 1984 and descent 494 of 2048)
    constexpr double box = (1984. + 494.) / 2048 * 10, below = (1984. - 494.) / 2 / 2048 * 10;
    for (const auto& [valign, baseline] : { std::pair{ ooidget::TextOp::VAlign::Top, box / 2 + below }, std::pair{ ooidget::TextOp::VAlign::Middle, 50 + below },
                                            std::pair{ ooidget::TextOp::VAlign::Bottom, 100 - box / 2 + below } }) {
        t.valign = valign;
        op.as = t;
        const std::string m = pageMarkup(op);
        CAPTURE(m);
        CHECK(attrOf(m, "y") == Catch::Approx(baseline).margin(1e-3));
        CHECK(m.find("fill=\"#ff0000\"") != std::string::npos);
        CHECK(m.find("opacity=") == std::string::npos);
    }
    t.opacity = .25f;
    op.as = t;
    CHECK(attrOf(pageMarkup(op), "opacity") == Catch::Approx(.25));
    t.wrap = true;
    for (const auto& [valign, css] : { std::pair{ ooidget::TextOp::VAlign::Top, "flex-start" }, std::pair{ ooidget::TextOp::VAlign::Bottom, "flex-end" } }) {
        t.valign = valign;
        op.as = t;
        CHECK(pageMarkup(op).find(std::string("justify-content: ") + css) != std::string::npos);
    }
}

TEST_CASE("the page's writer: runs at their opacity, an image fitted as its fit says", "[core][svg]")
{
    ooidget::RunsOp r;
    r.fills.push_back({ { 0, 0, 10, 10 }, 0xffffff, 1, 0 });
    r.opacity = .5f;
    ooidget::DrawOp op;
    op.as = r;
    CHECK(pageMarkup(op).rfind("<g opacity=\"0.5\">", 0) != std::string::npos);
    op.rect = { 0, 0, 40, 20 };
    for (const auto& [fit, aspect] : { std::pair{ "fill", "none" }, std::pair{ "contain", "xMidYMid meet" }, std::pair{ "cover", "xMidYMid slice" } }) {
        for (const int frames : { 1, 4 }) {
            CAPTURE(fit, frames);
            op.as = ooidget::ImageOp{ "p.png", 0, frames, 1, fit };
            CHECK(pageMarkup(op).find(std::string("preserveAspectRatio=\"") + aspect + "\"") != std::string::npos);
        }
    }
}

// layers.md's image radius: a rect's, rounding the layer's box - a number or each corner's, computed too.
TEST_CASE("layers: an image's radius rounds its box, in the draw list and in its outline on screen", "[core][layers][image]")
{
    const json def = json::parse(R"J({ "size": [100, 100], "state": { "r": 8 }, "layers": [
        { "image": "a.png", "box": [10, 20, 40, 30], "radius": 6 },
        { "image": "a.png", "box": [0, 0, 40, 20], "radius": [8, 0, 0, 0] },
        { "image": "a.png", "box": [0, 0, 40, 20], "radiusExpr": "s.r" },
        { "image": "a.png", "box": [0, 0, 40, 20] },
        { "image": "a.png", "box": [0, 0, 40, 20], "radius": 0 } ] })J");
    Headless t(def, 200, 200);
    const ooidget::Frame f = t.frame(2);
    const json ops = ooidget::toJson(f)["ops"];
    REQUIRE(ops.size() == 5);
    CHECK(ops[0]["radius"] == 6);
    CHECK(ops[1]["radius"] == json::array({ 8, 0, 0, 0 }));
    CHECK(ops[2]["radius"] == 8);
    CHECK(ops[3]["radius"] == 0);
    std::vector<const ooidget::ImageOp*> images;
    for (const auto& s : *f.roots.at(0).body)
        for (const auto& op : *s.ops) images.push_back(&std::get<ooidget::ImageOp>(op.as));
    REQUIRE(images.size() == 5);
    CHECK(images[3]->outline.empty());   // (square: nothing to clip to)
    CHECK(images[4]->outline.empty());
    // (on screen, at zoom 2: the box [20, 40, 80, 60], its corner cut by a quarter circle of radius 12)
    const auto& o = images[0]->outline;
    REQUIRE(o.size() >= 8);
    float left = o[0], right = o[0], nearest = 1e9f;
    for (size_t i = 0; i + 1 < o.size(); i += 2) {
        left = std::min(left, o[i]);
        right = std::max(right, o[i]);
        nearest = std::min(nearest, std::hypot(o[i] - 20, o[i + 1] - 40));
    }
    CHECK(left == Catch::Approx(20));
    CHECK(right == Catch::Approx(100));
    CHECK(nearest == Catch::Approx(12 * (std::sqrt(2.f) - 1)));
    CHECK(t.core.error.empty());
}

TEST_CASE("the page's writer: a rounded image is clipped to its outline, a square one left as it is", "[core][svg][image]")
{
    ooidget::DrawOp op;
    op.rect = { 0, 0, 40, 20 };
    ooidget::ImageOp image{ "p.png" };
    op.as = image;
    CHECK(pageMarkup(op).find("clip") == std::string::npos);
    image.outline = { 4, 0, 40, 0, 40, 20, 0, 20, 0, 4 };
    for (const int frames : { 1, 4 }) {
        CAPTURE(frames);
        image.frames = frames;
        op.as = image;
        const std::string m = pageMarkup(op);
        CHECK(m.find("<clipPath id=\"xi\"><path d=\"M4 0L40 0L40 20L0 20L0 4Z\"/></clipPath><g clip-path=\"url(#xi)\">") == 0);
        CHECK(m.rfind("</g>") == m.size() - 4);
    }
}

TEST_CASE("the core gives a text op its opacity and valign, a runs op its opacity", "[core][drawlist][text]")
{
    const json def = json::parse(R"J({ "size": [100, 40], "state": { "o": 0.25 }, "layers": [
        { "text": "'a'", "opacityExpr": "s.o", "valign": "bottom" },
        { "text": "'b'", "wrap": true },
        { "text": "'c'", "valign": "center" },
        { "runs": [{ "text": "'d'" }], "opacity": 0.5 }] })J");
    Headless t(def, 100, 40);
    const ooidget::Frame f = t.frame();
    std::vector<const ooidget::DrawOp*> ops;
    for (const auto& s : *f.roots.at(0).body)
        for (const auto& op : *s.ops) ops.push_back(&op);
    for (const auto& s : f.roots.at(0).text)
        for (const auto& op : *s.ops) ops.push_back(&op);
    std::sort(ops.begin(), ops.end(), [](const auto* a, const auto* b) { return a->layerIndex < b->layerIndex; });
    REQUIRE(ops.size() == 4);
    const auto& a = std::get<ooidget::TextOp>(ops[0]->as);
    CHECK(a.opacity == Catch::Approx(.25));
    CHECK(a.valign == ooidget::TextOp::VAlign::Bottom);
    CHECK(std::get<ooidget::TextOp>(ops[1]->as).valign == ooidget::TextOp::VAlign::Top);
    CHECK(std::get<ooidget::TextOp>(ops[2]->as).valign == ooidget::TextOp::VAlign::Middle);
    CHECK(std::get<ooidget::RunsOp>(ops[3]->as).opacity == Catch::Approx(.5));
}

TEST_CASE("zIndex: a list reordered, its count kept - the pointer takes its items by their zIndex before the next frame", "[core][input][zindex]")
{
    const json def = json::parse(R"J({ "size": [100, 20], "state": { "items": [{ "z": 1, "x": 0 }, { "z": 0, "x": 40 }] },
        "children": [{ "use": "item", "each": "items", "bindItem": { "z": "z", "x": "x" }, "frameItem": { "l": "s.x", "t": 0, "w": 60, "h": 20 } }] })J");
    Headless t(def, 100, 20);
    t.kids["item"] = { { "size", { 60, 20 } }, { "state", { { "z", 0 }, { "x", 0 } } }, { "layers", kBoxLayer }, { "zIndex", "s.z" } };
    t.frame();
    std::string path;
    REQUIRE(t.core.hit(50, 10, path));
    CHECK(path == "0.0");   // (the raised one, over the other where they overlap)
    t.core.state["items"] = json::parse(R"J([{ "z": 0, "x": 40 }, { "z": 1, "x": 0 }])J");   // (swapped: the raised one now the second)
    t.core.layoutAt(t.def, { 0, 0, t.w, t.h }, [&](const std::string& n) -> const json* { return t.kids.contains(n) ? &t.kids[n] : nullptr; }, 1, 1, t.now + 16);
    REQUIRE(t.core.hit(50, 10, path));
    CHECK(path == "0.1");
}

// layers.md's boxExpr: "when it yields a box" - what is no box leaves the layer's own.
TEST_CASE("layers: a computed box that is none leaves the layer's own", "[core][layers]")
{
    const json widget = json::parse(R"J({ "size": [100, 100], "layers": [
      { "image": "a.png", "box": [1, 2, 3, 4], "boxExpr": "[1, 2]" },
      { "svg": "<rect width=\"4\" height=\"4\"/>", "rotate": 90, "box": [10, 20, 4, 4], "boxExpr": "[1, 'a', 3, 4]" } ] })J");
    Core core;
    const json ops = ooidget::toJson(core.frame(widget, { 0, 0, 100, 100 }, {}, 1, 1, 0))["ops"];
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["rect"] == json::array({ 1.f, 2.f, 3.f, 4.f }));
    CHECK(ops[1]["svg"].get<std::string>().find("rotate(90 12 22)\"><g transform=\"translate(10 20)") != std::string::npos);
    CHECK(core.error.empty());
}

// layers.md's boxExpr: a computed box is a layer's whatever it draws, not only a shape's or a text's.
TEST_CASE("layers: a computed box places an image, a slot, a primitive, a used component and SVG fragments", "[core][layers]")
{
    const json widget = json::parse(R"J({ "size": [100, 100], "state": { "x": 10 }, "layers": [
      { "image": "a.png", "boxExpr": "[s.x, 1, 20, 30]" },
      { "slot": "stage", "boxExpr": "[s.x, 2, 20, 30]" },
      { "primitive": "lcd", "boxExpr": "[s.x, 3, 20, 30]" },
      { "use": "other", "boxExpr": "[s.x, 4, 20, 30]" },
      { "svg": "<rect width=\"4\" height=\"4\"/>", "boxExpr": "[s.x, 5, 20, 30]" },
      { "svgExpr": "'<rect width=\"4\" height=\"4\"/>'", "boxExpr": "[s.x, 6, 20, 30]" } ] })J");
    const Core::Resolve other = [](const std::string&) -> const json* {
        static const json def = json::parse(R"({ "size": [20, 30], "layers": [] })");
        return &def;
    };
    Core core;
    for (const float x : { 10.f, 40.f }) {
        core.applyPatch({ { "x", x } });
        const json ops = ooidget::toJson(core.frame(widget, { 0, 0, 100, 100 }, other, 1, 1, 0))["ops"];
        REQUIRE(ops.size() == 6);
        for (int i = 0; i < 4; ++i) CHECK(ops[(size_t)i]["rect"] == json::array({ x, i + 1.f, 20.f, 30.f }));
        for (int i = 4; i < 6; ++i) CHECK(ops[(size_t)i]["svg"].get<std::string>().find("translate(" + std::to_string((int)x) + " " + std::to_string(i + 1) + ")") != std::string::npos);
    }
}

// interface.md, Props: the keywords a host's set is checked by, each refusing what breaks it and taking what does not
TEST_CASE("props: a patch is checked by every keyword the interface names, whole", "[core][interface]")
{
    const json component = json::parse(R"J({ "interface": { "props": {
        "n": { "type": "integer", "minimum": 0, "maximum": 10, "exclusiveMinimum": -1, "exclusiveMaximum": 11, "multipleOf": 2 },
        "t": { "type": ["string", "null"], "minLength": 2, "maxLength": 3 },
        "e": { "enum": ["a", 2] }, "c": { "const": [1] }, "x": { "type": "number" }, "b": { "type": "boolean" },
        "l": { "type": "array", "minItems": 1, "maxItems": 2, "items": { "type": "string" } },
        "o": { "type": "object", "required": ["k"], "properties": { "k": { "type": "boolean" } }, "additionalProperties": { "type": "number" } },
        "q": { "type": "object", "additionalProperties": false }, "any": { "description": "anything" } } } })J");
    const auto errors = [&](const char* patch) { return ooidget::schema::patchErrors(component, json::parse(patch)).size(); };
    CHECK(errors(R"J({ "n": 4, "t": "éé€", "e": 2, "c": [1], "x": 1.5, "b": false, "l": ["a"], "o": { "k": true, "z": 1 }, "q": {}, "any": [null] })J") == 0);
    CHECK(errors(R"J({ "t": null, "n": 2.0 })J") == 0);
    CHECK(errors(R"J({ "#children": { "list": { "scroll": 4 } } })J") == 0);   // (the runtime's own, given back)
    for (const char* bad :
         { R"({"n":1.5})",     R"({"n":-2})",      R"({"n":12})", R"({"n":3})",  R"({"n":"2"})",           R"({"t":"é"})", R"({"t":"abcd"})", R"({"t":1})",       R"({"e":"b"})",
           R"({"c":[2]})",     R"({"x":"1"})",     R"({"b":0})",  R"({"l":[]})", R"({"l":["a","b","c"]})", R"({"l":[1]})", R"({"o":{}})",     R"({"o":{"k":1}})", R"({"o":{"k":true,"z":"s"}})",
           R"({"q":{"z":1}})", R"({"unknown":1})", R"J([1])J" }) {
        INFO(bad);
        CHECK(errors(bad) > 0);
    }
    CHECK(ooidget::schema::patchErrors(json::object(), { { "anything", 1 } }).empty());   // (no props: any patch)
    CHECK(ooidget::schema::patchErrors(json::parse(R"({ "interface": { "props": null } })"), { { "anything", 1 } }).empty());
    // (a false subschema takes nothing; a keyword of the wrong shape says nothing)
    const json odd = json::parse(R"J({ "interface": { "props": { "never": false, "any": true, "o": { "required": "k", "enum": "x", "properties": { "never": false } } } } })J");
    CHECK(ooidget::schema::patchErrors(odd, { { "never", 1 } }).size() == 1);
    CHECK(ooidget::schema::patchErrors(odd, { { "o", { { "never", 1 } } } }).size() == 1);
    CHECK(ooidget::schema::patchErrors(odd, { { "any", 1 }, { "o", { { "k", 1 } } } }).empty());
    CHECK(ooidget::schema::patchErrors(odd, { { "toString", 1 } }).size() == 1);
}

TEST_CASE("pointer: a part is told as the pointer comes onto it and leaves it, and of a middle click", "[core][input]")
{
    const json part = { { "size", { 40, 20 } },
                        { "interaction",
                          "({ pointerenter(s, ui) { return { $cmd: 'over', $args: { x: ui.rootBox.x } } }, pointerleave() { return { $cmd: 'off' } }, auxclick() { return { $cmd: 'middle' } } })" },
                        { "layers", json::array() } };
    const json def = { { "size", { 100, 20 } }, { "children", json::array({ { { "use", "part" }, { "frame", { { "l", 10 }, { "t", 0 }, { "w", 40 }, { "h", 20 } } } } }) } };
    const Core::Resolve one = [&](const std::string& name) -> const json* { return name == "part" ? &part : nullptr; };
    Core c;
    c.fillArea = true;
    std::vector<std::string> heard;
    c.onCommand = [&](const json& cmd) { heard.push_back(cmd.value("method", std::string())); };
    double now = 0;
    c.frame(def, { 0, 0, 100, 20 }, one, 1, 1, now += 16);
    c.pointerMove(80, 10, now += 1);
    CHECK(heard.empty());
    c.pointerMove(20, 10, now += 1);
    c.pointerMove(30, 10, now += 1);   // (within it: told once)
    CHECK(heard == std::vector<std::string>{ "over" });
    CHECK(c.auxClick(30, 10, now += 1));
    CHECK_FALSE(c.auxClick(80, 10, now += 1));
    c.pointerMove(80, 10, now += 1);
    CHECK(heard == std::vector<std::string>{ "over", "middle", "off" });
    c.pointerMove(20, 10, now += 1);
    c.focusOut();
    CHECK(heard == std::vector<std::string>{ "over", "middle", "off", "over", "off" });
}
