// A decorated multi-line input (docs/multiline-input.md's "Decorated input"): its decorate function's spans as looks and
// blocks - sizes giving line heights, hidden units taking no room and no caret stop but at their stretch's edges,
// backgrounds and panels - while the caret, the selection, the clipboard and undo stay places in the source text; the
// function asked only for the paragraphs that changed.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "ConformanceCases.h"
#include "DecorateFixture.h"
#include <fstream>
#include <string>
#include <vector>

using json = nlohmann::json;
using ooidget::Core;
using Catch::Approx;

namespace {
const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };

// every glyph 10 across (its ink 1 to 9), a line's ascent and height its size: at the default 12, a line pitch of 16.2
struct Fixed final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return { 1, 9, 10 }; }
};
constexpr float kPitch = 12 * 1.35f, kHeading = 24 * 1.35f;
constexpr int kReturn = 0x0D, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kEnd = 0x23, kHome = 0x24, kBackspace = 0x08;

// a text area w wide and h tall, its text "t" committed as typed, decorated by `decorate`
json area(const std::string& text, const std::string& decorate = ooidget_test::kDecorate, float w = 400, float h = 300)
{
    const json input = { { "text", true }, { "multiline", true }, { "live", true }, { "value", "s.t" }, { "commit", "({ t: v })" }, { "decorate", decorate }, { "contentHeight", "high" } };
    return { { "size", { w, h } },
             { "focusable", true },
             { "state", { { "t", text }, { "high", 0 }, { "ink", "#102030" } } },
             { "layers", json::array({ { { "runs", json::array({ { { "text", "s.t" } } }) }, { "box", { 0, 0, w, h } }, { "align", "left" }, { "input", input } } }) } };
}

struct Area {
    Fixed m;
    Core c;
    json def;
    ooidget::Rect box;
    double now = 0;
    std::string clip;
    explicit Area(json d) : def(std::move(d)), box{ 0, 0, def["size"][0].get<float>(), def["size"][1].get<float>() }
    {
        c.measure = &m;
        c.fillArea = true;
        c.retain = false;
        c.clipboardGet = [this] { return clip; };
        c.clipboardSet = [this](const std::string& s) { clip = s; };
        frame();
    }
    ooidget::Frame frame() { return c.frame(def, box, none, 1, 1, now += 16); }
    ooidget::RunsOp runs()
    {
        ooidget::RunsOp result;
        const ooidget::Frame f = frame();
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) result = *r;
        };
        for (const auto& node : f.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return result;
    }
    // the runs op of the node's n-th runs layer
    ooidget::RunsOp runsAt(size_t n)
    {
        std::vector<ooidget::RunsOp> all;
        const ooidget::Frame f = frame();
        const auto scan = [&](const ooidget::DrawSegments& ss) {
            for (const auto& segment : ss)
                if (segment.ops)
                    for (const auto& op : *segment.ops)
                        if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) all.push_back(*r);
        };
        for (const auto& node : f.roots) {
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return n < all.size() ? all[n] : ooidget::RunsOp{};
    }
    // the lines drawn, as their text, top to bottom
    std::vector<std::string> lines()
    {
        std::vector<std::string> out;
        float baseline = -1e9f;
        for (const auto& g : runs().glyphs) {
            if (g.baseline != baseline) out.emplace_back();
            baseline = g.baseline;
            out.back() += (char)g.ch;
        }
        return out;
    }
    void click(float x, float y)
    {
        now += 500;   // (a click of its own, not a double click)
        c.pointerDown(x, y, now);
        c.pointerUp(x, y, now += 1);
        frame();
    }
    void key(int vk, bool shift = false, bool ctrl = false)
    {
        c.key(vk, shift, ctrl, false, now += 1);
        frame();
    }
    void type(const std::string& t)
    {
        for (char ch : t) c.character((wchar_t)ch, now += 1);
        frame();
    }
    void command(const char* what)
    {
        c.editCommand(what, now += 1);
        frame();
    }
    std::string text() const { return c.state.value("t", std::string()); }
    // where the next character typed lands: typed, seen, undone
    std::string typedAt()
    {
        type("^");
        const std::string t = text();
        command("undo");
        return t;
    }
    int asked() const
    {
        const auto it = c.jsCalls.find("__inputDecorate");
        return it == c.jsCalls.end() ? 0 : it->second;
    }
};
// (a fill of this colour, in the order drawn)
std::vector<ooidget::Rect> fillsOf(const ooidget::RunsOp& r, uint32_t rgb)
{
    std::vector<ooidget::Rect> out;
    for (const auto& f : r.fills)
        if (f.rgb == rgb) out.push_back(f.r);
    return out;
}
}

TEST_CASE("decorate: each line as tall as its tallest run, a block's space around it, the content height their sum", "[core][decorate]")
{
    Area a(area("# Big\nsmall **b**"));
    const auto r = a.runs();
    REQUIRE(r.glyphs.size() == 10);   // ("Big", "small ", "b": the marks hidden)
    const auto& big = r.glyphs.front();
    CHECK(big.size == 24);
    CHECK(big.at.x == 0);
    CHECK(big.baseline == Approx(5 + (kHeading - 24) / 2 + 24));
    const auto& small = r.glyphs[3];
    CHECK(small.size == 12);
    CHECK(small.baseline == Approx(5 + kHeading + 3 + (kPitch - 12) / 2 + 12));
    CHECK(a.c.state.value("high", 0.0) == Approx(5 + kHeading + 3 + kPitch));
    CHECK(r.styles[big.run].value("weight", 0) == 700);
    CHECK(r.styles[r.glyphs.back().run].value("weight", 0) == 700);
    CHECK_FALSE(r.styles[small.run].contains("weight"));
}

TEST_CASE("decorate: a line of mixed sizes is as tall as its tallest, its runs on one baseline", "[core][decorate]")
{
    Area a(area("aXb\nc", "caret === null || true ? text === 'aXb' ? [{ from: 1, to: 2, style: { size: 30 } }] : [] : []"));
    const auto r = a.runs();
    REQUIRE(r.glyphs.size() == 4);
    CHECK(r.glyphs[0].baseline == r.glyphs[1].baseline);
    CHECK(r.glyphs[0].baseline == Approx((30 * 1.35f - 30) / 2 + 30));
    CHECK(r.glyphs[3].baseline == Approx(30 * 1.35f + (kPitch - 12) / 2 + 12));
}

TEST_CASE("decorate: marks show while the caret is inside or next to their construct, and take no room otherwise", "[core][decorate]")
{
    Area a(area("ab **cd** ef\nx"));
    CHECK(a.lines() == std::vector<std::string>{ "ab cd ef", "x" });
    a.click(5, kPitch / 2);   // (the line's start: away from the emphasis)
    CHECK(a.lines()[0] == "ab cd ef");
    a.key(kRight);
    a.key(kRight);
    a.key(kRight);   // (next to it)
    CHECK(a.lines()[0] == "ab **cd** ef");
    a.key(kDown);
    CHECK(a.lines()[0] == "ab cd ef");
    a.key(kReturn, false, true);
    CHECK_FALSE(a.c.editing());
    CHECK(a.lines()[0] == "ab cd ef");
}

TEST_CASE("decorate: no caret stop inside a hidden stretch - Left and Right step over it to its edge", "[core][decorate]")
{
    Area a(area("a<<xyz>>b"));
    a.click(1, kPitch / 2);
    a.key(kRight);
    CHECK(a.typedAt() == "a^<<xyz>>b");
    a.key(kRight);
    CHECK(a.typedAt() == "a<<xyz>>^b");
    a.key(kRight);
    CHECK(a.typedAt() == "a<<xyz>>b^");
    a.key(kLeft);
    a.key(kLeft);
    CHECK(a.typedAt() == "a^<<xyz>>b");
    a.key(kBackspace);   // (plain text: the character before the caret)
    CHECK(a.text() == "<<xyz>>b");
}

TEST_CASE("decorate: a click goes to the nearest stop drawn; at a line's end, past what is hidden there", "[core][decorate]")
{
    Area a(area("a<<xyz>>bc\nde<<f>>"));
    a.click(21, kPitch / 2);   // (between b and c: x 20)
    CHECK(a.typedAt() == "a<<xyz>>b^c\nde<<f>>");
    a.click(200, kPitch * 1.5f);   // (past the second line's end)
    CHECK(a.typedAt() == "a<<xyz>>bc\nde<<f>>^");
    a.click(0, kPitch * 1.5f);
    CHECK(a.typedAt() == "a<<xyz>>bc\n^de<<f>>");
}

TEST_CASE("decorate: Up and Down keep the goal x across lines of other sizes and hidden marks", "[core][decorate]")
{
    Area a(area("abcdef\n<<hh>>abcdef\n# abcdef\nabcdef"));
    a.click(40, kPitch / 2);   // (after four)
    a.key(kDown);
    a.key(kDown);   // (the heading, its marks hidden till the caret is on it: 40 across is after four letters)
    a.key(kDown);   // (the goal kept, whatever its line shows now)
    CHECK(a.typedAt() == "abcdef\n<<hh>>abcdef\n# abcdef\nabcd^ef");
    a.click(40, kPitch / 2);
    a.key(kDown);
    CHECK(a.typedAt() == "abcdef\n<<hh>>abcd^ef\n# abcdef\nabcdef");
    a.click(40, kPitch / 2);
    a.key(kDown);
    a.key(kDown);
    CHECK(a.typedAt() == "abcdef\n<<hh>>abcdef\n# abcd^ef\nabcdef");
    a.click(40, kPitch / 2);
    a.key(kDown);
    a.key(kDown);
    a.key(kDown);
    a.key(kUp);
    a.key(kUp);
    a.key(kUp);
    CHECK(a.typedAt() == "abcd^ef\n<<hh>>abcdef\n# abcdef\nabcdef");
    a.key(kEnd);
    CHECK(a.typedAt() == "abcdef^\n<<hh>>abcdef\n# abcdef\nabcdef");
    a.key(kDown);
    a.key(kHome);
    CHECK(a.typedAt() == "abcdef\n^<<hh>>abcdef\n# abcdef\nabcdef");
}

TEST_CASE("decorate: a selection across hidden units covers the source; copy, cut and undo act on it", "[core][decorate]")
{
    Area a(area("a<<xyz>>bc"));
    a.click(1, kPitch / 2);
    a.key(kRight, true);
    a.key(kRight, true);
    a.key(kRight, true);   // (a, the hidden stretch, b)
    const auto selected = fillsOf(a.runs(), 0x3d7bd9);
    REQUIRE(selected.size() == 1);
    CHECK(selected[0].w == Approx(20));
    CHECK(selected[0].h == Approx(kPitch));
    a.command("copy");
    CHECK(a.clip == "a<<xyz>>b");
    a.command("cut");
    CHECK(a.text() == "c");
    a.command("undo");
    CHECK(a.text() == "a<<xyz>>bc");
    a.command("copy");
    CHECK(a.clip == "a<<xyz>>b");   // (the selection back with the text)
    a.command("redo");
    CHECK(a.text() == "c");
    a.command("paste");
    CHECK(a.text() == "a<<xyz>>bc");
}

TEST_CASE("decorate: a drag keeps the decorations of where it began until it ends", "[core][decorate]")
{
    Area a(area("**ab** cd **ef**"));
    a.click(35, kPitch / 2);   // (in "cd", both emphases hidden)
    REQUIRE(a.lines()[0] == "ab cd ef");
    a.now += 500;
    a.c.pointerDown(40, kPitch / 2, a.now);
    a.c.pointerMove(80, kPitch / 2, a.now += 1);   // (to the end, next to the second emphasis)
    CHECK(a.lines()[0] == "ab cd ef");
    a.c.pointerUp(80, kPitch / 2, a.now += 1);
    CHECK(a.lines()[0] == "ab cd **ef**");
    a.command("copy");
    CHECK(a.clip == "d **ef**");
}

TEST_CASE("decorate: a pointer that barely moves selects nothing, though marks show once the button is let go", "[core][decorate]")
{
    Area a(area("**ab** cd\nx"));
    a.click(0, kPitch * 1.5f);   // (editing, the first line's marks hidden)
    a.now += 500;
    a.c.pointerDown(20, kPitch / 2, a.now);   // (after "ab": next to the closing marks)
    a.frame();
    a.c.pointerMove(21, kPitch / 2, a.now += 1);
    a.frame();
    CHECK(a.lines()[0] == "ab cd");
    a.c.pointerUp(21, kPitch / 2, a.now += 1);
    CHECK(a.lines()[0] == "**ab** cd");
    a.command("copy");
    CHECK(a.clip.empty());
}

TEST_CASE("decorate: an edit begun by a click puts the caret where the text was clicked as it was shown", "[core][decorate]")
{
    Area a(area("**ab** cd\n# H"));
    a.click(30, kPitch / 2);   // (before c, the marks hidden: shown, c is 30 further on)
    CHECK(a.typedAt() == "**ab** ^cd\n# H");
}

TEST_CASE("decorate: blocks inset and space their lines, panels join the paragraphs that share them", "[core][decorate]")
{
    Area a(area("- item item\nx\n```\ncode\n\n```\ny", ooidget_test::kDecorate, 100, 300));
    const auto r = a.runs();
    REQUIRE_FALSE(r.glyphs.empty());
    CHECK(r.glyphs.front().at.x == 20);   // (the list's indent)
    CHECK(a.lines()[0] == "- item ");   // (wrapped at 80, not 100)
    CHECK(a.lines()[1] == "item");
    const auto panels = fillsOf(r, 0xeeeeee);
    REQUIRE(panels.size() == 1);   // (the fences and what is between them, the empty line too: one panel)
    const float code = 10 * 1.35f;
    CHECK(panels[0].x == 0);
    CHECK(panels[0].w == 100);
    CHECK(panels[0].y == Approx(3 * kPitch));
    CHECK(panels[0].h == Approx(4 * code + 12));
    for (const auto& g : r.glyphs)
        if (g.ch == L'c') {
            CHECK(g.at.x == 10);   // (indent 4, pad 6)
            CHECK(g.size == 10);
            CHECK(r.styles[g.run].value("font", std::string()) == "Mono");
            break;
        }
    CHECK(a.c.state.value("high", 0.0) == Approx(4 * kPitch + 4 * code + 12));
}

TEST_CASE("decorate: a run's background behind it, line by line, under the selection", "[core][decorate]")
{
    Area a(area("ab `cd ef` g", ooidget_test::kDecorate, 60, 300));
    auto r = a.runs();
    auto backs = fillsOf(r, 0xdddddd);
    REQUIRE(backs.size() == 2);   // ("cd " on the first line, "ef" on the second)
    CHECK(backs[0].x == 30);
    CHECK(backs[0].w == Approx(30));
    CHECK(backs[1].x == 0);
    CHECK(backs[1].w == Approx(20));
    CHECK(r.fills.front().radius == 2);
    a.click(1, kPitch / 2);
    a.command("selectAll");
    r = a.runs();
    CHECK(r.fills.front().rgb == 0xdddddd);
    CHECK(r.fills.back().rgb == 0x3d7bd9);
}

TEST_CASE("decorate: asked only for the paragraphs whose text, caret or incoming state changed", "[core][decorate]")
{
    Area a(area("one\ntwo\nthree\nfour\nfive"));
    CHECK(a.asked() == 5);
    a.frame();
    CHECK(a.asked() == 5);
    a.click(200, kPitch / 2);   // (the caret in the first: that one)
    CHECK(a.asked() == 6);
    a.type("s");
    CHECK(a.asked() == 7);
    a.key(kDown);   // (the one left and the one come to)
    CHECK(a.asked() == 9);
    a.key(kReturn);   // (a paragraph split in two: both new)
    CHECK(a.asked() == 11);
    a.type("```");   // (a fence opened: the paragraphs after it get another state, down to the end)
    const int before = a.asked();
    a.type("x");
    CHECK(a.asked() == before + 1);
}

TEST_CASE("decorate: another box width lays the lines out again, nothing asked", "[core][decorate]")
{
    json d = area("one two three\nfour");
    d["layers"][0]["boxExpr"] = "[0, 0, s.wide || 400, 300]";
    Area a(d);
    CHECK(a.lines().size() == 2);
    a.c.applyPatch({ { "wide", 60 } });
    CHECK(a.lines().size() == 4);
    CHECK(a.asked() == 2);
}

TEST_CASE("decorate: state carried down the lines, and dropped when its fence goes", "[core][decorate]")
{
    Area a(area("```\naa\nbb"));
    const auto font = [&](wchar_t ch) {
        const auto r = a.runs();
        for (const auto& g : r.glyphs)
            if (g.ch == ch) return r.styles[g.run].value("font", std::string());
        return std::string("none");
    };
    CHECK(font(L'b') == "Mono");
    a.click(200, 6 + 5);   // (the fence's line)
    a.key(kBackspace);
    CHECK(a.text() == "``\naa\nbb");
    CHECK(font(L'b').empty());
}

TEST_CASE("decorate: a colour written $key is the view's; a module's function named by { fn }", "[core][decorate]")
{
    Area a(area("ab", "[{ from: 0, to: 1, style: { color: '$ink', background: '$ink', italic: true } }]"));
    const auto r = a.runs();
    CHECK(r.glyphs.front().ink == 0x102030);
    CHECK(r.styles[r.glyphs.front().run].value("italic", false));
    CHECK(fillsOf(r, 0x102030).size() == 1);

    json component = { { "widget", area("ab") }, { "module", "export function loud(text) { return [{ from: 0, to: text.length, style: { size: 20 } }] }" } };
    component["widget"]["layers"][0]["input"]["decorate"] = { { "fn", "loud" } };
    Area m(Core::runtimeWidget(component, "x", nullptr, {}));
    CHECK(m.runs().glyphs.front().size == 20);
    CHECK(m.c.error.empty());
}

TEST_CASE("decorate: a function that fails or returns what is no spans leaves the text plain and says why", "[core][decorate]")
{
    for (const char* bad : { "nothing.here", "5", "[{ from: 0 }]", "({ spans: 3 })" }) {
        INFO(bad);
        Area a(area("ab\ncd", bad));
        CHECK(a.lines() == std::vector<std::string>{ "ab", "cd" });
        CHECK_FALSE(a.c.error.empty());
    }
}

TEST_CASE("decorate: a block that is no object under one that is - passed over, nothing thrown", "[core][decorate]")
{
    for (const char* block : { "5", "'x'", "true", "null" }) {
        INFO(block);
        Area a(area("ab", std::string("[{ from: 0, to: 2, style: { block: ") + block + " } }, { from: 0, to: 1, style: { block: { indent: 7 }, size: 1e300 } }]"));
        const auto r = a.runs();
        REQUIRE(r.glyphs.size() == 2);
        CHECK(r.glyphs.front().at.x == 7);
        CHECK(r.glyphs.front().size == 12);
    }
}

TEST_CASE("decorate: hidden units after a line's last space add no line", "[core][decorate]")
{
    for (const char* text : { "aaaa <<x>>", "aaaa <<x>> " }) {
        INFO(text);
        Area a(area(text, ooidget_test::kDecorate, 40, 100));
        CHECK(a.lines().size() == 1);
        CHECK(a.c.state.value("high", 0.0) == Approx(kPitch));
        a.click(39, kPitch / 2);
        a.key(kEnd);
        CHECK(a.typedAt() == std::string(text) + "^");
    }
}

TEST_CASE("decorate: spans count UTF-16 units, the caret too", "[core][decorate]")
{
    // (é: one unit, two bytes; an emoji: two units, four bytes - the span hides the "b" after them)
    Area a(area("\xC3\xA9\xF0\x9F\x98\x80"
                "bc",
                "[{ from: 3, to: 4, style: { hidden: true } }, { from: 0, to: caret === null ? 0 : caret, style: { color: '#ff0000' } }]"));
    std::wstring drawn;
    for (const auto& g : a.runs().glyphs) drawn += g.ch;
    CHECK(drawn.size() == 4);
    CHECK(drawn.back() == L'c');
    a.click(200, kPitch / 2);
    const auto r = a.runs();
    size_t red = 0;
    for (const auto& g : r.glyphs) red += g.ink == 0xff0000;
    CHECK(red == r.glyphs.size());   // (the caret at the end: five units)
}

TEST_CASE("decorate: the conformance cases for the spec", "[core][decorate][conformance]")
{
    std::ifstream file(std::string(OOIDGET_CORE_SOURCE) + "/tests/conformance/decorate.json");
    const json cases = json::parse(file).at("cases");
    CHECK(cases.size() >= 5);
    for (const auto& c : cases) {
        INFO(c.value("name", std::string()));
        CHECK(ooidget_conformance::runCase(c) == "");
    }
}

TEST_CASE("decorate: once the button is let go, the caret's line is in view however the decorations moved it", "[core][decorate]")
{
    Area a(area("a\nb", "caret !== null && text === 'b' ? [{ from: 0, to: 0, style: { block: { before: 60 } } }] : []", 100, 40));
    a.click(5, kPitch / 2);
    a.now += 500;
    a.c.pointerDown(5, kPitch * 1.5f, a.now);
    a.frame();   // (the press seen, the decorations as they were)
    a.c.pointerUp(5, kPitch * 1.5f, a.now += 1);
    a.frame();
    const auto r = a.runs();
    bool shown = false;
    for (const auto& g : r.glyphs) shown = shown || (g.ch == L'b' && g.baseline > 0 && g.baseline <= 40);
    CHECK(shown);
}

TEST_CASE("decorate: a click in the space above a block, or a panel's pad, goes to that block", "[core][decorate]")
{
    for (const char* block : { "{ before: 30 }", "{ panel: { color: '#eeeeee', pad: 30 } }" }) {
        INFO(block);
        Area a(area("aaaa\nbbbb", std::string("text === 'bbbb' ? [{ from: 0, to: 4, style: { block: ") + block + " } }] : []"));
        a.click(200, kPitch / 2);
        a.click(block[2] == 'p' ? 50.f : 20.f, kPitch + 10);
        CHECK(a.typedAt() == (block[2] == 'p' ? "aaaa\nbb^bb" : "aaaa\nbb^bb"));
    }
}

TEST_CASE("decorate: a function out of its budget is asked once a frame, frames asked for until every paragraph has had it", "[core][decorate]")
{
    constexpr int kLines = 10;
    std::string text = "x";
    for (int i = 1; i < kLines; ++i) text += "\nline " + std::to_string(i);
    Area a(area(text, "(() => { for (;;) {} })()"));
    CHECK(a.asked() == 1);
    CHECK(a.lines().front() == "x");   // (that frame the second's)
    CHECK(a.asked() == 2);
    CHECK_FALSE(a.c.error.empty());
    for (int i = 2; i < kLines; ++i) {
        const int at = a.asked();
        a.frame();
        CHECK(a.asked() == at + 1);
    }
    CHECK_FALSE(a.frame().animating);
    CHECK(a.asked() == kLines);
    a.click(200, kPitch / 2);
    const int before = a.asked();
    a.type("y");
    CHECK(a.asked() <= before + 2);   // (the key's frame, and the click's before it)
}

namespace {
// a fence opened above many lines: what an update asks, and how many frames until the last line has it
std::string lines(int n)
{
    std::string text;
    for (int i = 0; i < n; ++i) text += "\nline " + std::to_string(i);   // (each its own text: none shares a decoration)
    return text;
}
}

TEST_CASE("decorate: a fence opened is carried down over frames, a bounded number of paragraphs asked at each; closed and opened again, none", "[core][decorate]")
{
    constexpr int kLines = 300, kMost = 66;
    Area a(area(lines(kLines)));
    a.click(200, kPitch / 2);
    a.type("``");
    const float plain = a.c.state.value("high", 0.0f);
    int before = a.asked();
    a.c.character(L'`', a.now += 1);
    ooidget::Frame f = a.frame();
    CHECK(a.asked() - before <= kMost);
    CHECK(f.animating);
    for (int i = 0; i < 10; ++i) {
        const int at = a.asked();
        a.frame();
        CHECK(a.asked() - at <= kMost);
    }
    CHECK(a.asked() - before == kLines + 1);   // (all of them, once)
    const float fenced = a.c.state.value("high", 0.0f);
    CHECK(fenced < plain);   // (code's lines are shorter: the whole text in it)
    before = a.asked();
    a.key(kBackspace);
    CHECK(a.asked() - before <= 1);
    CHECK(a.c.state.value("high", 0.0f) == Approx(plain));
    before = a.asked();
    a.type("`");
    CHECK(a.asked() - before <= 1);
    CHECK(a.c.state.value("high", 0.0f) == Approx(fenced));
}

TEST_CASE("decorate: not edited, frames are asked for until a long state change has reached the end", "[core][decorate]")
{
    Area a(area(lines(200)));
    CHECK_FALSE(a.frame().animating);
    const float plain = a.c.state.value("high", 0.0f);
    a.c.applyPatch({ { "t", "```" + lines(200) } });
    CHECK(a.frame().animating);
    int frames = 0;
    while (a.frame().animating && ++frames < 20) {}
    CHECK(frames < 10);
    CHECK(a.c.state.value("high", 0.0f) < plain);
}

namespace {
// two inputs on one node, the first decorated, the second plain or decorated too, each with its own text and height
json twoInputs(const std::string& first, bool secondDecorated)
{
    json d = area(first);
    json second = d["layers"][0];
    second["box"] = { 0, 300, 400, 100 };
    second["runs"][0]["text"] = "s.u";
    second["input"]["value"] = "s.u";
    second["input"]["commit"] = "({ u: v })";
    second["input"]["contentHeight"] = "other";
    if (!secondDecorated) second["input"].erase("decorate");
    d["size"] = { 400, 400 };
    d["state"]["u"] = "second";
    d["state"]["other"] = 0;
    d["layers"].push_back(second);
    return d;
}
}

TEST_CASE("decorate: a state change is carried to the end whatever other inputs its part has, its drawing kept between frames", "[core][decorate]")
{
    for (const bool secondDecorated : { true, false }) {
        INFO("second decorated: " << secondDecorated);
        constexpr int kLines = 200;
        Area a(twoInputs(lines(kLines), secondDecorated));
        a.c.retain = true;
        a.frame();
        a.frame();
        const int before = a.asked();
        a.c.applyPatch({ { "t", "```" + lines(kLines) } });
        int frames = 0;
        while (a.frame().animating && ++frames < 20) {}
        CHECK(frames < 10);
        CHECK(a.asked() - before == kLines + 1);
        const float code = 10 * 1.35f;
        CHECK(a.c.state.value("high", 0.0f) == Approx((kLines + 1) * code + 12));
        // (and what is drawn is the end's: every glyph of the first input's in the code's face)
        a.frame();
        const auto r = a.runsAt(0);
        REQUIRE_FALSE(r.glyphs.empty());
        for (const auto& g : r.glyphs) CHECK(g.size == 10);
    }
}

TEST_CASE("decorate: while the button is held down, a state change waits; let go, it goes on", "[core][decorate]")
{
    for (const bool editing : { true, false }) {
        INFO("editing: " << editing);
        constexpr int kLines = 300;
        Area a(area(lines(kLines)));
        if (editing) {
            a.click(200, kPitch / 2);
            a.type("```");
        } else {
            a.c.applyPatch({ { "t", "```" + lines(kLines) } });
            a.frame();
        }
        a.now += 500;
        a.c.pointerDown(30, 100, a.now);
        const int held = a.asked();
        const float high = a.c.state.value("high", 0.0f);
        for (int i = 0; i < 4; ++i) a.frame();
        CHECK(a.asked() <= held + (editing ? 1 : 0));   // (the press itself places the caret: no paragraph further)
        CHECK(a.c.state.value("high", 0.0f) == high);
        a.c.pointerUp(30, 100, a.now += 1);
        for (int i = 0; i < 12; ++i) a.frame();
        CHECK(a.asked() >= kLines);
    }
}

TEST_CASE("decorate: the caret in view stays in view while a state change moves the lines above it", "[core][decorate]")
{
    constexpr int kLines = 300;
    Area a(area(lines(kLines), "({ spans: state || text === 'big' ? [{ from: 0, to: text.length, style: { size: 30 } }] : [], state: state || text === 'big' })"));
    a.click(200, kPitch / 2);
    a.type("big");
    a.key(kEnd, false, true);
    for (int i = 0; i < 12; ++i) a.frame();
    CHECK(a.lines().back() == "line 299");
    for (const auto& g : a.runs().glyphs)
        if (g.ch == L'9') CHECK(g.baseline <= 300);
}

TEST_CASE("decorate: a paragraph's spans are capped, and where too many lie on one another the last count", "[core][decorate]")
{
    Area many(area(std::string(100, 'a'), "Array.from({ length: 20000 }, (_, i) => ({ from: i % 99, to: i % 99 + 1, style: { size: 12 } }))"));
    CHECK(many.c.error.find("spans") != std::string::npos);
    Area deep(area(std::string(2000, 'a'), "Array.from({ length: 1000 }, (_, i) => ({ from: i, to: 2000 - i, style: { weight: 1 + i % 900 } }))"));
    CHECK(deep.c.error.find("over one another") != std::string::npos);
    const auto r = deep.runs();
    REQUIRE_FALSE(r.glyphs.empty());
}

TEST_CASE("decorate: looks no paragraph uses any more are dropped", "[core][decorate]")
{
    Area a(area("", "[{ from: 0, to: text.length, style: { color: '#' + (0x100000 + text.length).toString(16) } }]"));
    a.click(200, kPitch / 2);
    for (int i = 0; i < 300; ++i) a.type("a");
    const auto r = a.runs();
    CHECK(r.styles.size() < 100);
    REQUIRE_FALSE(r.glyphs.empty());
    CHECK(r.glyphs.back().ink == 0x100000 + 300);
}
