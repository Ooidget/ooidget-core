// A decorated multi-line input's boxes (docs/multiline-input.md's "Boxes and folds"): a span, or a whole run of
// paragraphs, drawn as one of the host's drawings ("#boxes") while neither end of the selection is in it - one unit with
// a caret stop at each edge, the line as high as it needs - while the text stays the source.
#include "DecorateHarness.h"
#include <string>
#include <vector>

using namespace ooidget_test::decorate;
using Catch::Approx;

namespace {
constexpr uint32_t kSelected = 0x3d7bd9, kError = 0xff0000;

// each "$...$" a box named by itself, away from the caret
const char* kNear = R"JS([...text.matchAll(/\$[^$]*\$/g)].filter((m) => caret === null || caret < m.index || caret > m.index + m[0].length)
    .map((m) => ({ from: m.index, to: m.index + m[0].length, style: { box: m[0], boxError: "#ff0000" } })))JS";
// ... and wherever the caret is: what the core does with a box then is its own
const char* kAlways = R"JS([...text.matchAll(/\$[^$]*\$/g)].map((m) => ({ from: m.index, to: m.index + m[0].length, style: { box: m[0], boxError: "#ff0000" } })))JS";
// lines between two "$$" folded into the box "F"
const char* kFold = R"JS(state === null ? (text === "$$" ? { spans: [], state: 0 } : [])
    : text === "$$" ? { spans: [], fold: { lines: state + 1, box: "F", error: "#ff0000" } } : { spans: [], state: state + 1 })JS";

// 3 em wide, 1 up and half down: at the default 12, 36 x 12 + 6
json drawing(double width = 3, double ascent = 1, double descent = .5)
{ return { { "width", width }, { "ascent", ascent }, { "descent", descent }, { "viewBox", { 0, 0, 30, 15 } }, { "svg", "<rect width=\"30\" height=\"15\"/>" } }; }
// (a box's pitch: its height and the line's leading, where that is more than the text's own)
constexpr float kBoxPitch = 12 + 6 + .35f * 12;
constexpr float kBoxBase = (kBoxPitch - 18) / 2 + 12;   // (its baseline in a line of its own height)

struct Boxed : Area {
    Boxed(const std::string& text, const char* decorate, const json& boxes, float w = 400) : Area(area(text, decorate, w))
    {
        c.applyPatch({ { "#boxes", boxes } });
        frame();
    }
    void boxes(const json& patch)
    {
        c.applyPatch({ { "#boxes", patch } });
        frame();
    }
    float high() const { return c.state.value("high", 0.0f); }
    float width()
    {
        const auto selected = fillsOf(runs(), kSelected);
        return selected.empty() ? 0 : selected[0].w;
    }
};
const json kX = { { "$x$", drawing() } };
}

TEST_CASE("boxes: a span's box is drawn in place of its source, the line as high as it needs", "[core][decorate][boxes]")
{
    Boxed a("a $x$ b\nc", kNear, kX);
    CHECK(a.lines() == std::vector<std::string>{ "a  b", "c" });
    const auto r = a.runs();
    CHECK(r.glyphs[2].at.x == 20 + 36);   // (the space after the box)
    CHECK(r.glyphs[0].baseline == Approx((kBoxPitch - 18) / 2 + 12));
    CHECK(a.high() == Approx(kBoxPitch + kPitch));
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("<rect") != std::string::npos);
    CHECK(drawn[0].find("<svg x=\"0\" y=\"0\" width=\"400\" height=\"300\"") != std::string::npos);   // (clipped to the input's box)
    CHECK(drawn[0].find("translate(20 ") != std::string::npos);
    CHECK_FALSE(a.c.state.contains("#boxes"));   // (the runtime's, not the state's)
}

TEST_CASE("boxes: without a drawing of its name a span is its source; given, changed and removed it is drawn again", "[core][decorate][boxes]")
{
    Boxed a("a $x$ b", kNear, json::object());
    a.c.retain = true;
    CHECK(a.lines() == std::vector<std::string>{ "a $x$ b" });
    CHECK(a.drawings().empty());
    a.boxes(kX);
    CHECK(a.lines() == std::vector<std::string>{ "a  b" });
    CHECK(a.drawings().size() == 1);
    a.boxes({ { "$x$", drawing(5, 4, 1) } });
    CHECK(a.runs().glyphs[2].at.x == 20 + 60);
    CHECK(a.high() == Approx(48 + 12 + .35f * 12));
    const int asked = a.asked();
    a.boxes({ { "$y$", drawing() } });   // (another's: nothing here moves, and no paragraph is asked for again)
    CHECK(a.asked() == asked);
    a.boxes({ { "$x$", nullptr } });
    CHECK(a.lines() == std::vector<std::string>{ "a $x$ b" });
    CHECK(a.drawings().empty());
    a.boxes({ { "$x$", { { "width", -1 }, { "ascent", 1 }, { "descent", 0 } } } });   // (no box: its source)
    CHECK(a.lines() == std::vector<std::string>{ "a $x$ b" });
    a.boxes(7);   // (not an object: passed over)
    CHECK(a.c.error == "");
}

TEST_CASE("boxes: a box is one unit - a caret stop at each edge, stepped over, typed beside", "[core][decorate][boxes]")
{
    Boxed a("a$x$b", kAlways, kX);
    a.click(1, 5);
    a.key(kRight);
    CHECK(a.typedAt() == "a^$x$b");
    CHECK(a.lines() == std::vector<std::string>{ "ab" });
    a.key(kRight);
    CHECK(a.typedAt() == "a$x$^b");
    CHECK(a.lines() == std::vector<std::string>{ "ab" });
    a.key(kLeft);
    CHECK(a.typedAt() == "a^$x$b");
    a.key(kRight, false, true);   // (by words)
    CHECK(a.typedAt() == "a$x$b^");
    a.click(10 + 17, 5);   // (the box's left half)
    CHECK(a.typedAt() == "a^$x$b");
    a.click(10 + 19, 5);
    CHECK(a.typedAt() == "a$x$^b");
    a.type("é€");   // (what a keyboard or an input method commits, at the edge)
    CHECK(a.lines().size() == 1);
}

TEST_CASE("boxes: a decorator that shows a box's source near the caret does so from a click on it", "[core][decorate][boxes]")
{
    Boxed a("ab $x$ cd\n\nz", kNear, kX);
    a.click(30 + 5, 5);   // (just inside the box's left edge)
    CHECK(a.lines()[0] == "ab $x$ cd");
    CHECK(a.typedAt() == "ab ^$x$ cd\n\nz");
    a.click(0, kPitch * 2.5f);
    CHECK(a.lines()[0] == "ab  cd");
    a.click(30 + 30, 5);
    CHECK(a.typedAt() == "ab $x$^ cd\n\nz");
}

TEST_CASE("boxes: with the caret or the anchor strictly inside, the source is drawn", "[core][decorate][boxes]")
{
    Boxed a("a$xyz$b\nc", kAlways, json::object());
    a.click(30, 5);   // (in the source: between x and y)
    CHECK(a.typedAt() == "a$x^yz$b\nc");
    a.boxes({ { "$xyz$", drawing() } });
    CHECK(a.lines()[0] == "a$xyz$b");
    a.key(kDown);
    CHECK(a.lines()[0] == "ab");
    a.click(30, 5);   // (on the box, its left half)
    CHECK(a.lines()[0] == "ab");
    // (a selection dragged from inside the source keeps the anchor there)
    a.boxes({ { "$xyz$", nullptr } });
    a.now += 500;
    a.c.pointerDown(30, 5, a.now);
    a.c.pointerMove(5, kPitch * 1.5f, a.now += 1);
    a.c.pointerUp(5, kPitch * 1.5f, a.now += 1);
    a.boxes({ { "$xyz$", drawing() } });
    CHECK(a.lines()[0] == "a$xyz$b");
}

TEST_CASE("boxes: a selection over a box covers its width and copies its source; cut and undo act on it", "[core][decorate][boxes]")
{
    Boxed a("a$x$b", kAlways, kX);
    a.click(1, 5);
    a.key(kRight, true);
    a.key(kRight, true);
    CHECK(a.width() == Approx(10 + 36));
    a.command("copy");
    CHECK(a.clip == "a$x$");
    a.command("cut");
    CHECK(a.text() == "b");
    a.command("undo");
    CHECK(a.text() == "a$x$b");
    CHECK(a.lines()[0] == "ab");
    a.command("selectAll");
    a.command("copy");
    CHECK(a.clip == "a$x$b");
    a.key(kBackspace);
    CHECK(a.text() == "");
    a.command("undo");
    CHECK(a.text() == "a$x$b");
}

TEST_CASE("boxes: two side by side are two units", "[core][decorate][boxes]")
{
    Boxed a("$x$$x$", R"JS([{ from: 0, to: 3, style: { box: "$x$" } }, { from: 3, to: 6, style: { box: "$x$" } }])JS", kX);
    CHECK(a.drawings().size() == 1);
    a.click(36 + 2, 5);
    CHECK(a.typedAt() == "$x$^$x$");
}

TEST_CASE("boxes: a box wraps as a word does; one wider than its line is scaled to fit it", "[core][decorate][boxes]")
{
    Boxed a("abc $x$ d", kNear, kX, 60);
    CHECK(a.lines() == std::vector<std::string>{ "abc ", " d" });
    CHECK(a.high() == Approx(kPitch + kBoxPitch));
    a.boxes({ { "$x$", drawing(10, 2, 1) } });   // (120 x 36 into 60: half)
    CHECK(a.high() == Approx(kPitch + 18 + .35f * 12 + kPitch));
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("scale(2 1.2)") != std::string::npos);   // (60 / 30 across, 18 / 15 down)
}

TEST_CASE("boxes: a box alone on its line is centred when it asks to be", "[core][decorate][boxes]")
{
    json centred = drawing();
    centred["center"] = true;
    Boxed a("$x$\na$x$", kNear, { { "$x$", centred } });
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("translate(182 ") != std::string::npos);   // ((400 - 36) / 2)
    CHECK(drawn[0].find("translate(10 ") != std::string::npos);
}

TEST_CASE("boxes: only the boxes of lines in sight are drawn, and they move with the scroll", "[core][decorate][boxes]")
{
    std::string text = "$x$";
    for (int i = 0; i < 40; ++i) text += "\nline";
    Boxed a(text, kNear, kX);
    CHECK(a.drawings().size() == 1);
    a.click(200, 100);
    a.key(kEnd, false, true);
    CHECK(a.drawings().empty());
}

TEST_CASE("boxes: a box in error leaves its source, in the error's colour", "[core][decorate][boxes]")
{
    Boxed a("a $x$", kNear, { { "$x$", { { "error", true } } } });
    CHECK(a.lines() == std::vector<std::string>{ "a $x$" });
    const auto r = a.runs();
    CHECK(r.glyphs[0].ink != kError);
    CHECK(r.glyphs[2].ink == kError);
    CHECK(a.high() == Approx(kPitch));
    a.boxes(kX);
    CHECK(a.lines() == std::vector<std::string>{ "a " });
}

TEST_CASE("boxes: an error the host gives later colours the source at the next frame", "[core][decorate][boxes]")
{
    Boxed a("a $x$", kNear, json::object());
    a.c.retain = true;
    a.frame();
    a.frame();
    a.boxes({ { "$x$", { { "error", true } } } });
    for (int frame = 0; frame < 3; ++frame) CHECK(a.runs().glyphs.back().ink == kError);   // (and kept so)
}

TEST_CASE("fold: paragraphs drawn as one box while the caret is in none of them", "[core][decorate][boxes]")
{
    Boxed a("a\n$$\nx+y\n$$\nb", kFold, { { "F", drawing() } });
    CHECK(a.lines() == std::vector<std::string>{ "a", "b" });
    CHECK(a.high() == Approx(kPitch + kBoxPitch + kPitch));
    CHECK(a.drawings().size() == 1);
    a.click(200, 5);   // (the end of "a")
    CHECK(a.drawings().size() == 1);
    a.key(kRight);   // (into the block: its start)
    CHECK(a.typedAt() == "a\n^$$\nx+y\n$$\nb");
    CHECK(a.lines() == std::vector<std::string>{ "a", "$$", "x+y", "$$", "b" });
    CHECK(a.drawings().empty());
    CHECK(a.high() == Approx(5 * kPitch));
    a.key(kDown);   // (inside it, line by line as any text)
    CHECK(a.typedAt() == "a\n$$\n^x+y\n$$\nb");
    CHECK(a.lines().size() == 5);
    a.key(kDown);
    a.key(kDown);
    CHECK(a.typedAt() == "a\n$$\nx+y\n$$\n^b");
    CHECK(a.lines().size() == 2);
}

TEST_CASE("fold: Down enters at its start, Up at its end, whatever the goal x", "[core][decorate][boxes]")
{
    Boxed a("abcdefghij\n$$\nx+y\n$$\nabcdefghij", kFold, { { "F", drawing(20, 1, .5) } });
    a.click(90, 5);
    a.key(kDown);
    CHECK(a.typedAt() == "abcdefghij\n^$$\nx+y\n$$\nabcdefghij");
    a.click(10, 4 * kPitch + 5);   // (the last line, as shown with the block open: it folds)
    a.key(kUp);
    CHECK(a.typedAt() == "abcdefghij\n$$\nx+y\n$$^\nabcdefghij");
}

TEST_CASE("fold: a click takes the nearer edge; a selection over it keeps it, one from inside opens it", "[core][decorate][boxes]")
{
    Boxed a("a\n$$\nx+y\n$$\nb", kFold, { { "F", drawing() } });
    a.click(5, kPitch + 10);
    CHECK(a.typedAt() == "a\n^$$\nx+y\n$$\nb");
    a.click(200, 5);
    a.click(30, kPitch + 10);   // (its right half)
    CHECK(a.typedAt() == "a\n$$\nx+y\n$$^\nb");
    a.click(0, 5);
    a.now += 500;
    a.c.pointerDown(0, 5, a.now);
    a.c.pointerMove(8, kPitch + kBoxPitch + 5, a.now += 1);   // (to after "b")
    a.c.pointerUp(8, kPitch + kBoxPitch + 5, a.now += 1);
    CHECK(a.lines() == std::vector<std::string>{ "a", "b" });
    a.command("copy");
    CHECK(a.clip == "a\n$$\nx+y\n$$\nb");
    CHECK(fillsOf(a.runs(), kSelected).size() == 3);
    a.command("cut");
    CHECK(a.text() == "");
    a.command("undo");
    CHECK(a.text() == "a\n$$\nx+y\n$$\nb");
    a.click(0, 5);
    a.key(kDown);   // (into the block, then Shift+End, Shift+Down twice: out of it, the anchor at its start)
    a.key(kDown);
    a.key(kDown, true);
    a.key(kDown, true);
    CHECK(a.lines().size() == 5);   // (the anchor strictly inside: open, though the caret is past it)
}

TEST_CASE("fold: no box of its name, or one in error, leaves the paragraphs; the error's colour on them", "[core][decorate][boxes]")
{
    Boxed a("a\n$$\nx\n$$", kFold, json::object());
    CHECK(a.lines() == std::vector<std::string>{ "a", "$$", "x", "$$" });
    a.boxes({ { "F", { { "error", true } } } });
    const auto r = a.runs();
    REQUIRE(r.glyphs.size() == 6);
    CHECK(r.glyphs[0].ink != kError);
    for (size_t i = 1; i < 6; ++i) CHECK(r.glyphs[i].ink == kError);
    a.boxes({ { "F", drawing() } });
    CHECK(a.lines() == std::vector<std::string>{ "a" });
}

TEST_CASE("fold: a block unclosed by typing opens, and folds again once closed and left", "[core][decorate][boxes]")
{
    Boxed a("$$\nx\n$$\nb", kFold, { { "F", drawing() } });
    a.click(0, 5);
    a.key(kEnd, false, true);   // ("b")
    a.key(kUp);
    CHECK(a.lines().size() == 4);
    a.key(kEnd);
    a.key(kBackspace);
    CHECK(a.text() == "$$\nx\n$\nb");
    a.key(kDown);
    CHECK(a.lines().size() == 4);
    a.key(kUp);
    a.key(kEnd);
    a.type("$");
    CHECK(a.lines().size() == 4);   // (the caret still in it)
    a.key(kDown);
    CHECK(a.lines() == std::vector<std::string>{ "b" });
}

TEST_CASE("fold: one that reaches before the text, or into another, is passed over", "[core][decorate][boxes]")
{
    Boxed a("a\nb\nc", R"JS(({ spans: [], fold: { lines: text === "a" ? 5 : 1, box: "F" } }))JS", { { "F", drawing() } });
    CHECK(a.c.error == "");
    CHECK(a.lines() == std::vector<std::string>{ "c" });   // ("a b" folded; "b c" would reach into it)
}

TEST_CASE("boxes: the host's drawings are kept across a new root, bounded in number", "[core][decorate][boxes]")
{
    Boxed a("a $x$ b", kNear, kX);
    a.c.forget();
    a.frame();
    CHECK(a.drawings().size() == 1);
    json many = json::object();
    for (int i = 0; i < 20000; ++i) many["n" + std::to_string(i)] = drawing();
    a.boxes(many);
    CHECK(a.c.error.find("boxes") != std::string::npos);
}

TEST_CASE("fold: a box wider than the block it ends is scaled to it", "[core][decorate][boxes]")
{
    const char* inset = R"JS(state === null ? (text === "$$" ? { spans: [], state: 0 } : [])
        : text === "$$" ? { spans: [{ from: 0, to: 0, style: { block: { indent: 100, panel: { color: "#eeeeee", pad: 5 } } } }], fold: { lines: state + 1, box: "F" } }
        : { spans: [], state: state + 1 })JS";
    Boxed a("$$\nx\n$$", inset, { { "F", drawing(100, 2, 1) } });   // (1200 x 36 into 300: a quarter)
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("translate(100 ") != std::string::npos);
    CHECK(drawn[0].find("scale(10 0.6)") != std::string::npos);   // (300 / 30 across, 9 / 15 down)
    CHECK(fillsOf(a.runs(), 0xeeeeee).empty());
    CHECK(a.high() == Approx(kPitch));
}

TEST_CASE("fold: a decoration kept from another state folds nothing while the change is carried", "[core][decorate][boxes]")
{
    // blocks of "$$", a line of their own, "%%" - every closing line the same text -: it folds under a name made of what the lines before held
    const char* named = R"JS(state === null ? (text === "$$" ? { spans: [], state: [] } : [])
        : text === "%%" ? { spans: [], fold: { lines: state.length + 1, box: "F:" + state.join() } } : { spans: [], state: [...state, text] })JS";
    std::string document = "$$\nfirst\n%%";
    for (int i = 0; i < 150; ++i) document += "\nprose\n$$\nk" + std::to_string(i) + "\n%%";
    Area a(area(document, named, 400, 30000));   // (every block in sight)
    a.c.applyPatch({ { "#boxes", { { "F:first", drawing() } } } });
    for (int frame = 0; frame < 6; ++frame) {   // (from the first frame on, while later blocks are still to be asked)
        const auto drawn = a.drawings();
        REQUIRE(drawn.size() == 1);
        CHECK(drawn[0].find("<rect") == drawn[0].rfind("<rect"));   // (one box, the first block's alone)
    }
}

TEST_CASE("boxes: a span cut by others keeps their styles as text and is one box; hidden at its start it has none", "[core][decorate][boxes]")
{
    const char* bold = R"JS([{ from: 0, to: 4, style: { box: "B" } }, { from: 2, to: 3, style: { size: 24 } }])JS";
    Boxed a("abcd", bold, json::object());
    auto r = a.runs();
    REQUIRE(r.glyphs.size() == 4);
    CHECK(r.glyphs[0].size == 12);
    CHECK(r.glyphs[2].size == 24);
    CHECK(r.glyphs[3].size == 12);
    a.boxes({ { "B", drawing() } });
    CHECK(a.runs().glyphs.empty());
    CHECK(a.drawings().size() == 1);
    CHECK(a.high() == Approx(kBoxPitch));
    Boxed hidden("abcd", R"JS([{ from: 0, to: 4, style: { box: "B" } }, { from: 0, to: 2, style: { hidden: true } }])JS", { { "B", drawing() } });
    CHECK(hidden.lines() == std::vector<std::string>{ "cd" });
    CHECK(hidden.drawings().empty());
    // (hidden further on, the box takes it whole)
    Boxed inner("abcd", R"JS([{ from: 0, to: 4, style: { box: "B" } }, { from: 2, to: 4, style: { hidden: true } }])JS", { { "B", drawing() } });
    CHECK(inner.drawings().size() == 1);
    CHECK(inner.runs().glyphs.empty());
}

TEST_CASE("boxes: of box spans over one another the later is the box, the one it lies over is text", "[core][decorate][boxes]")
{
    Boxed a("abcdef", R"JS([{ from: 0, to: 6, style: { box: "A" } }, { from: 2, to: 4, style: { box: "B" } }])JS", { { "A", drawing() }, { "B", drawing() } });
    CHECK(a.lines() == std::vector<std::string>{ "abef" });
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("<rect") == drawn[0].rfind("<rect"));
}

TEST_CASE("boxes: a drawing's text on a line scrolled out past the input's edge is not drawn", "[core][decorate][boxes]")
{
    json worded = drawing(3, 4, 0);
    worded["svg"] = "<text x=\"1\" y=\"14\" font-size=\"4\">w</text>";
    worded["viewBox"] = { 0, 0, 30, 60 };
    std::string document = "$x$";
    for (int i = 0; i < 40; ++i) document += "\nline";
    Boxed a(document, kNear, { { "$x$", worded } });
    const auto texts = [&] {
        size_t n = 0;
        const ooidget::Frame f = a.frame();
        for (const auto& node : f.roots) {
            const auto scan = [&](const ooidget::DrawSegments& ss) {
                for (const auto& segment : ss)
                    if (segment.ops)
                        for (const auto& op : *segment.ops)
                            if (const auto* s = std::get_if<ooidget::SvgOp>(&op.as)) n += s->texts.size();
            };
            if (node.body) scan(*node.body);
            scan(node.text);
        }
        return n;
    };
    CHECK(texts() == 1);
    a.click(200, 100);
    a.c.wheel(200, 100, -0.5f, a.now);   // (the first line half out above)
    a.frame();
    CHECK(a.drawings().size() == 1);
    CHECK(texts() == 0);
}

TEST_CASE("boxes: past the faces kept for them a box stays text, and it is said", "[core][decorate][boxes]")
{
    // 4100 names, each in two sizes: more boxed faces than are kept; then a fold, which is asked before them
    const char* sized = R"JS(text === "$$" ? (state === null ? { spans: [], state: 0 } : { spans: [], fold: { lines: state + 1, box: "F" } })
        : state !== null ? { spans: [], state: state + 1 }
        : [{ from: 0, to: text.length, style: { box: "n" + (parseInt(text) % 4100), size: parseInt(text) < 4100 ? 12 : 13 } }])JS";
    std::string document;
    for (int i = 0; i < 8200; ++i) document += std::to_string(i) + "\n";
    document += "$$\nx\n$$\nlast";
    json given = { { "F", drawing() } };
    for (int i = 0; i < 4100; ++i) given["n" + std::to_string(i)] = drawing();
    Boxed a(document, sized, json::object());
    a.c.setBoxes(given);
    for (int frame = 0; frame < 200 && a.frame().animating; ++frame) {}
    a.click(200, 5);
    a.key(kEnd, false, true);
    const auto lines = a.lines();
    REQUIRE(lines.size() >= 5);
    CHECK(lines.back() == "last");   // (the fold, asked first, is drawn: every line after it in its place)
    CHECK(lines[lines.size() - 2] == "8199");
    CHECK(a.c.error.find("boxes") != std::string::npos);
}

// A box that would have to be scaled below its "minScale" to fit its line is not drawn: its stretch stays text.
TEST_CASE("boxes: one narrower lines would scale below its least scale stays its source", "[core][decorate][boxes]")
{
    json wide = drawing(20, 1, .5);   // (240 wide at 12, into 200: five sixths)
    wide["minScale"] = .8;
    Boxed a("a $x$ b", kNear, { { "$x$", wide } }, 200);
    CHECK(a.drawings().size() == 1);
    wide["minScale"] = .9;
    a.boxes({ { "$x$", wide } });
    CHECK(a.drawings().empty());
    CHECK(a.lines() == std::vector<std::string>{ "a $x$ b" });
    Boxed folded("$$\nx\n$$", kFold, { { "F", wide } }, 200);
    CHECK(folded.drawings().empty());
    CHECK(folded.lines() == std::vector<std::string>{ "$$", "x", "$$" });
    CHECK(folded.c.error == "");
}

// A fold from a place in its first paragraph: what is before it stays, on the box's line, at that paragraph's inset.
TEST_CASE("fold: from a place in its first paragraph, what is before it stays on the box's line", "[core][decorate][boxes]")
{
    // "- $$" opens it past the marker; the lines in it are inset further
    const char* item = R"JS(state === null ? (text === "- $$" ? { spans: [{ from: 0, to: 4, style: { block: { indent: 10 } } }], state: 0 } : [])
        : text === "$$" ? { spans: [], fold: { lines: state + 1, from: 2, box: "F" } } : { spans: [{ from: 0, to: 1, style: { block: { indent: 40 } } }], state: state + 1 })JS";
    Boxed a("- $$\nx\n$$\nb", item, { { "F", drawing() } });
    CHECK(a.lines() == std::vector<std::string>{ "- ", "b" });
    CHECK(a.high() == Approx(kBoxPitch + kPitch));
    const auto drawn = a.drawings();
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].find("translate(30 ") != std::string::npos);   // (its indent, then "- ")
    a.click(12, 5);   // (before the box, on the marker: into the paragraph, which opens it)
    CHECK(a.lines() == std::vector<std::string>{ "- $$", "x", "$$", "b" });
    a.key(kDown);
    a.key(kDown);
    a.key(kDown);
    CHECK(a.lines() == std::vector<std::string>{ "- ", "b" });
    a.key(kUp);
    CHECK(a.lines().size() == 4);
    CHECK(a.c.error == "");
}

// What a fold leaves of its first paragraph is room the box does not have: a wide one is scaled to what is left, and
// stays on that line - or, below its least scale, is not drawn.
TEST_CASE("fold: a wide box after a lead is scaled to the room left, on the lead's line", "[core][decorate][boxes]")
{
    const char* item = R"JS(state === null ? (text === "- $$" ? { spans: [], state: 0 } : [])
        : text === "$$" ? { spans: [], fold: { lines: state + 1, from: 2, box: "F" } } : { spans: [], state: state + 1 })JS";
    json wide = drawing(20, 1, .5);   // (240 wide at 12, into 200 less "- "'s 20)
    Boxed a("- $$\nx\n$$", item, { { "F", wide } }, 200);
    CHECK(a.lines() == std::vector<std::string>{ "- " });
    const float k = 180.f / 240;
    CHECK(a.high() == Approx(std::max(kPitch, 18 * k + .35f * 12)));
    wide["minScale"] = .8;   // (180 / 240 is below it, 200 / 240 above)
    a.boxes({ { "F", wide } });
    CHECK(a.drawings().empty());
    CHECK(a.lines() == std::vector<std::string>{ "- $$", "x", "$$" });
}

TEST_CASE("fold: a from past its paragraph is held to its end; a box it cuts is text in its own styles", "[core][decorate][boxes]")
{
    Boxed past("ab\nc", R"JS(text === "c" ? { spans: [], fold: { lines: 1, from: 99, box: "F" } } : [])JS", { { "F", drawing() } });
    CHECK(past.lines() == std::vector<std::string>{ "ab" });
    CHECK(past.drawings().size() == 1);
    // ("$x$" cut by the fold at 1, and by a red span at 1: "$" stays, in its own look, and its box takes no part)
    Boxed cut("$x$\nc", R"JS(text === "c" ? { spans: [], fold: { lines: 1, from: 1, box: "F" } }
        : [{ from: 0, to: 3, style: { box: "$x$" } }, { from: 1, to: 3, style: { color: "#ff0000" } }])JS",
              { { "F", drawing() }, { "$x$", drawing() } });
    CHECK(cut.lines() == std::vector<std::string>{ "$" });
    CHECK(cut.drawings().size() == 1);
    CHECK(cut.c.error == "");
}
