// Multi-line text editing (layers.md's "Multi-line input"): an input with "multiline" wraps its text at its box's width,
// Return types a newline, the caret and the selection have each line's geometry, Up and Down keep a goal x, Home and End
// act on the visual line, the view scrolls to keep the caret in sight and gives its content height and scroll; a click
// places the caret at once; shortcuts the authoring tool does not use reach the component. A single-line input is as before.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Core.h"
#include <functional>
#include <string>

using json = nlohmann::json;
using ooidget::Core;

namespace {
const Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };

// every glyph 10 across (its ink 1 to 9), a line's ascent and height its size: at the default 12, a line pitch of 16.2
struct Fixed final : ooidget::TextMeasure {
    void style(const json*) override {}
    void family(const std::string&) override {}
    Line line(float s, bool) override { return { s, s, s * .7f, 0 }; }
    Ink ink(std::wstring_view, float, bool) override { return { 1, 9, 10 }; }
};
constexpr float kPitch = 12 * 1.35f;
constexpr int kReturn = 0x0D, kEnd = 0x23, kHome = 0x24, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kPageDown = 0x22;

// (the core, its multi-line layouts counted)
struct Probe : Core {
    size_t wraps() const { return wrapped_.size(); }
    bool drewText() const
    {   // (a text drawn: the pointer's, the inspector's list has it)
        for (const auto& d : drawn_)
            if (d.kind.rfind("text", 0) == 0) return true;
        return false;
    }
};

// a text area 100 wide - ten glyphs a line - h tall, its text "t" committed as typed; more: input members over these
json area(const std::string& text, float h = 60, const json& more = json::object())
{
    json input = { { "text", true }, { "multiline", true }, { "live", true }, { "value", "s.t" }, { "commit", "({ t: v })" } };
    for (const auto& [k, v] : more.items()) input[k] = v;
    return { { "size", { 100, h } },
             { "focusable", true },
             { "state", { { "t", text } } },
             { "layers", json::array({ { { "runs", json::array({ { { "text", "s.t" } } }) }, { "box", { 0, 0, 100, h } }, { "align", "left" }, { "input", input } } }) } };
}

struct Area {
    Fixed m;
    Probe c;
    json def;
    float h;
    double now = 0;
    explicit Area(json d) : def(std::move(d)), h(def["size"][1].get<float>())
    {
        c.measure = &m;
        c.fillArea = true;
        c.retain = false;
        c.clipboardGet = [this] { return clip; };
        c.clipboardSet = [this](const std::string& s) { clip = s; };
        frame();
    }
    std::string clip;
    ooidget::Frame frame() { return c.frame(def, { 0, 0, 100, h }, none, 1, 1, now += 16); }
    void click(float x, float y)
    {
        c.pointerDown(x, y, now += 1);
        c.pointerUp(x, y, now += 1);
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
    std::string text() const { return c.state.value("t", std::string()); }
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
};
float lineMiddle(int line) { return kPitch * ((float)line + .5f); }
}

TEST_CASE("multiline: Return types a newline, Ctrl+Return commits; a pasted newline is kept, a single line's dropped", "[core][multiline]")
{
    Area a(area("a"));
    a.click(95, lineMiddle(0));
    REQUIRE(a.c.editing());
    a.key(kReturn);
    CHECK(a.c.editing());
    a.type("b");
    CHECK(a.text() == "a\nb");
    a.clip = "L1\r\nL2\rL3";
    a.c.editCommand("paste", a.now += 1);
    a.frame();
    CHECK(a.text() == "a\nbL1\nL2\nL3");
    a.key(kReturn, false, true);
    CHECK_FALSE(a.c.editing());

    json one = area("a");
    one["layers"][0]["input"].erase("multiline");
    Area s(one);
    s.click(95, 8);
    s.clip = "L1\nL2";
    s.c.editCommand("paste", s.now += 1);
    s.key(kReturn);
    CHECK_FALSE(s.c.editing());   // (a single line's Return ends its edit, as before)
    CHECK(s.text() == "aL1L2");
}

TEST_CASE("multiline: a soft hyphen is drawn as a hyphen-minus where its line breaks, and nowhere else", "[core][multiline]")
{
    Area a(area("aaaaaa\xC2\xAD"
                "bbbbbb ccc\xC2\xAD"
                "dd"));   // ("aaaaaa-" / "bbbbbb " - "ccc-" would not fit - / "cccdd")
    std::vector<float> hyphens;
    size_t soft = 0;
    for (const auto& g : a.runs().glyphs) {
        if (g.ch == L'-') hyphens.push_back(g.at.x);
        if (g.ch == 0xAD) ++soft;
    }
    CHECK(hyphens == std::vector<float>{ 60 });   // (after the six a's)
    CHECK(soft == 0);
}

TEST_CASE("multiline: the text wraps at the box's width - edited or not - each line on its own baseline", "[core][multiline]")
{
    Area a(area("aaaa bbbb cccc\ndd"));
    const auto lines = [](const ooidget::RunsOp& r) {
        std::vector<float> baselines;
        for (const auto& g : r.glyphs)
            if (baselines.empty() || g.baseline != baselines.back()) baselines.push_back(g.baseline);
        return baselines;
    };
    for (int edited = 0; edited < 2; ++edited) {
        if (edited) a.click(5, lineMiddle(0));
        const ooidget::RunsOp r = a.runs();
        const auto b = lines(r);
        REQUIRE(b.size() == 3);   // ("aaaa bbbb " / "cccc" / "dd")
        CHECK(b[1] - b[0] == Catch::Approx(kPitch));
        CHECK(b[2] - b[1] == Catch::Approx(kPitch));
        float firstOfLine1 = 1e9f;
        for (const auto& g : r.glyphs)
            if (g.baseline == b[1]) firstOfLine1 = std::min(firstOfLine1, g.at.x);
        CHECK(firstOfLine1 == Catch::Approx(0));   // (the second line from the box's left)
    }
}

TEST_CASE("multiline: Up and Down keep the goal x; Up on the first line goes to the start, Down on the last to the end", "[core][multiline]")
{
    Area a(area("abcdef\nab\nabcdef"));
    a.click(95, lineMiddle(0));   // (past the first line's end)
    a.key(kDown);   // (the short line: its end)
    a.key(kDown);   // (the goal kept: the sixth place again)
    a.type("X");
    CHECK(a.text() == "abcdef\nab\nabcdefX");
    a.key(kUp);
    a.type("Y");
    CHECK(a.text() == "abcdef\nabY\nabcdefX");   // (from the seventh place up: the short line's end)
    a.key(kUp);
    a.key(kUp);
    a.type("<");
    CHECK(a.text() == "<abcdef\nabY\nabcdefX");
    a.key(kDown, true);   // (Shift: the selection grows by a line)
    a.key(kDown, true);
    a.key(kDown, true);
    a.type("!");
    CHECK(a.text() == "<!");
}

TEST_CASE("editing: Shift with a press on the edited field selects from the selection's anchor to there", "[core][multiline]")
{
    for (const bool multiline : { true, false }) {
        INFO(multiline);
        json def = area("abcdefghij");
        if (!multiline) def["layers"][0]["input"].erase("multiline");
        Area a(def);
        const float y = multiline ? lineMiddle(0) : 30;
        const auto copied = [&] {
            a.clip.clear();
            a.c.editCommand("copy", a.now += 1);
            return a.clip;
        };
        a.click(20, y);   // (before "c")
        REQUIRE(a.c.editing());
        a.frame();
        a.c.setModifiers(true, false, false);
        a.click(70, y);
        CHECK(copied() == "cdefg");
        a.click(50, y);   // (soon after, and near: still an extension, not a word's selection)
        CHECK(copied() == "cde");
        a.now += 1000;
        a.click(0, y);   // (back past the anchor)
        CHECK(copied() == "ab");
        a.c.pointerDown(60, y, a.now += 1000);   // (dragged on from there, the anchor kept)
        a.c.pointerMove(90, y, a.now += 1);
        a.c.pointerUp(90, y, a.now += 1);
        CHECK(copied() == "cdefghi");
        a.c.setModifiers(false, false, false);
        a.now += 1000;
        a.click(40, y);
        CHECK(copied().empty());
    }
}

TEST_CASE("multiline: Home and End act on the visual line, Ctrl+Home and Ctrl+End on the whole text", "[core][multiline]")
{
    Area a(area("aaaa bbbb cccc dddd"));   // ("aaaa bbbb " / "cccc dddd")
    a.click(45, lineMiddle(1));
    a.key(kHome);
    a.type("X");
    CHECK(a.text() == "aaaa bbbb Xcccc dddd");
    a.key(kUp);
    a.key(kEnd);   // (the first line's end: before the space it breaks at)
    a.type("Y");
    CHECK(a.text() == "aaaa bbbbY Xcccc dddd");
    a.key(kEnd, false, true);
    a.type("Z");
    a.key(kHome, false, true);
    a.type("<");
    CHECK(a.text() == "<aaaa bbbbY Xcccc ddddZ");
}

TEST_CASE("multiline: a word longer than the line breaks inside it; End stays on its line", "[core][multiline]")
{
    Area a(area("abcdefghijklmno"));   // ("abcdefghij" / "klmno")
    a.click(2, lineMiddle(0));
    a.key(kEnd);
    const ooidget::RunsOp r = a.runs();
    bool caret = false;
    for (const auto& f : r.fills)
        if (f.r.w <= 1.1f) {
            caret = true;
            CHECK(f.r.y < kPitch / 2);   // (at the first line's end, not the second's start)
            CHECK(f.r.x == Catch::Approx(99.5f));
        }
    CHECK(caret);
    a.type("X");
    CHECK(a.text() == "abcdefghijXklmno");
}

TEST_CASE("multiline: PageDown moves by the box's height in lines, keeping the goal x", "[core][multiline]")
{
    Area a(area("a0\na1\na2\na3\na4\na5\na6\na7", 50));   // (three lines show)
    a.click(12, lineMiddle(0));   // (between a and 0)
    a.key(kPageDown);
    a.type("X");
    CHECK(a.text() == "a0\na1\na2\naX3\na4\na5\na6\na7");
}

TEST_CASE("multiline: the view scrolls to keep the caret in sight; its content height and scroll are written to the keys named", "[core][multiline]")
{
    Area a(area("l0\nl1\nl2\nl3\nl4\nl5", 32, { { "scroll", "top" }, { "contentHeight", "textH" } }));
    a.frame();
    CHECK(a.c.state["textH"].get<float>() == Catch::Approx(6 * kPitch));
    CHECK(a.c.state.value("top", 0.f) == Catch::Approx(0));
    a.click(5, 5);
    a.key(kEnd, false, true);
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(6 * kPitch - 32));
    ooidget::RunsOp r = a.runs();
    CHECK(r.clip);
    CHECK(r.glyphs.size() <= 3 * 2);   // (the lines in sight drawn, at most three)
    for (const auto& g : r.glyphs) CHECK(g.baseline > 0);
    a.key(kHome, false, true);
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(0));
    a.c.state["top"] = kPitch * 2;   // (the component's own scroll - its wheel, its scrollbar - moves the view)
    r = a.runs();
    float first = 1e9f;
    for (const auto& g : r.glyphs) first = std::min(first, g.baseline);
    CHECK(first < kPitch);   // (the third line now at the top)
}

TEST_CASE("multiline: a place set in the goTo member begins the edit there, its line at the top of the view", "[core][multiline]")
{
    // (offsets in UTF-16 units: the e-acute one, the astral character two)
    const std::string text = "\xC3\xA9\xF0\x9F\x98\x80\nl1\nl2\nl3\nl4\nl5\nl6\nl7";
    Area a(area(text, 32, { { "scroll", "top" }, { "goTo", "to" }, { "place", "at" } }));
    a.frame();
    CHECK_FALSE(a.c.editing());
    a.c.state["to"] = 13;   // (the start of "l4": 3 units and its line feed, then three lines of 3)
    a.frame();
    a.frame();
    REQUIRE(a.c.editing());
    CHECK(a.c.state["to"].get<float>() == Catch::Approx(-1));   // (taken: the host may give it again)
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(4 * kPitch));
    CHECK(a.c.state["at"].get<float>() == Catch::Approx(13));
    a.type("X");
    CHECK(a.text() == "\xC3\xA9\xF0\x9F\x98\x80\nl1\nl2\nl3\nXl4\nl5\nl6\nl7");

    a.c.state["to"] = 4;   // (while edited: the caret moved, the view with it)
    a.frame();
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(kPitch));
    a.type("Y");
    CHECK(a.text() == "\xC3\xA9\xF0\x9F\x98\x80\nYl1\nl2\nl3\nXl4\nl5\nl6\nl7");

    a.c.state["to"] = 1000;   // (past the text: its end; the view as far as the text goes)
    a.frame();
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(8 * kPitch - 32));
    a.type("Z");
    CHECK(a.text() == "\xC3\xA9\xF0\x9F\x98\x80\nYl1\nl2\nl3\nXl4\nl5\nl6\nl7Z");
}

TEST_CASE("multiline: the place member holds where the view is: the caret while in sight, else the first line in sight", "[core][multiline]")
{
    Area a(area("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7", 32, { { "scroll", "top" }, { "place", "at" } }));
    const auto at = [&] { return a.c.state.value("at", -2.f); };
    a.frame();
    a.frame();
    CHECK(at() == Catch::Approx(0));
    a.c.state["top"] = 3 * kPitch;   // (scrolled, not edited)
    a.frame();
    a.frame();
    CHECK(at() == Catch::Approx(9));
    a.click(12, lineMiddle(1));   // (between l and 4)
    a.frame();
    CHECK(at() == Catch::Approx(13));
    a.type("ab");
    a.frame();
    CHECK(at() == Catch::Approx(15));
    a.key(0x1B);   // (the edit over, nothing scrolled: the place it left)
    a.frame();
    CHECK(at() == Catch::Approx(15));
    a.c.state["top"] = 0;
    a.frame();
    a.frame();
    CHECK(at() == Catch::Approx(0));
    a.c.state["at"] = -1;   // (the host forgot it - another text -: given again)
    a.frame();
    a.frame();
    CHECK(at() == Catch::Approx(0));
}

// (the members an input names are read by no expression: a change of one still draws it again, kept drawings or not)
TEST_CASE("multiline: a scroll and a place the host gives are taken where drawings are kept", "[core][multiline]")
{
    Area a(area("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7", 32, { { "scroll", "top" }, { "goTo", "to" }, { "place", "at" } }));
    a.c.retain = true;
    const auto settle = [&](const json& patch) {
        a.c.applyPatch(patch);
        for (int i = 0; i < 3; ++i) a.frame();
    };
    settle({ { "to", -1 } });
    settle({ { "top", 3 * kPitch } });
    CHECK(a.c.state.value("at", -2.f) == Catch::Approx(9));
    settle({ { "to", 15 } });
    CHECK(a.c.editing());
    CHECK(a.c.state.value("at", -2.f) == Catch::Approx(15));
    CHECK(a.c.state.value("to", -2.f) == Catch::Approx(-1));
}

TEST_CASE("multiline: the wheel scrolls an edited text area that names no scroll of its own, within its text", "[core][multiline]")
{
    Area a(area("l0\nl1\nl2\nl3\nl4\nl5", 32));
    a.click(5, 5);
    a.frame();
    a.c.wheel(50, 16, -1, a.now += 1);   // (a notch down: three lines)
    ooidget::RunsOp r = a.runs();
    REQUIRE_FALSE(r.glyphs.empty());
    CHECK(r.glyphs.front().ch == L'l');
    CHECK(r.glyphs[1].ch == L'3');
    CHECK(r.glyphs.front().baseline < kPitch);
    a.c.wheel(50, 16, -10, a.now += 1);
    r = a.runs();
    CHECK(r.glyphs.back().ch == L'5');   // (no further than its last line)
    CHECK(r.glyphs.back().baseline < 32);
}

TEST_CASE("multiline: a click places the caret at once - a key straight after it lands there, nothing selected", "[core][multiline]")
{
    Area a(area("abcd\nefgh"));
    a.click(22, lineMiddle(1));   // (between f and g; no frame between the click and the key)
    a.c.character(L'X', a.now += 1);
    CHECK(a.text() == "abcd\nefXgh");
    a.c.pointerDown(12, lineMiddle(0), a.now += 1);   // (a drag across the lines selects)
    a.c.pointerMove(22, lineMiddle(1), a.now += 1);
    a.c.pointerUp(22, lineMiddle(1), a.now += 1);
    a.c.character(L'-', a.now += 1);
    CHECK(a.text() == "a-Xgh");
}

TEST_CASE("editing: a single line typed into straight after the click that began it keeps its text", "[core][multiline]")
{
    json one = area("abcd");
    one["layers"][0]["input"].erase("multiline");
    Area s(one);
    s.click(95, 8);
    s.c.character(L'X', s.now += 1);   // (before any frame has placed the caret)
    CHECK(s.text() == "abcdX");
}

TEST_CASE("editing: Ctrl or Cmd with a key the authoring tool does not use reaches the component, the edit going on", "[core][multiline]")
{
    json d = area("abc");
    d["interaction"] = "({ key(s, k) { if (k.key === 's' && (k.ctrl || k.meta)) return { saved: (s.saved || 0) + 1 } } })";
    Area a(d);
    a.click(95, 8);
    ooidget::KeyEvent save{ 'S', "s", "KeyS", false, false, false, true };
    CHECK(a.c.key(save, a.now += 1));
    CHECK(a.c.state.value("saved", 0) == 1);
    CHECK(a.c.editing());
    save.meta = false;
    save.ctrl = true;
    a.c.key(save, a.now += 1);
    CHECK(a.c.state.value("saved", 0) == 2);
    ooidget::KeyEvent copy{ 'C', "c", "KeyC", false, true, false, false };
    a.c.key(copy, a.now += 1);   // (one the authoring tool does use: not the component's)
    CHECK(a.c.state.value("saved", 0) == 2);
}

TEST_CASE("multiline: a text layer's input is edited as runs, wrapped, its caret drawn", "[core][multiline]")
{
    json d = area("aaaa bbbb cccc");
    json& l = d["layers"][0];
    l.erase("runs");
    l["text"] = "s.t";   // (a text area's: its input's value the text it shows, as runtimeWidget gives it)
    Area a(d);
    CHECK(a.runs().glyphs.size() == 14);
    a.click(5, lineMiddle(1));
    const ooidget::RunsOp r = a.runs();
    bool caret = false;
    for (const auto& f : r.fills) caret = caret || (f.r.w <= 1.1f && f.r.y >= kPitch * .9f);
    CHECK(caret);
    CHECK(a.c.drewText());   // (in the list of what was drawn, as a text layer is)
}

TEST_CASE("multiline: a click before the text is laid out is kept - a key before that frame acts at the text's end, the next where it was clicked", "[core][multiline]")
{
    json d = area("abcd\nefgh");
    d["layers"][0]["when"] = "ui.focus";   // (drawn only while edited, as markdown_area's edit: nothing laid out when clicked)
    Area a(d);
    REQUIRE(a.c.wraps() == 0);
    a.click(22, lineMiddle(1));   // (between f and g)
    REQUIRE(a.c.editing());
    a.c.character(L'X', a.now += 1);
    CHECK(a.text() == "abcd\nefghX");
    a.frame();
    a.type("Y");
    CHECK(a.text() == "abcd\nefYghX");

    Area b(d);
    b.click(22, lineMiddle(1));
    b.c.pointerDown(12, lineMiddle(0), b.now += 1);   // (a second press before any frame: the caret to it, not the text's start)
    b.c.pointerUp(12, lineMiddle(0), b.now += 1);
    b.frame();
    b.type("Z");
    CHECK(b.text() == "aZbcd\nefgh");
}

TEST_CASE("multiline: caret stops in non-ASCII text - a surrogate pair one character, Up and Down by its width", "[core][multiline]")
{
    const std::string e = "\xC3\xA9", pair = "\xF0\x9F\x98\x80";   // (U+00E9; U+1F600, two UTF-16 units)
    Area a(area(e + pair + "x\n" + pair + pair + "\nab"));
    a.click(95, lineMiddle(0));
    a.key(kLeft);
    a.key(kLeft);   // (before the pair, not inside it)
    a.type("-");
    CHECK(a.text() == e + "-" + pair + "x\n" + pair + pair + "\nab");
    a.click(95, lineMiddle(2));
    a.key(kUp);   // (from "ab"'s end, 20 across: between the two pairs)
    a.type("|");
    CHECK(a.text() == e + "-" + pair + "x\n" + pair + "|" + pair + "\nab");
}

TEST_CASE("multiline: a line breaks after a tab", "[core][multiline]")
{
    Area a(area("aaaa\tbbbbbbb"));   // ("aaaa\t" / "bbbbbbb")
    a.click(2, lineMiddle(1));
    a.type("X");
    CHECK(a.text() == "aaaa\tXbbbbbbb");
}

TEST_CASE("multiline: the scroll is kept within the text when it shrinks, edited or not", "[core][multiline]")
{
    Area a(area("l0\nl1\nl2\nl3\nl4\nl5", 32, { { "scroll", "top" }, { "contentHeight", "textH" } }));
    a.click(5, 5);
    a.key(kEnd, false, true);
    a.frame();
    REQUIRE(a.c.state["top"].get<float>() == Catch::Approx(6 * kPitch - 32));
    a.key('A', false, true);
    a.type("z");
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(0));
    CHECK(a.c.state["textH"].get<float>() == Catch::Approx(kPitch));
    a.key(kReturn, false, true);
    REQUIRE_FALSE(a.c.editing());
    a.c.state["t"] = "l0\nl1\nl2\nl3";
    a.c.state["top"] = 500;   // (past the end: the component's scroll, the text since shortened)
    a.frame();
    a.frame();
    CHECK(a.c.state["top"].get<float>() == Catch::Approx(4 * kPitch - 32));
}

TEST_CASE("multiline: at a line broken inside a word, End's caret is that line's and a step back from the next is the next's", "[core][multiline]")
{
    Area a(area("abcdefghijklmno"));   // ("abcdefghij" / "klmno")
    a.click(2, lineMiddle(0));
    a.key(kEnd);
    a.key(kHome, true);   // (End's caret on the first line: Shift+Home selects that line)
    a.type("Z");
    CHECK(a.text() == "Zklmno");
    Area b(area("abcdefghijklmno"));
    b.click(2, lineMiddle(0));
    b.key(kEnd);
    b.key(kRight);
    b.key(kLeft);   // (the same byte as End's, reached from the second line: drawn at its start)
    bool caret = false;
    for (const auto& f : b.runs().fills)
        if (f.r.w <= 1.1f) {
            caret = true;
            CHECK(f.r.y >= kPitch * .9f);
            CHECK(f.r.x == Catch::Approx(-.5f));
        }
    CHECK(caret);
}

TEST_CASE("multiline: its lines are left-aligned when it gives no align, in the draw list too", "[core][multiline]")
{
    json d = area("ab\ncdef");
    d["layers"][0].erase("align");
    Area a(d);
    const ooidget::RunsOp r = a.runs();
    REQUIRE_FALSE(r.glyphs.empty());
    CHECK(r.glyphs.front().at.x == Catch::Approx(0));
    int ops = 0;
    const std::function<void(const json&)> inspect = [&](const json& j) {
        if (j.is_object() && j.value("op", json()) == "runs") {
            CHECK(j.value("align", std::string()) == "left");
            CHECK(j["runs"][0].value("text", std::string()) == "ab\ncdef");
            ++ops;
        }
        if (j.is_structured())
            for (const auto& v : j) inspect(v);
    };
    inspect(ooidget::toJson(a.frame()));
    CHECK(ops == 1);
}

TEST_CASE("multiline: the layouts kept follow the tree - an area gone, its lines dropped", "[core][multiline]")
{
    const json cell = area("x", 20);
    const json root = json::parse(R"J({"size":[100,100],"layout":{"dir":"column"},"children":[{"use":"cell","each":"rows","basis":20}],"layers":[]})J");
    const Core::Resolve resolve = [&](const std::string& n) -> const json* { return n == "cell" ? &cell : nullptr; };
    Fixed m;
    Probe c;
    c.measure = &m;
    c.fillArea = true;
    for (int i = 0; i < 20; ++i) {
        const int rows = i % 2 ? 1 : 5;
        c.state["rows"] = std::vector<int>((size_t)rows, 0);
        c.frame(root, { 0, 0, 100, 100 }, resolve, 1, 1, i);
        CHECK(c.wraps() <= (size_t)rows);   // (one for each area in the tree - those drawn again from what was kept need none)
        CHECK(c.wraps() >= 1);
    }
}

TEST_CASE("multiline: Page Up from the line a page and a bit down goes to the first line, at the goal x", "[core][multiline]")
{
    constexpr int kPageUp = 0x21;
    Area a(area("aaaa\nbbbb\ncccc\ndddd\neeee\nffff\ngggg\nhhhh\niiii\njjjj", 100));   // (a page: six lines)
    a.click(20, lineMiddle(0));
    for (int i = 0; i < 6; ++i) a.key(kDown);
    a.key(kPageUp);
    a.type("X");
    CHECK(a.text().substr(0, 5) == "aaXaa");
    Area b(area("aaaa\nbbbb\ncccc\ndddd\neeee\nffff\ngggg", 100));   // (less than a page down: the text's start)
    b.click(20, lineMiddle(0));
    for (int i = 0; i < 4; ++i) b.key(kDown);
    b.key(kPageUp);
    b.type("X");
    CHECK(b.text().substr(0, 5) == "Xaaaa");
}

TEST_CASE("editing: the keys an input passes reach its part's key handler, the edit going on", "[core][multiline]")
{
    json def = area("ab");
    json& input = def["layers"][0]["input"];
    input.erase("multiline");
    input["passKeys"] = { "Enter", "Escape", "F3" };
    def["state"]["keys"] = "";
    def["interaction"] = "({ key(s, k) { return { keys: s.keys + (k.shift ? 'Shift+' : '') + k.key + ' ' } } })";
    Area a(def);
    a.click(95, lineMiddle(0));
    a.key(kReturn);
    a.key(kReturn, true);
    a.key(0x72);   // (F3)
    a.key(0x1B);
    CHECK(a.c.editing());
    CHECK(a.c.state.value("keys", std::string()) == "Enter Shift+Enter F3 Escape ");
    a.type("c");
    CHECK(a.text() == "abc");
    a.key(kHome);   // (a key it does not name stays the edit's)
    CHECK(a.c.state.value("keys", std::string()) == "Enter Shift+Enter F3 Escape ");
}

TEST_CASE("keys: a host with only the virtual key has \"=\" and \"-\" named", "[core][multiline]")
{
    const json def = { { "size", { 100, 100 } },
                       { "focusable", true },
                       { "state", { { "keys", "" } } },
                       { "interaction", "({ key(s, k) { return { keys: s.keys + (k.ctrl ? '^' : '') + k.key + ' ' + k.code + ';' } } })" } };
    Fixed m;
    Core c;
    c.measure = &m;
    c.fillArea = true;
    double now = 0;
    c.frame(def, { 0, 0, 100, 100 }, Core::Resolve(), 1, 1, now += 16);
    c.pointerDown(5, 5, now += 1);
    c.pointerUp(5, 5, now += 1);
    c.key(0xBB, false, true, false, now += 1);
    c.key(0xBD, false, true, false, now += 1);
    CHECK(c.state.value("keys", std::string()) == "^= Equal;^- Minus;");
}

TEST_CASE("editing: \"$edit\" naming a child begins that child's input", "[core][multiline]")
{
    const json field = area("ab");
    const Core::Resolve one = [&](const std::string& name) -> const json* { return name == "field" ? &field : nullptr; };
    const json def = { { "size", { 100, 100 } },
                       { "focusable", true },
                       { "state", { { "t", "ab" } } },
                       { "children", json::array({ { { "use", "field" }, { "frame", { { "l", 0 }, { "t", 40 }, { "w", 100 }, { "h", 60 } } }, { "bind", { { "t", "t" } } } } }) },
                       { "interaction", "({ key(s, k) { if (k.key === 'F3') return { $edit: '0' }; if (k.key === 'F4') return { $edit: '7' } } })" } };
    Fixed m;
    Core c;
    c.measure = &m;
    c.fillArea = true;
    double now = 0;
    const auto frame = [&] { c.frame(def, { 0, 0, 100, 100 }, one, 1, 1, now += 16); };
    frame();
    c.pointerDown(5, 5, now += 1);
    c.pointerUp(5, 5, now += 1);
    c.key(0x73, false, false, false, now += 1);   // (F4: no such child)
    CHECK_FALSE(c.editing());
    c.key(0x72, false, false, false, now += 1);
    frame();
    REQUIRE(c.editing());
    c.character(L'z', now += 1);   // (all selected: replaced)
    frame();
    CHECK(c.state.value("t", std::string()) == "z");
}

TEST_CASE("editing: \"$edit\": false ends the node's edit, nothing committed", "[core][multiline]")
{
    // (a field put back as it was: Escape passed on to the part, which writes the words it rests on and ends the edit)
    const json def = { { "size", { 100, 20 } },
                       { "focusable", true },
                       { "state", { { "t", "ab" } } },
                       { "interaction", "({ key(s, k) { if (k.key === 'Escape') return { t: 'back', $edit: false } } })" },
                       { "layers", json::array({ { { "text", "String(s.t)" }, { "input", { { "text", true }, { "value", "s.t" }, { "commit", "({ t: v })" }, { "passKeys", { "Escape" } } } } } }) } };
    Area a(def);
    a.click(5, 10);
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(0x1B);
    CHECK_FALSE(a.c.editing());
    CHECK(a.c.state.value("t", std::string()) == "back");
}

TEST_CASE("editing: an edit whose part leaves the tree is over, the keys the parts' again", "[core][multiline]")
{
    json field = area("ab");
    json& input = field["layers"][0]["input"];
    input.erase("multiline");
    input["passKeys"] = { "Escape" };
    const Core::Resolve one = [&](const std::string& name) -> const json* { return name == "field" ? &field : nullptr; };
    const json def = { { "size", { 100, 100 } },
                       { "focusable", true },
                       { "state", { { "t", "ab" }, { "gone", false }, { "keys", "" } } },
                       { "children", json::array({ { { "use", "field" }, { "when", "!s.gone" }, { "frame", { { "l", 0 }, { "t", 40 }, { "w", 100 }, { "h", 60 } } } } }) },
                       { "interaction", "({ key(s, k) { if (k.key === 'Escape') return { gone: true }; return { keys: s.keys + k.key } } })" } };
    Fixed m;
    Core c;
    c.measure = &m;
    c.fillArea = true;
    double now = 0;
    const auto frame = [&] { c.frame(def, { 0, 0, 100, 100 }, one, 1, 1, now += 16); };
    frame();
    c.pointerDown(50, 45, now += 1);
    c.pointerUp(50, 45, now += 1);
    frame();
    REQUIRE(c.editing());
    c.key(0x1B, false, false, false, now += 1);
    frame();
    CHECK_FALSE(c.editing());
    c.pointerDown(5, 5, now += 1);
    c.pointerUp(5, 5, now += 1);
    c.key(0x72, false, false, false, now += 1);
    CHECK(c.state.value("keys", std::string()) == "F3");
}

namespace {
// a part of two kinds, as an inspector's property field is: a number's input (a double click's) and a string's (a click's),
// each shown for its kind only, both at the box their boxExpr gives
json twoKinds(const std::string& kind, bool focusable)
{
    const auto layer = [](const char* member, const char* shownFor, const char* activate) {
        return json{
            { "text", std::string("String(s.") + member + ")" },
            { "when", std::string("s.kind === '") + shownFor + "'" },
            { "boxExpr", "[50, 0, 50, 20]" },
            { "input",
              { { "text", true }, { "selectAll", true }, { "activate", activate }, { "value", std::string("String(s.") + member + ")" }, { "commit", std::string("({ ") + member + ": v })" } } }
        };
    };
    return { { "size", { 100, 20 } },
             { "focusable", focusable },
             { "state", { { "kind", kind }, { "n", "1" }, { "t", "ab" } } },
             { "layers", json::array({ layer("n", "number", "doubleClick"), layer("t", "string", "click") }) } };
}
}

TEST_CASE("editing: a press and Return begin the input the part shows, not a hidden one before it", "[core][multiline]")
{
    constexpr int kTab = 0x09;
    const bool byKey = GENERATE(false, true);
    Area a(twoKinds("string", true));
    if (byKey) {
        a.key(kTab);
        a.key(kReturn);
    } else a.click(10, 10);   // (anywhere on a field, as a text box takes a click)
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(kReturn);
    CHECK(a.c.state.value("t", std::string()) == "xy");
    CHECK(a.c.state.value("n", std::string()) == "1");
}

TEST_CASE("editing: a press is placed on an input's computed box", "[core][multiline]")
{
    Area a(twoKinds("string", false));
    a.click(10, 10);
    CHECK_FALSE(a.c.editing());
    a.click(60, 10);
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(kReturn);
    CHECK(a.c.state.value("t", std::string()) == "xy");
}

TEST_CASE("editing: \"$edit\" begins an input drawn only once asked for, not one shown beside it", "[core][multiline]")
{
    // (a rename: its input has "activate": "key" and is shown only while edited; the title beside it takes a click)
    const json def = { { "size", { 100, 20 } },
                       { "focusable", true },
                       { "state", { { "name", "ab" }, { "t", "cd" } } },
                       { "interaction", "({ key(s, k) { if (k.key === 'F3') return { $edit: true } } })" },
                       { "layers",
                         { { { "text", "String(s.name)" }, { "when", "ui.editing" }, { "input", { { "text", true }, { "activate", "key" }, { "value", "s.name" }, { "commit", "({ name: v })" } } } },
                           { { "text", "String(s.t)" }, { "box", { 0, 0, 40, 20 } }, { "input", { { "text", true }, { "value", "s.t" }, { "commit", "({ t: v })" } } } } } } };
    Area a(def);
    a.key(0x09);
    a.key(0x72);
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(kReturn);
    CHECK(a.c.state.value("name", std::string()) == "xy");
    CHECK(a.c.state.value("t", std::string()) == "cd");
}

TEST_CASE("editing: with every input hidden, each keeps its place", "[core][multiline]")
{
    json def = twoKinds("neither", false);
    def["layers"][0].erase("boxExpr");
    def["layers"][0]["box"] = { 0, 0, 40, 20 };
    Area a(def);
    a.click(60, 10);
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(kReturn);
    CHECK(a.c.state.value("t", std::string()) == "xy");
}

TEST_CASE("editing: a computed box places an anchored input, as it is drawn", "[core][multiline]")
{
    json def = twoKinds("string", false);
    def["layers"][1]["frame"] = { { "l", 0 }, { "t", 0 }, { "w", 40 }, { "h", 20 } };
    Area a(def);
    a.click(10, 10);
    CHECK_FALSE(a.c.editing());
    a.click(60, 10);
    CHECK(a.c.editing());
}

TEST_CASE("editing: an input whose \"when\" reads a motion is chosen as it is drawn", "[core][multiline]")
{
    const auto field = [](const char* member, const char* when, int left) {
        return json{ { "text", std::string("String(s.") + member + ")" },
                     { "when", when },
                     { "box", { left, 0, 40, 20 } },
                     { "input", { { "text", true }, { "selectAll", true }, { "value", std::string("String(s.") + member + ")" }, { "commit", std::string("({ ") + member + ": v })" } } } };
    };
    const json def = { { "size", { 100, 20 } },
                       { "state", { { "a", "ab" }, { "b", "cd" } } },
                       { "motions", { { "open", { { "to", "1" }, { "duration", 10 } } } } },
                       { "layers", json::array({ field("a", "true", 0), field("b", "m.open > 0", 50) }) } };
    Area a(def);
    a.click(60, 10);
    REQUIRE(a.c.editing());
    a.type("xy");
    a.key(kReturn);
    CHECK(a.c.state.value("b", std::string()) == "xy");
}

TEST_CASE("editing: a computed box of numbers written as text places an input where it is drawn", "[core][multiline]")
{
    json def = twoKinds("string", false);
    def["layers"][1]["boxExpr"] = "['50', 0, 50, 20]";
    Area a(def);
    a.click(10, 10);
    CHECK_FALSE(a.c.editing());
    a.click(60, 10);
    CHECK(a.c.editing());
}
