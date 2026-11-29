// EditWrap.h's lines on their own: breaking - at spaces and tabs, inside a word, never inside a surrogate pair -, caret
// stops, and the paragraphs an update keeps (counted in the units it measures).
#include <catch2/catch_test_macros.hpp>
#include "EditWrap.h"
#include <string>
#include <vector>

using namespace ooidget::wrap;

namespace {
// (each UTF-16 unit 10 across - a character above U+FFFF two, a surrogate pair -, each measured counted)
struct Units {
    size_t measured = 0;
    ooidget::typeset::Measure measure()
    {
        return [this](uint32_t, wchar_t) {
            ++measured;
            return ooidget::typeset::Ink{ 0, 10, 10 };
        };
    }
};
Layout laidOut(const std::string& text, float width, Units& units)
{
    Layout l;
    l.update(text, width, { 1 }, units.measure());
    return l;
}
std::vector<uint32_t> starts(const Layout& l)
{
    std::vector<uint32_t> s;
    for (const auto& line : l.lines()) s.push_back(line.byte0);
    return s;
}
const std::string kPair = "\xF0\x9F\x98\x80";   // (U+1F600: two units)
}

TEST_CASE("wrap: a surrogate pair that overflows a line it starts stays whole on it - no empty line after it", "[wrap]")
{
    Units u;
    const Layout alone = laidOut(kPair, 15, u);   // (the pair, 20 across, wider than the line)
    CHECK(starts(alone) == std::vector<uint32_t>{ 0 });
    const Layout later = laidOut("ab" + kPair, 15, u);   // ("a" / "b" / the pair)
    CHECK(starts(later) == std::vector<uint32_t>{ 0, 1, 2 });
    const Line& last = later.lines().back();
    CHECK(later.lineOf({ (uint32_t)(2 + kPair.size()), false }) == later.lines().size() - 1);   // (the caret after the pair: on the pair's line)
    CHECK(later.xOf(last, (uint32_t)(2 + kPair.size())) == 20);
    const Layout before = laidOut("a" + kPair, 25, u);   // (a, the pair's first unit fits, its second does not: the pair to the next line)
    CHECK(starts(before) == std::vector<uint32_t>{ 0, 1 });
}

TEST_CASE("wrap: a surrogate pair is one caret stop", "[wrap]")
{
    Units u;
    const Layout l = laidOut("x" + kPair + "y", 200, u);
    const Line& line = l.lines().front();
    CHECK(l.nearest(line, 19).byte == 1);   // (before the pair, at 10)
    CHECK(l.nearest(line, 22).byte == 5);   // (not its middle at 20: after it, at 30)
    CHECK(l.xOf(line, 5) == 30);
}

TEST_CASE("wrap: a line breaks after a tab as after a space", "[wrap]")
{
    Units u;
    const Layout l = laidOut("aaaa\tbbbbbbb", 100, u);   // ("aaaa\t" 50, the b's 70 more)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 5 });
    CHECK(l.lines().front().end == End::Space);
    CHECK(l.extent(l.lines().front()) == 40);   // (the tab hangs)
}

TEST_CASE("wrap: an update measures only the paragraphs it has not seen - a delete none, a paste its new ones", "[wrap]")
{
    Units u;
    Layout l;
    const auto update = [&](const std::string& t) {
        const size_t before = u.measured;
        l.update(t, 200, { 1 }, u.measure());
        return u.measured - before;
    };
    CHECK(update("p1\np2\np3\np4") == 8);   // (each paragraph's two units)
    CHECK(update("p1\np3\np4") == 0);   // (p2 deleted)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 3, 6 });
    CHECK(update("p1\nx\ny\np3\np4") == 2);   // (two paragraphs pasted between)
    CHECK(update("p1\npx\nyx\ny3\np4") == 6);   // (a paste inside one: the paragraphs it made)
    CHECK(update("p4\np1") == 0);   // (reordered: each found among the old)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 3 });
    CHECK(update("p4\np1") == 0);
    l.update("p4\np1", 200, { 2 }, u.measure());   // (another style: all measured again)
    CHECK(u.measured == 8 + 2 + 6 + 4);
}

TEST_CASE("wrap: a line broken at a soft hyphen - its last caret stop after the hyphen drawn there", "[wrap]")
{
    Units u;
    const Layout l = laidOut("ab\xC2\xAD"
                             "cd",
                             35, u);   // ("ab-" 30 / "cd")
    REQUIRE(l.lines().size() == 2);
    const Line& first = l.lines().front();
    CHECK(first.hyphen == 10);
    CHECK(l.xOf(first, 4) == 30);   // (after the '-', drawn at 20)
    CHECK(l.extent(first) == 30);
    const Caret end = l.nearest(first, 29);
    CHECK(end.byte == 4);
    CHECK(end.upstream);
    CHECK(l.nearest(first, 21).byte == 2);   // (before the soft hyphen: before the '-')
}

TEST_CASE("wrap: a line broken inside a word - its end and the next line's start are one byte, told apart by affinity", "[wrap]")
{
    Units u;
    const Layout l = laidOut("abcdefghijklmno", 100, u);
    REQUIRE(l.lines().size() == 2);
    CHECK(l.lines().front().end == End::Word);
    CHECK(l.lineOf({ 10, true }) == 0);
    CHECK(l.lineOf({ 10, false }) == 1);
    const Caret end = l.nearest(l.lines().front(), 200);
    CHECK(end.byte == 10);
    CHECK(end.upstream);
    CHECK_FALSE(l.nearest(l.lines()[1], 0).upstream);
}

TEST_CASE("wrap: hidden units take no room and break no line; a caret stops at their stretch's edges only", "[wrap][decorate]")
{
    Units u;
    Layout l;
    const std::string text = "aaaa ## bbbb";   // ("## " hidden)
    Source s;
    s.runs = { { std::string_view(text).substr(0, 5), { 1 }, 0 }, { std::string_view(text).substr(5, 3), { 2, 0, 0, false, 0, true }, 1 }, { std::string_view(text).substr(8), { 1 }, 0 } };
    l.update(text, 90, 1, s, u.measure());
    CHECK(u.measured == 9);   // (the hidden units never measured)
    REQUIRE(l.lines().size() == 1);   // (90 across: the nine seen)
    const Line& line = l.lines().front();
    CHECK(l.xOf(line, 5) == 50);
    CHECK(l.xOf(line, 8) == 50);
    CHECK(l.stopAt(5));
    CHECK_FALSE(l.stopAt(6));
    CHECK_FALSE(l.stopAt(7));
    CHECK(l.stopAt(8));
    CHECK(l.nearest(line, 50).byte == 5);
    l.update(text, 50, 2, s, u.measure());   // (narrower: broken after the space before the hidden stretch, never at its own)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 5 });
}

TEST_CASE("wrap: a line as tall as its tallest visible run; blocks inset and space paragraphs, a panel shared", "[wrap][decorate]")
{
    Units u;
    Layout l;
    const std::string text = "ab\ncd\n\nef";
    Source s;
    s.runs = { { std::string_view(text).substr(0, 1), { 1 }, 0 },
               { std::string_view(text).substr(1, 2), { 2 }, 1 },
               { std::string_view(text).substr(3, 4), { 3, 0, 0, false, 0, true }, 2 },
               { std::string_view(text).substr(7), { 1 }, 0 } };
    s.boxes = { { 10, 7, 2, false }, { 30, 21, 6, false }, { 50, 35, 10, true } };
    s.blocks = { { 0, 0, 1, 2 }, { 20, 5, 0, 0, 4, 1, 0 }, { 20, 5, 0, 0, 4, 1, 1 }, { 0, 0, 3, 0 } };
    l.update(text, 100, 1, s, u.measure());
    const auto& lines = l.lines();
    REQUIRE(lines.size() == 4);
    CHECK(lines[0].height == 30);
    CHECK(lines[0].ascent == 21);
    CHECK(lines[0].top == 1);
    CHECK(lines[1].height == 50);   // (nothing visible on it: its hidden run's)
    CHECK(lines[1].top == 37);   // (1 + 30 + 2, and the panel's pad)
    CHECK(lines[1].left == 20);
    CHECK(lines[2].height == 30);   // (empty: its block's)
    CHECK(lines[3].height == 10);
    CHECK(lines[3].top == 37 + 50 + 30 + 4 + 3);
    CHECK(l.contentHeight() == 134);
    REQUIRE(l.panels().size() == 1);
    CHECK(l.panels()[0].top == 33);
    CHECK(l.panels()[0].bottom == 121);
    CHECK(l.lineAt(0) == 0);
    CHECK(l.lineAt(40) == 1);
    CHECK(l.lineAt(1000) == 3);
}

TEST_CASE("wrap: a line too narrow for a unit still starts only at a caret stop, never inside a hidden stretch", "[wrap][decorate]")
{
    Units u;
    Layout l;
    const std::string text = "axyzbc<<<<d";
    const auto part = [&](size_t from, size_t n, bool hidden) {
        return ooidget::typeset::Run{ std::string_view(text).substr(from, n), { hidden ? 2u : 1u, 0, 0, false, 0, hidden }, hidden ? 1u : 0u };
    };
    Source s;
    s.runs = { part(0, 1, false), part(1, 3, true), part(4, 2, false), part(6, 4, true), part(10, 1, false) };
    for (const float width : { -50.f, 0.f, 5.f, 15.f }) {
        INFO(width);
        l.update(text, width, (uint64_t)(width + 100), s, u.measure());
        for (const Line& line : l.lines()) CHECK(l.stopAt(line.byte0));
    }
}

TEST_CASE("wrap: the line at a y in the space above a block is that block's", "[wrap][decorate]")
{
    Units u;
    Layout l;
    Source s;
    const std::string text = "ab\ncd";
    s.runs = { { text, { 1 }, 0 } };
    s.boxes = { { 10, 7, 2, false } };
    s.blocks = { { 0, 0, 0, 5 }, { 0, 0, 8, 0, 4, 1 } };
    l.update(text, 100, 1, s, u.measure());
    CHECK(l.lineAt(12) == 0);   // (the first's space after it)
    CHECK(l.lineAt(16) == 1);   // (the second's space before)
    CHECK(l.lineAt(24) == 1);   // (its panel's pad)
}
