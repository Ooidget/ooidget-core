// Text selection (layers.md's "Text selection"): selectable text and runs layers hit through their laid-out lines - the
// authoring tool's caret stops -, a drag across them in drawing order, a word and a layer by clicks, Shift to extend, Ctrl+A and
// Ctrl+C, the clear rules, the highlight under the glyphs, auto-scroll; and the context menu the core draws over it.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "Core.h"
#include "SvgWrite.h"
#include <functional>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

using json = nlohmann::json;
using ooidget::Core;

namespace {
const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };

// every glyph 10 across (its ink 1 to 9), a line's ascent and height its size: at 12, lines 16.2 apart
struct Fixed final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return { 1, 9, 10 }; }
};
constexpr int kA = 0x41, kC = 0x43, kEscape = 0x1B, kDown = 0x28, kUp = 0x26, kEnter = 0x0D, kF10 = 0x79;
constexpr float kPitch = 12 * 1.35f;
// (a line of runs in the middle of a box 20 high: its capitals centred - its baseline at (20 + 8.4) / 2 -, its line box
// centred in its pitch: the pitch's top)
constexpr float kLineTop = (20 + 12 * .7f) / 2 - 12 - (kPitch - 12) / 2;
const std::string kText = "0";   // (the page's text instance: its root's first child)

// (a selectable text layer in a box)
json text(const std::string& t, float x, float y, float w, float h, json more = json::object())
{
    json l = { { "text", "'" + t + "'" }, { "box", { x, y, w, h } }, { "selectable", true } };
    for (const auto& [k, v] : more.items()) l[k] = v;
    return l;
}
// A page: its root counts the presses, clicks and context events its parts pass up to it, and holds one child, "text",
// its state the root's, whose layers are selectable - by default "hello world" at the top and "second line here" 40 below
// it, 200 x 100. more: "layers" the child's, "entry" over the child's entry, the rest the root's
struct Page { json root, text; };
Page page(json more = json::object())
{
    const json size = more.value("size", json{ 200, 100 });
    Page p;
    p.text = { { "size", size }, { "layers", more.value("layers", json::array({ text("hello world", 0, 0, 200, 20), text("second line here", 0, 40, 200, 20) })) } };
    json entry = { { "use", "text" }, { "bind", "*" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", size[0] }, { "h", size[1] } } } };
    const json over = more.value("entry", json::object());   // (held: items() of a temporary dangles)
    for (const auto& [k, v] : over.items()) entry[k] = v;
    p.root = { { "size", size },
               { "state", json::object() },
               { "interaction",
                 "({ press(s) { return { presses: (s.presses || 0) + 1 } }, click(s) { return { clicks: (s.clicks || 0) + 1 } }, context(s) { return { contexts: (s.contexts || 0) + 1 } } })" },
               { "children", json::array({ entry }) },
               { "layers", json::array() } };
    for (const auto& [k, v] : more.items())
        if (k != "layers" && k != "entry") p.root[k] = v;
    return p;
}

struct Reader {
    Fixed m;
    Core c;
    json def, textDef;
    Core::Resolve more;
    Core::Resolve resolve = [this](const std::string& n) -> const json* { return n == "text" ? &textDef : more(n); };
    float w, h;   // (the window: the page's own size)
    double now = 0;
    std::string clip;
    explicit Reader(Page p, Core::Resolve r = none, ooidget::TextMeasure* measure = nullptr)
        : def(std::move(p.root)), textDef(std::move(p.text)), more(std::move(r)), w(def["size"][0].get<float>()), h(def["size"][1].get<float>())
    {
        c.measure = measure ? measure : &m;   // (another face's widths: given before the first frame measures anything)
        c.fillArea = true;
        c.clipboardSet = [this](const std::string& s) { clip = s; };
        frame();
    }
    ooidget::Frame frame() { return c.frame(def, { 0, 0, w, h }, resolve, 1, 1, now += 16); }
    json list() { return ooidget::toJson(frame()); }
    void down(float x, float y) { c.pointerDown(x, y, now += 1); }
    void move(float x, float y) { c.pointerMove(x, y, now += 1); }
    void up(float x, float y)
    {
        c.pointerUp(x, y, now += 1);
        frame();
    }
    void click(float x, float y)
    {
        down(x, y);
        up(x, y);
    }
    void drag(float x0, float y0, float x1, float y1)
    {
        now += 1000;   // (no double click with what came before)
        down(x0, y0);
        move(x1, y1);
        up(x1, y1);
    }
    bool key(int vk, bool shift = false, bool ctrl = false, bool meta = false)
    {
        const bool r = c.key(ooidget::KeyEvent{ vk, {}, {}, shift, ctrl, false, meta }, now += 1);
        frame();
        return r;
    }
    int count(const char* k) const { return c.state.value(k, 0); }
    json point(size_t layer, uint32_t offset, const std::string& path = kText) const { return { { "path", path }, { "layer", layer }, { "offset", offset } }; }
};

// (the runs ops of a draw list, its groups' included, in order)
void runsIn(const json& ops, std::vector<json>& out)
{
    for (const auto& op : ops) {
        if (op["op"] == "runs") out.push_back(op);
        if (op["op"] == "group" && op.value("path", std::string()) != "#menu") runsIn(op["ops"], out);
    }
}
// (the runs ops of a frame as drawn, its groups' included, in order)
void drawnRuns(const ooidget::DrawNode& n, std::vector<ooidget::RunsOp>& out)
{
    const auto take = [&](const ooidget::DrawSegments& segs) {
        for (const auto& s : segs)
            if (s.ops)
                for (const auto& op : *s.ops)
                    if (const auto* r = std::get_if<ooidget::RunsOp>(&op.as)) out.push_back(*r);
    };
    if (n.body) take(*n.body);
    take(n.text);
    for (const auto& k : n.kids) drawnRuns(k, out);
}
std::vector<ooidget::RunsOp> drawnRuns(const ooidget::Frame& f)
{
    std::vector<ooidget::RunsOp> out;
    for (const auto& n : f.roots) drawnRuns(n, out);
    return out;
}
std::vector<json> runsOps(const json& list)
{
    std::vector<json> out;
    runsIn(list["ops"], out);
    return out;
}
// (h: ink 3 to 9 of an advance of 10; i: 1 to 6 of 8 - side bearings uneven: a line of runs is aligned by its ink, its
// first glyph's left bearing and its last's right one left out; a text by its advances)
struct Uneven final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view g, float, bool) override { return g[0] == L'h' ? Ink{ 3, 9, 10 } : Ink{ 1, 6, 8 }; }
};
const json kWide = { { "size", { 400, 200 } } };   // (room for the menu: 222 wide here, its labels 10 a glyph)
}

TEST_CASE("selection: an empty layer of no runs at the selection's focus: the keyboard's menu opens at its box", "[core][selection]")
{
    const json none = { { "runs", json::array() }, { "box", { 0, 40, 200, 20 } }, { "selectable", true } };
    Reader r(page({ { "layers", json::array({ text("hello", 0, 0, 200, 20), none }) } }));
    r.c.select({ { "anchor", { { "path", kText }, { "layer", 0u }, { "offset", 0u } } }, { "focus", { { "path", kText }, { "layer", 1u }, { "offset", 0u } } } });
    r.frame();
    r.c.key(ooidget::KeyEvent{ 0x79, "F10", "F10", true, false, false, false }, 100);
    r.frame();
    const json menu = r.c.contextMenuShown();
    REQUIRE(menu.is_object());
    CHECK(r.c.selectionText() == "hello");
}

TEST_CASE("selection: a drag selects from the press to the pointer, at the authoring tool's caret stops; the press is held back from the parts", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 61, 8);   // (x 21: nearest the stop at 20, before "l"; 61: at 60, before "w")
    CHECK(r.c.selection() == json{ { "anchor", r.point(0, 2) }, { "focus", r.point(0, 6) } });
    CHECK(r.c.selectionText() == "llo ");
    CHECK(r.count("presses") == 0);   // (a press that starts a selection is not the parts')
    CHECK(r.count("clicks") == 0);
    CHECK(r.key(kC, false, true));
    CHECK(r.clip == "llo ");
    r.drag(61, 8, 21, 8);   // (backwards: the same text)
    CHECK(r.c.selection()["anchor"] == r.point(0, 6));
    CHECK(r.c.selectionText() == "llo ");
    CHECK(r.c.cursor() == "text");   // (over selectable text: an I-beam)
}

TEST_CASE("selection: a plain click selects nothing, clears what was, and reaches the parts' press and click", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 61, 8);
    r.now += 1000;
    r.click(21, 8);
    CHECK(r.c.selection().is_null());
    CHECK(r.count("presses") == 1);
    CHECK(r.count("clicks") == 1);
}

TEST_CASE("selection: a double click selects the word, a triple click the layer, as the authoring tool's double click finds a word", "[core][selection]")
{
    Reader r(page());
    r.now += 1000;
    r.click(71, 8);   // (in "world")
    r.click(71, 8);
    CHECK(r.c.selectionText() == "world");
    CHECK(r.count("clicks") == 1);   // (the first click was a plain one; the second selects)
    r.click(71, 8);
    CHECK(r.c.selectionText() == "hello world");
    CHECK(r.c.selection()["focus"] == r.point(0, 11));
}

TEST_CASE("selection: Shift and a press extend it from its anchor", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 61, 8);
    r.now += 1000;
    r.c.setModifiers(true, false);
    r.click(91, 48);   // (in the second layer, before "n")
    r.c.setModifiers(false, false);
    CHECK(r.c.selection() == json{ { "anchor", r.point(0, 2) }, { "focus", r.point(1, 9) } });
    CHECK(r.c.selectionText() == "llo world\n\nsecond li");
}

TEST_CASE("selection: a drag across layers follows their drawing order; between them, the end of the one above", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 31, 48);
    CHECK(r.c.selectionText() == "llo world\n\nsec");
    r.drag(21, 8, 150, 30);   // (between the two: the first's end)
    CHECK(r.c.selection()["focus"] == r.point(0, 11));
    CHECK(r.c.selectionText() == "llo world");
    r.drag(31, 48, 5, -20);   // (above them all: the first's start)
    CHECK(r.c.selectionText() == "hello world\n\nsec");
}

TEST_CASE("selection: Ctrl or Command with A selects all the root's selectable text, C copies it; Escape clears", "[core][selection]")
{
    Reader r(page());
    CHECK(r.key(kA, false, true));
    CHECK(r.c.selection() == json{ { "anchor", r.point(0, 0) }, { "focus", r.point(1, 16) } });
    CHECK(r.key(kC, false, false, true));
    CHECK(r.clip == "hello world\n\nsecond line here");
    CHECK(r.key(kEscape));
    CHECK(r.c.selection().is_null());
    CHECK_FALSE(r.key(kC, false, true));   // (nothing selected: nothing copied, the key not taken)
    CHECK(r.c.editCommand("selectAll", r.now += 1));   // (the host's Edit menu, nothing edited)
    r.clip.clear();
    CHECK(r.c.editCommand("copy", r.now += 1));
    CHECK(r.clip == "hello world\n\nsecond line here");
}

TEST_CASE("selection: computed runs (runsExpr) bring their own texts, as many as computed; selected and copied as written", "[core][selection]")
{
    // (a page's block: its lines broken by its author, each run its own style - the count the state's, not the definition's)
    const json runs = { { "runs", json::array() },
                        { "runsExpr", "s.parts.map((t, i) => ({ text: t, weight: i % 2 ? 700 : 400 }))" },
                        { "boxExpr", "[10, 0, 190, 60]" },   // (a runs layer's computed box, as a text's)
                        { "align", "left" },
                        { "selectable", true } };
    Page p = page({ { "layers", json::array({ runs }) }, { "state", { { "parts", { "hello ", "bold", " world\nnext", " line" } } } } });
    Reader r(p);
    const auto drawn = drawnRuns(r.frame());
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].texts.size() == 4);
    CHECK(drawn[0].lines.size() == 2);   // (only its line feed breaks it)
    CHECK(drawn[0].lines[0].x == Catch::Approx(10));
    CHECK(r.key(kA, false, true));
    CHECK(r.key(kC, false, true));
    CHECK(r.clip == "hello bold world\nnext line");
}

TEST_CASE("selection: breaks given by the layer are its lines, soft - copied as written -, and hang continues them past the paragraph's indentation", "[core][selection]")
{
    // (units: 4 spaces, "ab" 4-5, a space, "cd" 7-8, a space, "ef" 10-11; then a line feed and "xy" - not hung)
    const json t = text("    ab cd ef\nxy", 0, 0, 200, 80, { { "breaks", { 7, 10 } }, { "hang", 20 } });
    Reader r(page({ { "layers", json::array({ t }) } }));
    const auto drawn = drawnRuns(r.frame());
    REQUIRE(drawn.size() == 1);
    REQUIRE(drawn[0].lines.size() == 4);
    CHECK(drawn[0].lines[0].x == Catch::Approx(0));
    CHECK(drawn[0].lines[1].x == Catch::Approx(20 + 40));   // (the hang past its four spaces)
    CHECK(drawn[0].lines[1].start == 7);
    CHECK(drawn[0].lines[2].x == Catch::Approx(60));
    CHECK(drawn[0].lines[3].x == Catch::Approx(0));   // (after a line feed: a paragraph of its own)
    CHECK(r.key(kA, false, true));
    CHECK(r.key(kC, false, true));
    CHECK(r.clip == "    ab cd ef\nxy");
    // (hit where drawn: the hung line's first glyph, c, is at 60)
    r.drag(61, kPitch * 1.5f, 79, kPitch * 1.5f);
    CHECK(r.c.selectionText() == "cd");
}

TEST_CASE("selection: a paragraph's first line in by indent; tabs to stops tabSize spaces apart, drawing nothing, copied as tabs", "[core][selection]")
{
    // (every glyph 10, the stops 40 apart from the paragraph's start: the tab after "a" - at 10 - goes to 40, the one
    //  after "cd" - at 80 - to 120; a line broken before "cd"; "e" the second paragraph's first line, in too)
    const json t = text("a\tb cd\tx\ne", 0, 0, 300, 80, { { "breaks", { 4 } }, { "indent", 15 }, { "tabSize", 4 }, { "align", "left" } });
    Reader r(page({ { "layers", json::array({ t }) } }));
    const auto drawn = drawnRuns(r.frame());
    REQUIRE(drawn.size() == 1);
    REQUIRE(drawn[0].lines.size() == 3);
    CHECK(drawn[0].lines[0].x == Catch::Approx(15));   // (the first line in by its indent)
    CHECK(drawn[0].lines[1].x == Catch::Approx(0));   // (a continuing line: no hang given)
    CHECK(drawn[0].lines[2].x == Catch::Approx(15));   // (a paragraph's first, after a line feed)
    std::vector<std::pair<wchar_t, float>> glyphs;
    for (const auto& g : drawn[0].glyphs) glyphs.push_back({ g.ch, g.at.x });
    CHECK(std::none_of(glyphs.begin(), glyphs.end(), [](const auto& g) { return g.first == L'\t'; }));   // (a tab draws nothing)
    const auto at = [&](wchar_t ch) {
        for (const auto& g : glyphs)
            if (g.first == ch) return g.second;
        return -1.f;
    };
    CHECK(at(L'b') == Catch::Approx(15 + 40));   // ("a", then the tab to the first stop)
    CHECK(at(L'x') == Catch::Approx(120 - 60));   // (at the paragraph's 120; its line starts at "c", the paragraph's 60)
    CHECK(r.key(kA, false, true));
    CHECK(r.key(kC, false, true));
    CHECK(r.clip == "a\tb cd\tx\ne");
}

// (a face whose bold is wider: 12 a glyph at weight 600 or more, as a run's "weight" styles it, else 10)
struct Weighted final : ooidget::TextMeasure {
    int weight = 0;
    void style(const json* l) override { weight = l && l->contains("weight") ? (*l)["weight"].get<int>() : 0; }
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return weight >= 600 ? Ink{ 1, 11, 12 } : Ink{ 1, 9, 10 }; }
};

TEST_CASE("selection: a script's measure takes a weight, and measures as a runs layer at that weight is laid out", "[core][selection]")
{
    Weighted w;
    const json runs = { { "runs", json::array() },
                        { "runsExpr", "[{ text: measure('ab', 10, 'F', 700) + ',' + measure('ab', 10, 'F') + ',' + measure('ab', 10, 'F', 400) }]" },
                        { "selectable", true } };
    Reader r(page({ { "layers", json::array({ runs }) } }), none, &w);
    const auto drawn = drawnRuns(r.frame());
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].texts[0] == "24,20,20");
    // (a bold run of the same text: its glyphs 12 apart, as measured)
    const json bold = { { "runs", json::array({ { { "text", "'ab'" }, { "weight", 700 } } }) }, { "selectable", true }, { "align", "left" } };
    Reader b(page({ { "layers", json::array({ bold }) } }), none, &w);
    const auto glyphs = drawnRuns(b.frame())[0].glyphs;
    REQUIRE(glyphs.size() == 2);
    CHECK(glyphs[1].at.x - glyphs[0].at.x == Catch::Approx(12));
}

TEST_CASE("selection: set by the host as selection() gives it, checked by the next frame; null clears it and its menu", "[core][selection]")
{
    Reader r(page());
    r.c.select({ { "anchor", r.point(0, 6) }, { "focus", r.point(1, 6) } });
    r.frame();
    CHECK(r.c.selection() == json{ { "anchor", r.point(0, 6) }, { "focus", r.point(1, 6) } });
    CHECK(r.c.selectionText() == "world\n\nsecond");
    r.c.contextMenu(75, 10, r.now += 1);   // (on "world": the selection's)
    r.frame();
    CHECK_FALSE(r.c.contextMenuShown().is_null());
    CHECK_FALSE(r.c.selection().is_null());
    r.c.select(nullptr);
    r.frame();
    CHECK(r.c.selection().is_null());
    CHECK(r.c.contextMenuShown().is_null());
    r.c.select({ { "anchor", r.point(0, 0, "9") }, { "focus", r.point(0, 2, "9") } });   // (no such instance: dropped by the frame)
    r.frame();
    CHECK(r.c.selection().is_null());
    CHECK_THROWS(r.c.select(json{ { "anchor", 1 } }));
}

TEST_CASE("selection: a press where no selectable text is clears it, and goes to the parts", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 61, 8);
    r.now += 1000;
    r.click(100, 90);
    CHECK(r.c.selection().is_null());
    CHECK(r.count("presses") == 1);
    CHECK(r.c.cursor().empty());
}

TEST_CASE("selection: dropped by the frame that stops drawing its layer, the highlight with it, whatever is asked or not", "[core][selection]")
{
    Reader r(page({ { "state", { { "on", true } } }, { "layers", json::array({ text("hello world", 0, 0, 200, 20, { { "when", "s.on" } }), text("second line here", 0, 40, 200, 20) }) } }));
    r.drag(21, 8, 31, 48);
    REQUIRE(r.c.selection().is_object());
    r.c.applyPatch({ { "on", false } });
    const json list = r.list();
    CHECK(r.c.selection().is_null());   // (nothing asked since: the frame dropped it)
    for (const json& op : runsOps(list)) CHECK_FALSE(op.contains("fills"));
}

TEST_CASE("selection: a selectable runs layer is aligned as it is without selectable, centred by default", "[core][selection]")
{
    const json hi = { { "runs", json::array({ { { "text", "'hi'" } } }) }, { "box", { 0, 0, 200, 20 } } };
    json selectable = hi;
    selectable["selectable"] = true;
    Reader plain(page({ { "layers", json::array({ hi }) } })), sel(page({ { "layers", json::array({ selectable }) } }));
    const json a = runsOps(plain.list())[0], b = runsOps(sel.list())[0];
    CHECK(a["align"] == "center");
    CHECK(b["align"] == "center");
    CHECK(b["valign"] == "middle");
    CHECK(b["lines"][0]["x"] == 90);   // (its 20 centred in 200)
    const auto ga = drawnRuns(plain.frame())[0].glyphs, gb = drawnRuns(sel.frame())[0].glyphs;   // (each glyph where it was: across and down)
    REQUIRE(ga.size() == gb.size());
    for (size_t i = 0; i < ga.size(); ++i) {
        CHECK(gb[i].at.x == Catch::Approx(ga[i].at.x));
        CHECK(gb[i].at.y == Catch::Approx(ga[i].at.y));
        CHECK(gb[i].baseline == Catch::Approx(ga[i].baseline));
    }
    json left = selectable;
    left["align"] = "left";
    Reader own(page({ { "layers", json::array({ left }) } }));
    CHECK(runsOps(own.list())[0]["lines"][0]["x"] == -1);   // (its ink at the left: its first glyph's left bearing, 1, past the box's edge, as a line of runs)
}

TEST_CASE("selection: a selectable runs line is placed by its glyphs' ink, as without selectable, their side bearings uneven", "[core][selection]")
{
    Uneven uneven;
    for (const char* align : { "center", "left", "right" }) {
        const json hih = { { "runs", json::array({ { { "text", "'hih'" } } }) }, { "box", { 0, 0, 200, 20 } }, { "align", align } };
        json selectable = hih;
        selectable["selectable"] = true;
        Reader plain(page({ { "layers", json::array({ hih }) } }), none, &uneven), sel(page({ { "layers", json::array({ selectable }) } }), none, &uneven);
        const auto ga = drawnRuns(plain.frame())[0].glyphs, gb = drawnRuns(sel.frame())[0].glyphs;
        REQUIRE(ga.size() == gb.size());
        for (size_t i = 0; i < ga.size(); ++i) {
            INFO(align << " glyph " << i);
            CHECK(gb[i].at.x == Catch::Approx(ga[i].at.x));
        }
    }
}

TEST_CASE("selection: alignBy - a selectable text is placed by its advances, as a text is; a line of runs by its ink, or its advances when it says", "[core][selection]")
{
    // ("hih" in 200: by its advances, 28 wide, from 86; by its ink, 3 to 27, so from 85)
    Uneven uneven;
    const json runs = { { "runs", json::array({ { { "text", "'hih'" } } }) }, { "box", { 0, 0, 200, 20 } }, { "align", "center" }, { "selectable", true } };
    json byAdvance = runs;
    byAdvance["alignBy"] = "advance";
    const json textLayer = text("hih", 0, 0, 200, 20, { { "align", "center" } });
    const auto x = [&](const json& layer) {
        Reader r(page({ { "layers", json::array({ layer }) } }), none, &uneven);
        return runsOps(r.list())[0]["lines"][0]["x"].get<float>();
    };
    CHECK(x(textLayer) == 86);
    CHECK(x(byAdvance) == 86);
    CHECK(x(runs) == 85);
}

TEST_CASE("selection: a soft hyphen on an unbroken line of runs is drawn nowhere, with selectable or without", "[core][selection]")
{
    const json coop = { { "runs", json::array({ { { "text", "'co\u00adop'" } } }) }, { "box", { 0, 0, 200, 20 } } };
    json selectable = coop;
    selectable["selectable"] = true;
    Reader plain(page({ { "layers", json::array({ coop }) } })), sel(page({ { "layers", json::array({ selectable }) } }));
    const auto ga = drawnRuns(plain.frame())[0].glyphs, gb = drawnRuns(sel.frame())[0].glyphs;
    CHECK(ga.size() == 4);   // (c, o, o, p: the soft hyphen neither drawn nor moving what follows it)
    REQUIRE(gb.size() == ga.size());
    for (size_t i = 0; i < ga.size(); ++i) {
        CHECK(gb[i].ch == ga[i].ch);
        CHECK(gb[i].at.x == Catch::Approx(ga[i].at.x));
    }
}

TEST_CASE("selection: a control's text is the control's: its press, double click and drag reach its handlers, nothing selected", "[core][selection]")
{
    const json button = { { "size", { 200, 20 } },
                          { "interaction", "({ dblclick(s) { return { $cmd: 'twice' } }, drag(s) { return { $cmd: 'dragged' } } })" },
                          { "layers", json::array({ text("press me", 0, 0, 200, 20) }) } };
    Page p = page();
    p.root["children"].push_back({ { "use", "button" }, { "frame", { { "l", 0 }, { "t", 70 }, { "w", 200 }, { "h", 20 } } } });
    Reader r(p, [&](const std::string& n) -> const json* { return n == "button" ? &button : nullptr; });
    r.drag(11, 78, 61, 78);
    CHECK(r.c.selection().is_null());
    r.now += 1000;
    r.click(31, 78);
    r.click(31, 78);
    CHECK(r.c.selection().is_null());
    CHECK(json(r.c.takeCommands()) ==
          json::array({ { { "method", "dragged" }, { "params", json::object() }, { "from", "1" } }, { { "method", "twice" }, { "params", json::object() }, { "from", "1" } } }));
    CHECK(r.c.cursor().empty());
}

TEST_CASE("selection: a justified line is hit where its glyphs are drawn, each space widened by its delta", "[core][selection]")
{
    // (100 wide: "aa bb cc" is 80, justified to 100 - its two spaces 10 wider each; "c" of "cc" at 60 + 20)
    Reader r(page({ { "layers", json::array({ text("aa bb cc dd ee ff", 0, 0, 100, 40, { { "align", "justify" } }) }) } }));
    r.drag(1, 8, 79, 8);
    CHECK(r.c.selection()["focus"] == r.point(0, 6));   // (without the delta: 8, the stop drawn at 80 being 100)
    CHECK(r.c.selectionText() == "aa bb ");
    r.drag(1, 8, 36, 8 + kPitch);   // (the second line, not justified: after the first "e", at 40)
    CHECK(r.c.selectionText() == "aa bb cc dd e");
}

TEST_CASE("selection: a wrapped text breaks at its box; a soft hyphen is not copied, broken at or not", "[core][selection]")
{
    // (35 wide: "xx­yy" breaks at its soft hyphen - "xx-" is 30 -, its second line "yy")
    Reader r(page({ { "layers", json::array({ text("xx\xC2\xADyy zz", 0, 0, 35, 60, { { "wrap", true } }) }) } }));
    CHECK(r.key(kA, false, true));
    CHECK(r.c.selectionText() == "xxyy zz");
    const auto ops = runsOps(r.list());
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["lines"].size() == 3);
    r.drag(1, 8, 15, 8 + kPitch);   // (from the start to after the first "y", on the second line)
    CHECK(r.c.selectionText() == "xxy");
    Reader one(page({ { "layers", json::array({ text("xx\xC2\xADyy zz", 0, 0, 200, 20) }) } }));   // (not wrapped: one line, the hyphen not shown)
    CHECK(one.key(kA, false, true));
    CHECK(one.c.selectionText() == "xxyy zz");
    CHECK(runsOps(one.list())[0]["lines"].size() == 1);
}

TEST_CASE("selection: the highlight is a fill per line under the glyphs, in the selection token's colour; gone when cleared", "[core][selection]")
{
    Reader r(page());
    r.drag(21, 8, 31, 48);
    auto ops = runsOps(r.list());
    REQUIRE(ops.size() == 2);
    REQUIRE(ops[0]["fills"].size() == 1);
    CHECK(ops[0]["fills"][0]["rect"][0].get<float>() == Catch::Approx(20));
    CHECK(ops[0]["fills"][0]["rect"][2].get<float>() == Catch::Approx(90));   // (to its line's end: "llo world")
    CHECK(ops[0]["fills"][0]["rect"][3].get<float>() == Catch::Approx(kPitch));
    CHECK(ops[0]["fills"][0]["color"] == "#3d7bd9");
    CHECK(ops[0]["fills"][0]["alpha"].get<float>() == Catch::Approx(.35));
    CHECK(ops[1]["fills"][0]["rect"][1].get<float>() == Catch::Approx(40 + kLineTop));   // (its line where it is drawn without selectable)
    CHECK(ops[1]["fills"][0]["rect"][2] == 30);
    r.c.tokens["selection"] = "#ff000080";
    ops = runsOps(r.list());
    CHECK(ops[1]["fills"][0]["color"] == "#ff0000");
    CHECK(ops[1]["fills"][0]["alpha"].get<float>() == Catch::Approx(128 / 255.).margin(1e-3));
    r.key(kEscape);
    for (const json& op : runsOps(r.list())) CHECK_FALSE(op.contains("fills"));   // (its instance drawn again, not reused as it was)

    Reader grey(page());   // (text kept in the pictures with the rest: its layers' kept runs drawn again as the highlight changes)
    grey.c.clearText = false;
    grey.list();
    grey.drag(21, 8, 61, 8);
    REQUIRE(runsOps(grey.list())[0].contains("fills"));
    grey.drag(21, 8, 81, 8);
    CHECK(runsOps(grey.list())[0]["fills"][0]["rect"][2] == 60);
    grey.key(kEscape);
    for (const json& op : runsOps(grey.list())) CHECK_FALSE(op.contains("fills"));
}

TEST_CASE("selection: a drag past a scroller's edge scrolls it, and selects the text that comes under the pointer", "[core][selection][scroll]")
{
    const json block = { { "size", { 200, 40 } }, { "layers", json::array({ text("line", 0, 0, 200, 20) }) } };
    const json root = { { "size", { 200, 100 } },
                        { "state", { { "top", 0 }, { "rows", json::array({ 0, 1, 2, 3, 4 }) } } },
                        { "clip", true },
                        { "scroll", { { "y", "s.top" } } },
                        { "wheelScroll", { { "y", "top" } } },
                        { "layout", { { "dir", "column" } } },
                        { "children", json::array({ { { "use", "block" }, { "each", "rows" }, { "basis", 40 } } }) },
                        { "layers", json::array() } };
    Reader r(Page{ root, json::object() }, [&](const std::string& n) -> const json* { return n == "block" ? &block : nullptr; });
    r.now += 1000;
    r.down(11, 8);
    r.move(11, 130);   // (30 past its bottom: scrolled 30)
    CHECK(r.c.state["top"].get<double>() == Catch::Approx(30));
    r.frame();
    r.move(21, 95);   // (now over the fourth block's text, scrolled into sight)
    r.up(21, 95);
    std::string under;
    REQUIRE(r.c.hit(21, 95, under));
    CHECK(r.c.selection()["focus"]["path"] == under);
    CHECK(r.c.selection()["focus"]["offset"] == 2);
    CHECK(r.c.selectionText() == "ine\n\nline\n\nline\n\nli");
}

TEST_CASE("selection: an edited field keeps its own selection; a press on it drops the text's, and its keys are the authoring tool's", "[core][selection]")
{
    const json field = { { "size", { 200, 20 } },
                         { "focusable", true },
                         { "state", { { "t", "abc" } } },
                         { "layers", json::array({ text("x", 0, 0, 200, 20, { { "input", { { "text", true }, { "value", "s.t" }, { "commit", "({ t: v })" } } } }) }) } };
    Page p = page();
    p.root["children"].push_back({ { "use", "field" }, { "frame", { { "l", 0 }, { "t", 70 }, { "w", 200 }, { "h", 20 } } } });
    Reader r(p, [&](const std::string& n) -> const json* { return n == "field" ? &field : nullptr; });
    r.drag(21, 8, 61, 8);
    REQUIRE(r.c.selection().is_object());
    r.now += 1000;
    r.click(50, 80);   // (the field: "selectable" on an input is ignored)
    CHECK(r.c.selection().is_null());
    REQUIRE(r.c.editing());
    r.key(kA, false, true);   // (the authoring tool's select all)
    r.key(kC, false, true);
    CHECK(r.clip == "abc");
    CHECK(r.c.selection().is_null());
}

TEST_CASE("selection menu: a right-click on the selection opens Copy and Select All, drawn over everything; Copy copies", "[core][selection][menu]")
{
    Reader r(page(kWide));
    r.drag(21, 8, 61, 8);
    REQUIRE(r.c.contextMenu(41, 8, r.now += 1));
    const json m = r.c.contextMenuShown();
    REQUIRE(m["items"].size() == 3);
    CHECK(m["items"][0] == json{ { "label", "Copy" }, { "shortcut", "Ctrl+C" }, { "command", "copy" }, { "enabled", true } });
    CHECK(m["items"][1] == json{ { "separator", true } });
    CHECK(m["items"][2]["label"] == "Select All");
    CHECK(m["box"][0] == 41);   // (at the pointer)
    CHECK(m["box"][1] == 8);
    const json ops = r.list()["ops"];
    CHECK(ops.back()["op"] == "group");
    CHECK(ops.back()["path"] == "#menu");
    CHECK(ops.back()["ops"][0]["op"] == "shape");
    CHECK(r.count("contexts") == 0);
    r.key(kDown);
    CHECK(r.c.contextMenuShown()["active"] == 0);
    r.key(kEnter);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.clip == "llo ");
}

TEST_CASE("selection menu: on selectable text outside the selection - or with none - it clears it and offers Select All, Copy disabled; elsewhere a right-click is the parts'",
          "[core][selection][menu]")
{
    Reader r(page(kWide));
    REQUIRE(r.c.contextMenu(41, 8, r.now += 1));
    CHECK(r.c.contextMenuShown()["items"][0]["enabled"] == false);
    r.key(kDown);   // (Copy skipped)
    CHECK(r.c.contextMenuShown()["active"] == 2);
    r.key(kUp);   // (round, Copy skipped again)
    CHECK(r.c.contextMenuShown()["active"] == 2);
    r.key(kEnter);
    CHECK(r.c.selectionText() == "hello world\n\nsecond line here");
    r.c.contextMenu(100, 90, r.now += 1);   // (on no text: the parts' context)
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.count("contexts") == 1);
    r.drag(21, 8, 61, 8);
    REQUIRE(r.c.contextMenu(91, 48, r.now += 1));   // (on text, outside the selection: cleared, the menu without Copy)
    CHECK(r.c.selection().is_null());
    CHECK(r.c.contextMenuShown()["items"][0]["enabled"] == false);
    CHECK(r.count("contexts") == 1);
}

TEST_CASE("selection menu: in a view that asks for it, a right-click selects the word under it; on no word the selection stays", "[core][selection][menu]")
{
    const json items = json::array({ { { "label", "Look up" }, { "command", "lookUp" }, { "needsSelection", true } }, { { "label", "Read" }, { "command", "read" } } });
    Page p = page(kWide);
    p.text["contextSelects"] = "word";
    p.text["contextItems"] = items;
    Reader r(std::move(p));
    r.c.contextMenu(150, 8, r.now += 1);   // (past the line's end: nothing selected, the word's item disabled)
    CHECK(r.c.selection().is_null());
    CHECK(r.c.contextMenuShown()["items"][4]["enabled"] == false);
    CHECK(r.c.contextMenuShown()["items"][5]["enabled"] == true);
    REQUIRE(r.c.contextMenu(81, 8, r.now += 1));   // (on "world")
    CHECK(r.c.selectionText() == "world");
    CHECK(r.c.contextMenuShown()["items"][0]["enabled"] == true);
    CHECK(r.c.contextMenuShown()["items"][4]["enabled"] == true);
    r.move(20, 8);   // (the pointer moving over the menu changes nothing)
    CHECK(r.c.selectionText() == "world");
    r.c.contextMenu(54, 8, r.now += 1);   // (the space between the words: as it was)
    CHECK(r.c.selectionText() == "world");
    r.c.contextMenu(21, 8, r.now += 1);   // (outside the selection, on another word)
    CHECK(r.c.selectionText() == "hello");
    r.key(kEscape);
    r.drag(21, 8, 91, 8);
    const std::string dragged = r.c.selectionText();
    CHECK(dragged.find(' ') != std::string::npos);   // (more than a word)
    r.c.contextMenu(41, 8, r.now += 1);   // (inside it: kept)
    CHECK(r.c.selectionText() == dragged);
    r.c.contextMenu(190, 48, r.now += 1);   // (past a line's end)
    CHECK(r.c.selectionText() == dragged);
}

TEST_CASE("selection menu: a part with textThrough lets a right-click reach the words under it; one without keeps it", "[core][selection][menu]")
{
    const json over = { { "size", { 40, 20 } }, { "interaction", "({ click() { return {} } })" }, { "layers", json::array() } };
    for (const bool through : { true, false }) {
        json link = over;
        if (through) link["textThrough"] = true;
        Page p = page(kWide);
        p.text["contextSelects"] = "word";
        p.text["children"] = json::array({ { { "use", "link" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 60 }, { "h", 20 } } } } });
        Reader r(std::move(p), [&](const std::string& n) -> const json* { return n == "link" ? &link : nullptr; });
        r.c.contextMenu(21, 8, r.now += 1);
        CHECK(r.c.selectionText() == (through ? "hello" : ""));
    }
}

TEST_CASE("selection menu: closed by the frame that its instance leaves the tree in", "[core][selection][menu]")
{
    Reader r(page({ { "size", { 400, 200 } }, { "state", { { "shown", true } } }, { "entry", { { "when", "s.shown" } } } }));
    r.drag(21, 8, 61, 8);
    REQUIRE(r.c.contextMenu(41, 8, r.now += 1));
    r.c.applyPatch({ { "shown", false } });
    const json ops = r.list()["ops"];
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.c.selection().is_null());
    for (const json& op : ops) CHECK(op.value("path", std::string()) != "#menu");
    r.c.applyPatch({ { "shown", true } });   // (nothing selected: the menu closed for its instance alone)
    r.list();
    REQUIRE(r.c.contextMenu(41, 8, r.now += 1));
    r.c.applyPatch({ { "shown", false } });
    r.list();
    CHECK(r.c.contextMenuShown().is_null());
}

TEST_CASE("selection menu: hover highlights, Escape or a press outside closes it; a component's contextItems give commands", "[core][selection][menu]")
{
    Reader r(page({ { "size", { 400, 200 } },
                    { "contextItems", json::array({ { { "label", "Ask the agent" }, { "command", "agent.ask" } }, { { "label", "Off" }, { "command", "off" }, { "enabled", false } } }) } }));
    r.drag(21, 8, 61, 8);
    r.c.contextMenu(30, 5, r.now += 1);
    json m = r.c.contextMenuShown();
    REQUIRE(m["items"].size() == 6);
    CHECK(m["items"][4]["label"] == "Ask the agent");
    CHECK(m["box"][1] == 5);
    const float x = m["box"][0].get<float>() + 20, top = m["box"][1].get<float>();
    r.move(x, top + 5 + 26 + 9 + 26 + 9 + 13);   // (the fifth row: past Copy, a separator, Select All, a separator)
    CHECK(r.c.contextMenuShown()["active"] == 4);
    r.move(x, top + 5 + 26 + 9 + 26 + 9 + 26 + 13);   // (the disabled one: nothing highlighted)
    CHECK(r.c.contextMenuShown()["active"] == -1);
    CHECK(r.c.cursor() == "default");
    r.click(x, top + 5 + 26 + 9 + 26 + 9 + 13);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(json(r.c.takeCommands()) == json::array({ { { "method", "agent.ask" }, { "params", { { "text", "llo " } } }, { "from", kText } } }));
    r.c.contextMenu(30, 5, r.now += 1);
    r.key(kEscape);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.c.selection().is_object());   // (Escape closed the menu, not the selection)
    r.c.contextMenu(30, 5, r.now += 1);
    r.down(390, 190);   // (outside it: closed, nothing pressed)
    r.up(390, 190);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.count("presses") == 0);
    CHECK(r.c.selection().is_object());
    r.c.contextMenu(30, 5, r.now += 1);
    r.key(kA, false, true);   // (a key the menu does not use: it closes, and the key goes on)
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.c.selectionText() == "hello world\n\nsecond line here");
    r.c.contextMenu(30, 5, r.now += 1);
    r.c.wheel(30, 5, -1, r.now += 1);   // (a wheel: closed)
    CHECK(r.c.contextMenuShown().is_null());
}

TEST_CASE("selection menu: items with a swatch, one after another, are one row of dots: a click, the pointer and the arrows take one", "[core][selection][menu]")
{
    json items = json::array();
    for (const char* name : { "yellow", "green", "blue" }) items.push_back({ { "label", name }, { "command", name }, { "swatch", std::string("{dot.") + name + "}" } });
    items.push_back({ { "label", "After" }, { "command", "after" } });
    Reader r(page({ { "size", { 400, 200 } }, { "contextItems", items } }));
    r.c.tokens = { { "dot.yellow", "#ffee00" }, { "dot.green", "#00ee00" }, { "dot.blue", "#0000ee" } };
    r.drag(21, 8, 61, 8);
    REQUIRE(r.c.contextMenu(30, 5, r.now += 1));
    json m = r.c.contextMenuShown();
    REQUIRE(m["items"].size() == 8);   // (Copy, a separator, Select All, a separator, the three, After)
    CHECK(m["items"][4]["swatch"] == "#ffee00");
    const float left = m["box"][0].get<float>(), top = m["box"][1].get<float>(), row = top + 5 + 26 + 9 + 26 + 9;
    CHECK(m["box"][3] == 5 + 26 + 9 + 26 + 9 + 30 + 26 + 5);   // (one row for the three)
    const auto dot = [&](int i) { return left + 15 + 28 * i + 14; };
    r.move(dot(1), row + 15);
    CHECK(r.c.contextMenuShown()["active"] == 5);
    std::string tip;
    ooidget::Rect under;
    REQUIRE(r.c.tooltip(tip, under));   // (a swatch has no words: its label is its tooltip)
    CHECK(tip == "green");
    CHECK(under.x == Catch::Approx(left + 15 + 28));
    CHECK(under.w == 28);
    r.move(dot(3), row + 15);   // (past the last dot: nothing)
    CHECK(r.c.contextMenuShown()["active"] == -1);
    CHECK_FALSE(r.c.tooltip(tip, under));
    bool drawn = false;
    const json menu = r.list()["ops"].back()["ops"];
    for (const json& op : menu) drawn = drawn || op.dump().find("#00ee00") != std::string::npos;
    INFO(menu.dump());
    CHECK(drawn);
    // (the keyboard: the row is one stop going down or up, Left and Right move along it, stopping at its ends)
    constexpr int kLeft = 0x25, kRight = 0x27;
    r.move(left + 20, top + 5 + 26 + 9 + 13);   // (Select All)
    const auto active = [&](int vk) {
        r.key(vk);
        return r.c.contextMenuShown().value("active", -2);
    };
    CHECK(active(kDown) == 4);
    CHECK(active(kRight) == 5);
    CHECK(active(kRight) == 6);
    CHECK(active(kRight) == 6);
    CHECK(active(kLeft) == 5);
    CHECK(active(kDown) == 7);
    CHECK(active(kUp) == 4);
    CHECK(active(kUp) == 2);
    r.key(kDown);
    r.key(kRight);
    r.key(kEnter);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(json(r.c.takeCommands()).at(0)["method"] == "green");
    r.c.contextMenu(30, 5, r.now += 1);
    r.click(dot(2), row + 15);
    CHECK(json(r.c.takeCommands()).at(0)["method"] == "blue");
    // (Left on a row of words is no key of the menu's: it closes, as any other)
    r.c.contextMenu(30, 5, r.now += 1);
    r.key(kDown);
    r.key(kLeft);
    CHECK(r.c.contextMenuShown().is_null());
}

TEST_CASE("selection menu: Shift+F10 or the menu key opens it at the focus; macOS's shortcuts are Command's; it flips at the edges", "[core][selection][menu]")
{
    Reader r(page({ { "size", { 400, 200 } }, { "layers", json::array({ text("hello world", 0, 0, 200, 20), text("abcdefghijklmnopqrst", 200, 180, 200, 20) }) } }));
    r.c.hostEnv["platform"] = "macos";
    r.drag(21, 8, 61, 8);
    CHECK(r.key(kF10, true));
    json m = r.c.contextMenuShown();
    REQUIRE(m.is_object());
    CHECK(m["items"][0]["shortcut"] == "\xE2\x8C\x98"
                                       "C");
    CHECK(m["items"][2]["shortcut"] == "\xE2\x8C\x98"
                                       "A");
    CHECK(m["box"][0] == 60);   // (at the focus: before "w", at its line's bottom)
    CHECK(m["box"][1].get<float>() == Catch::Approx(kLineTop + kPitch));
    r.key(kEscape);
    CHECK(r.key(0x5D));   // (the menu key)
    CHECK(r.c.contextMenuShown().is_object());
    r.key(kEscape);
    CHECK(r.key(kA, false, false, true));
    REQUIRE(r.c.contextMenu(390, 190, r.now += 1));   // (near the window's corner: to the pointer's left and above it)
    m = r.c.contextMenuShown();
    CHECK(m["box"][0].get<float>() + m["box"][2].get<float>() == Catch::Approx(390));
    CHECK(m["box"][1].get<float>() + m["box"][3].get<float>() == Catch::Approx(190));
}

TEST_CASE("selection menu: while it is open no region is under a point: a press on a title bar closes it, and moves no window", "[core][selection][menu]")
{
    Page bar = page({ { "size", { 400, 200 } } });
    bar.text["regions"] = { { "drag", { 0, 0, 400, 40 } } };
    Reader r(std::move(bar));
    CHECK(r.c.regionAt(300, 30) == "drag");
    REQUIRE(r.c.contextMenu(30, 5, r.now += 1));
    CHECK(r.c.regionAt(390, 30).empty());   // (off the menu: the press is the core's, to close it)
    CHECK(r.c.regionAt(40, 15).empty());   // (on it, over the bar: its row's)
    r.down(390, 30);
    r.up(390, 30);
    CHECK(r.c.contextMenuShown().is_null());
    CHECK(r.c.regionAt(390, 30) == "drag");
}

// A page's selection and its menu, Copy keyboard-focused, as the page's SVG, light and dark, in Inter: written to
// OOIDGET_SNAPSHOT_DIR (selection-menu-light.svg, -dark.svg) for a look at 4x (rsvg-convert -z 4). Hidden: run by name
TEST_CASE("selection menu: a snapshot, light and dark", "[.][snapshot][selection][menu]")
{
    const char* dir = std::getenv("OOIDGET_SNAPSHOT_DIR");
    if (!dir) SKIP("OOIDGET_SNAPSHOT_DIR unset");
    std::ifstream in(std::string(OOIDGET_CORE_SOURCE) + "/tests/fonts/InterVariable.ttf", std::ios::binary);
    auto fonts = std::make_shared<ooidget::FontOutlines>();
    fonts->add("Inter", { (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>() });
    for (const bool dark : { false, true }) {
        const std::string ink = dark ? "#f2f2f7" : "#1d1d1f", paper = dark ? "#1c1c1e" : "#f7f5f0";
        const json body = { { "size", 15 }, { "color", ink }, { "font", "Inter" }, { "wrap", true }, { "lineHeight", 1.5 } };
        json first = text("A selection runs across the blocks of a page in reading order, the way a reader allows.", 24, 24, 300, 70, body);
        json second = text("It never crosses pages.", 24, 100, 300, 30, body);
        const json d = { { "size", { 360, 260 } }, { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", paper } } }) } }, first, second }) } };
        Core c;
        c.outlines = fonts;
        c.fillArea = true;
        c.hostEnv["dark"] = dark;
        double now = 0;
        const auto frame = [&] { return c.frame(d, { 0, 0, 360, 260 }, none, 1, 1, now += 16); };
        frame();
        c.pointerDown(100, 33, now += 1);
        c.pointerMove(120, 110, now += 1);
        c.pointerUp(120, 110, now += 1);
        frame();
        REQUIRE(c.contextMenu(150, 60, now += 1));
        c.key(ooidget::KeyEvent{ kDown }, now += 1);
        const ooidget::Frame f = frame();
        ooidget::SvgWriter w;
        std::vector<ooidget::SvgWriter::Host> hosts;
        std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"360\" height=\"260\" viewBox=\"0 0 360 260\">";
        int k = 0;
        for (const auto& node : f.roots) svg += w.nodeMarkup(node, "n" + std::to_string(k++), hosts);
        std::ofstream(std::string(dir) + "/selection-menu-" + (dark ? "dark" : "light") + ".svg", std::ios::binary) << svg << "</svg>\n";
        CHECK(f.roots.size() == 2);
    }
}

// --- inline boxes (layers.md's "Inline boxes"): a run drawn as a drawing in its line --------------------------------

namespace {
// "a " then a box 40 wide, `ascent` up and `descent` down, over "$x y$", then " b"; broken before "b" (unit 8)
json boxLayer(float ascent, float descent, json more = json::object())
{
    json box = { { "width", 40 }, { "ascent", ascent }, { "descent", descent }, { "viewBox", { 0, -100, 200, 150 } }, { "svg", "<path d='M0 0h10' fill='currentColor'/><script>x</script>" } };
    json l = { { "runs", { { { "text", "'a '" } }, { { "text", "'$x y$'" }, { "inlineBox", box } }, { { "text", "' b'" } } } },
               { "breaks", { 8 } },
               { "box", { 0, 0, 200, 100 } },
               { "selectable", true },
               { "color", "#ff0000" } };
    for (const auto& [k, v] : more.items()) l[k] = v;
    return l;
}
std::vector<json> svgOpsOf(const json& list)
{
    std::vector<json> out;
    const std::function<void(const json&)> walk = [&](const json& ops) {
        for (const auto& op : ops) {
            if (op["op"] == "svg") out.push_back(op);
            if (op["op"] == "group") walk(op["ops"]);
        }
    };
    walk(list["ops"]);
    return out;
}
}

TEST_CASE("inline box: its line grows to hold it, the lines after move down, and it is drawn on its baseline", "[core][selection][box]")
{
    // size 12, lines 16.2 apart: a line holds 16.2/2 + 0.3*12 = 11.7 above its baseline's place and 4.5 below
    Reader r(page({ { "layers", { boxLayer(20, 10) } } }));
    const json list = r.list();
    const json runs = runsOps(list).at(0);
    const float above = 20 - 11.7f, below = 10 - 4.5f;
    const float base = (kPitch - 12) / 2 + 12 * 1.f;   // (Fixed: baseline = size)
    CHECK(runs["lines"][0]["baseline"].get<float>() == Catch::Approx(above + base));
    CHECK(runs["lines"][1]["baseline"].get<float>() == Catch::Approx(above + kPitch + below + base));
    // (the box's units are drawn by no glyph: "a ", then " b" less the space that hangs)
    const auto drawn = drawnRuns(r.frame()).at(0);
    for (const auto& g : drawn.glyphs) CHECK(g.run != 1);
    const auto svgs = svgOpsOf(list);
    REQUIRE(svgs.size() == 1);
    const std::string doc = svgs[0]["svg"];
    // (x 20: after "a "; the viewBox's 200 x 150 into 40 x 30, its corner at the box's)
    INFO(doc);
    CHECK(doc.find("translate(20 ") != std::string::npos);
    CHECK(doc.find("scale(0.2 0.2) translate(0 100)") != std::string::npos);
    CHECK(doc.find("fill=\"#ff0000\"") != std::string::npos);
    CHECK(doc.find("currentColor") == std::string::npos);
    CHECK(doc.find("script") == std::string::npos);   // (held to the SVG subset)
}

TEST_CASE("inline box: selected and copied as its text, its highlight the line's height; a click on a lower line finds it", "[core][selection][box]")
{
    Reader r(page({ { "layers", { boxLayer(20, 10) } } }));
    const float high = 16.2f + (20 - 11.7f) + (10 - 4.5f);
    r.drag(22, 10, 58, 10);   // (the box's left half to its right half)
    CHECK(r.c.selectionText() == "$x y$");
    const auto fills = runsOps(r.list()).at(0)["fills"];
    REQUIRE(fills.size() == 1);
    CHECK(fills[0]["rect"][0].get<float>() == Catch::Approx(20));
    CHECK(fills[0]["rect"][2].get<float>() == Catch::Approx(40));
    CHECK(fills[0]["rect"][3].get<float>() == Catch::Approx(high));
    r.drag(0, high + 5, 10, high + 5);
    CHECK(r.c.selectionText() == "b");
    r.key(kA, false, true);
    CHECK(r.c.selectionText() == "a $x y$ b");
}

TEST_CASE("inline box: one that its line holds changes no line; with no viewBox it is drawn in design units from its baseline", "[core][selection][box]")
{
    json l = boxLayer(8, 3);
    l["runs"][1]["inlineBox"].erase("viewBox");
    Reader r(page({ { "layers", { l } } }));
    const json list = r.list();
    const float base = (kPitch - 12) / 2 + 12;
    CHECK(runsOps(list).at(0)["lines"][1]["baseline"].get<float>() == Catch::Approx(kPitch + base));
    const std::string doc = svgOpsOf(list).at(0)["svg"];
    CHECK(doc.find("translate(20 " + ooidget::svgNum(base) + ")") != std::string::npos);
    CHECK(doc.find("scale(") == std::string::npos);
}
