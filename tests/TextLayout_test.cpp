// TextLayout.h on its own, with exact widths from tables: greedy and optimal (Knuth-Plass) breaking, justification, soft
// hyphens, surrogate pairs, forced breaks, the greedy fallback, and the paragraphs a prepare keeps.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "TextLayout.h"
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace ooidget::typeset;
using Catch::Matchers::WithinAbs;

namespace {
// each run's advances: a unit's from its table, any other's the table's default; every call counted
struct Tables {
    struct Table {
        float other = 10;
        std::map<wchar_t, float> by;
    };
    std::vector<Table> runs;
    size_t measured = 0;
    Measure measure()
    {
        return [this](uint32_t run, wchar_t ch) {
            ++measured;
            const Table& t = runs.at(run);
            const auto it = t.by.find(ch);
            const float a = it == t.by.end() ? t.other : it->second;
            return Ink{ 0, a, a };
        };
    }
};
const Tables::Table kEven{ 10, { { L' ', 10.f } } };   // (letters and spaces 10)
const Tables::Table kNarrow{ 10, { { L' ', 6.f } } };   // (spaces 6)
const std::string kShy = "\xC2\xAD";
const std::string kPair = "\xF0\x9F\x98\x80";   // (U+1F600: two units)

struct Laid {
    Tables tables;
    Prepared prepared;
    std::vector<Line> lines;
};
Laid layOut(const std::vector<std::pair<std::string, Tables::Table>>& runs, float width, const Options& o = {})
{
    Laid l;
    std::vector<Run> rs;
    for (const auto& [text, table] : runs) {
        l.tables.runs.push_back(table);
        rs.push_back({ text, { (uint64_t)l.tables.runs.size() } });
    }
    l.prepared.prepare(rs, l.tables.measure());
    l.lines = l.prepared.layout(width, o);
    return l;
}
std::vector<uint32_t> starts(const std::vector<Line>& lines)
{
    std::vector<uint32_t> s;
    for (const auto& l : lines) s.push_back(l.start);
    return s;
}
Options optimal(bool justify = true)
{
    Options o;
    o.breaking = Breaking::Optimal;
    o.justify = justify;
    return o;
}
Options justified()
{
    Options o;
    o.justify = true;
    return o;
}
// (letters 10 and spaces 6, 250 wide: greedy fills its first line to 248 and leaves its second at 230; total fit sets
// 232 and 246, both decent - the suite's case)
const std::string kClassic = "a to well the I of a brave o an in old a tender bright fair seven happy lines";
}

TEST_CASE("text: given breaks are the lines, whatever the width - spaces before a start hang, a start in a word breaks it", "[text]")
{
    Options o;
    o.breaking = Breaking::Given;
    // (units: "ab cd" 0-4, a line feed at 5, "efgh" 6-9: starts 3 - after a space -, 8 - inside a word -, 2 - not after
    //  the one before -, 20 - past the text - and 5 - the line feed's own place, its paragraph's end)
    o.starts = { 3, 8, 2, 20, 5 };
    Laid l = layOut({ { "ab cd\nefgh", kEven } }, 1000, o);
    CHECK(starts(l.lines) == std::vector<uint32_t>{ 0, 3, 6, 8 });
    REQUIRE(l.lines.size() == 4);
    CHECK(l.lines[0].end == 2);   // (its space hangs)
    CHECK(l.lines[0].ending == End::Space);
    CHECK_THAT(l.lines[0].width, WithinAbs(20, 1e-4));
    CHECK(l.lines[1].ending == End::Paragraph);
    CHECK(l.lines[2].ending == End::Word);
    CHECK(l.lines[2].end == 8);
    o.starts = {};
    CHECK(starts(layOut({ { "ab cd\nefgh", kEven } }, 10, o).lines) == std::vector<uint32_t>{ 0, 6 });   // (none: line feeds only)
}

TEST_CASE("text: a given break right after a soft hyphen ends its line at a hyphen, in its width", "[text]")
{
    Options o;
    o.breaking = Breaking::Given;
    o.justify = true;
    // (units: "ab" 0-1, a soft hyphen 2, "cd" 3-4: the start 3 follows the soft hyphen)
    o.starts = { 3 };
    Laid l = layOut({ { "ab" + kShy + "cd", kEven } }, 1000, o);
    REQUIRE(l.lines.size() == 2);
    CHECK(l.lines[0].ending == End::Hyphen);
    CHECK_THAT(l.lines[0].width, WithinAbs(30, 1e-4));   // ("ab" and the hyphen: 10 each)
    CHECK(l.lines[1].ending == End::Paragraph);
    // (a start elsewhere in the word - before the soft hyphen, or a unit past it -: no hyphen)
    for (const uint32_t elsewhere : { 2u, 4u }) {
        o.starts = { elsewhere };
        CHECK(layOut({ { "ab" + kShy + "cd", kEven } }, 1000, o).lines[0].ending == End::Word);
    }
}

TEST_CASE("text: a Knuth-Plass paragraph breaks where total fit puts its lines, not first fit", "[text]")
{
    const Laid greedy = layOut({ { kClassic, kNarrow } }, 250, justified());
    const Laid best = layOut({ { kClassic, kNarrow } }, 250, optimal());
    CHECK(starts(greedy.lines) == std::vector<uint32_t>{ 0, 29, 55 });
    CHECK(starts(best.lines) == std::vector<uint32_t>{ 0, 27, 55 });
    REQUIRE(best.lines.size() == 3);
    CHECK(best.lines[0].width == 232);
    CHECK(best.lines[1].width == 246);
    CHECK_THAT(best.lines[0].delta, WithinAbs(18. / 7, 1e-5));   // (7 spaces share 18)
    CHECK_THAT(best.lines[1].delta, WithinAbs(4. / 6, 1e-5));
    CHECK(best.lines[2].delta == 0);   // (the last line ragged)
    CHECK(best.lines[0].next == 27);   // (its space hangs)
    CHECK(best.lines[0].end == 26);
}

TEST_CASE("text: total fit shrinks a line to take one more word; a shrunk line is set to the width unjustified too", "[text]")
{
    for (const bool justify : { true, false }) {
        const Laid l = layOut({ { "a a a to the a", kEven } }, 110, optimal(justify));
        CHECK(starts(l.lines) == std::vector<uint32_t>{ 0, 13 });
        CHECK(l.lines[0].width == 120);
        CHECK_THAT(l.lines[0].delta, WithinAbs(-2.5, 1e-6));   // (4 spaces shrink by 10: r = -0.75)
    }
}

TEST_CASE("text: an overfull word - greedy breaks inside it; optimal's final pass sets it whole on a line of its own", "[text]")
{
    const Laid broken = layOut({ { "abcdefghijkl", kEven } }, 50, justified());
    CHECK(starts(broken.lines) == std::vector<uint32_t>{ 0, 5, 10 });
    CHECK(broken.lines[0].ending == End::Word);
    const Laid alone = layOut({ { "abcdefghijkl", kEven } }, 50, optimal());
    REQUIRE(alone.lines.size() == 1);
    CHECK(alone.lines[0].width == 120);   // (overfull: past the box)
    const Laid inText = layOut({ { "an extraordinarily long word", kEven } }, 100, optimal());
    CHECK(starts(inText.lines) == std::vector<uint32_t>{ 0, 3, 19 });   // ("an" / "extraordinarily" / "long word")
    CHECK(inText.lines[1].width == 150);
    CHECK(inText.lines[1].ending == End::Space);
}

TEST_CASE("text: past the bound of 1024 starts, the costliest are dropped - the paragraph's start, the cheapest, kept", "[text]")
{
    std::string words;   // (10 000 one-letter words, 199 990 wide: some 2 400 starts are feasible at once in a box that holds them all)
    for (int w = 0; w < 10000; ++w) words += w ? " a" : "a";
    const Laid l = layOut({ { words, kEven } }, 200000, optimal());
    REQUIRE(l.lines.size() == 1);   // (one line, as the search with no bound gives)
    CHECK(l.lines[0].width == 199990);
}

TEST_CASE("text: an overfull line's spaces shrink by their shrink at most - the line overflows", "[text]")
{
    Options o = optimal();
    o.tolerance = o.finalTolerance = 10;   // (no line from a later start is feasible: the overfull one is from the start)
    const Laid l = layOut({ { "a b cccccccccccc", kEven } }, 50, o);
    REQUIRE(l.lines.size() == 1);
    CHECK(l.lines[0].width == 160);
    CHECK_THAT(l.lines[0].delta, WithinAbs(-10. / 3, 1e-5));   // (its one space shrunk by a third, not by 110)
}

TEST_CASE("text: a single word is one line at its natural width", "[text]")
{
    for (const Options& o : { Options{}, optimal() }) {
        const Laid l = layOut({ { "word", kEven } }, 100, o);
        REQUIRE(l.lines.size() == 1);
        CHECK(l.lines[0].width == 40);
        CHECK(l.lines[0].end == 4);
        CHECK(l.lines[0].ending == End::Paragraph);
        CHECK(l.lines[0].delta == 0);
    }
}

TEST_CASE("text: a surrogate pair is never split - to the next line whole, or whole on a line it begins", "[text]")
{
    const Laid moved = layOut({ { "a" + kPair, kEven } }, 25);   // (its first unit fits, its second does not)
    CHECK(starts(moved.lines) == std::vector<uint32_t>{ 0, 1 });
    const Laid kept = layOut({ { kPair + kPair, kEven } }, 15);
    CHECK(starts(kept.lines) == std::vector<uint32_t>{ 0, 2 });
    CHECK(kept.lines[0].width == 20);
    CHECK(kept.prepared.paragraph(0).bytes == std::vector<uint32_t>{ 0, 0, 4, 4, 8 });
}

TEST_CASE("text: a soft hyphen - taken, its hyphen shown and counted; not taken, nothing", "[text]")
{
    Tables::Table hy = kEven;
    hy.by[L'-'] = 10;
    const Laid taken = layOut({ { "hyph" + kShy + "enation of words", hy } }, 70);
    REQUIRE(taken.lines.size() == 4);
    CHECK(taken.lines[0].ending == End::Hyphen);
    CHECK(taken.lines[0].end == 5);   // (after the soft hyphen)
    CHECK(taken.lines[0].next == 5);
    CHECK(taken.lines[0].width == 50);   // ("hyph" and the hyphen)
    CHECK(taken.lines[1].width == 70);   // ("enation")
    const Laid not_ = layOut({ { "hyph" + kShy + "enation", hy } }, 200);
    REQUIRE(not_.lines.size() == 1);
    CHECK(not_.lines[0].width == 110);   // (the soft hyphen no advance)
    CHECK(not_.prepared.paragraph(0).glyphs[5].x == 40);
    const Laid tooWide = layOut({ { "aaaa" + kShy + "bbbb", hy } }, 45);   // ("aaaa-" 50: not taken; broken inside the word)
    CHECK(tooWide.lines[0].ending == End::Word);
    CHECK(starts(tooWide.lines) == std::vector<uint32_t>{ 0, 5 });
    const Laid best = layOut({ { "hyph" + kShy + "enation of words", hy } }, 70, optimal());
    CHECK(best.lines[0].ending == End::Hyphen);
}

TEST_CASE("text: justified, every line but a paragraph's last is set to the width - greedy lines too", "[text]")
{
    const Laid l = layOut({ { "the old sea and the red wind", kEven } }, 120, justified());
    REQUIRE(l.lines.size() == 3);
    CHECK(l.lines[0].delta == 5);   // ("the old sea" 110, 2 spaces)
    CHECK(l.lines[1].delta == 5);
    CHECK(l.lines[2].delta == 0);   // (ragged)
    CHECK(l.lines[2].width == 40);
    const Laid left = layOut({ { "the old sea and the red wind", kEven } }, 120);
    CHECK(left.lines[0].delta == 0);
}

TEST_CASE("text: a forced break - each paragraph on its own, its last line not justified, units counted across", "[text]")
{
    const Laid l = layOut({ { "aa aa\naa aa aa aa", kEven } }, 75, justified());
    REQUIRE(l.lines.size() == 3);
    CHECK(starts(l.lines) == std::vector<uint32_t>{ 0, 6, 12 });
    CHECK(l.lines[0].delta == 0);   // (before the line feed)
    CHECK(l.lines[1].para == 1);
    CHECK(l.lines[1].delta == 25);
    CHECK(l.prepared.unitOf(1) == 6);
    CHECK(l.prepared.byteOf(1) == 6);
}

TEST_CASE("text: when no breaking fits the tolerance, the final pass breaks it at finalTolerance; greedy only after that", "[text]")
{
    Options strict = optimal();
    strict.tolerance = 10;
    const Laid final = layOut({ { "aa aa aa aa aa aa aa", kEven } }, 75, strict);
    CHECK(starts(final.lines) == std::vector<uint32_t>{ 0, 9, 18 });   // (as a first pass at 800 breaks it)
    Options loose = optimal();
    loose.tolerance = 800;
    CHECK(starts(layOut({ { "aa aa aa aa aa aa aa", kEven } }, 75, loose).lines) == starts(final.lines));
    const Laid classic = layOut({ { kClassic, kNarrow } }, 130, optimal());   // (TeX's tolerances: nothing within 200)
    CHECK(starts(classic.lines) == std::vector<uint32_t>{ 0, 14, 27, 41, 55, 66 });
    strict.finalTolerance = 10;
    const Laid greedy = layOut({ { "aaa aa", kEven } }, 58, strict);   // (its one line too tight for 10: no pass finds it)
    CHECK(starts(greedy.lines) == std::vector<uint32_t>{ 0, 4 });
}

TEST_CASE("text: a character whose UTF-8 sequence runs across two runs is decoded once, in the run it starts in", "[text]")
{
    const Laid l = layOut({ { "\xC3", kEven }, { "\xA9 x", kEven } }, 200);   // (U+00E9 split after its lead byte)
    const Paragraph& p = l.prepared.paragraph(0);
    REQUIRE(p.glyphs.size() == 3);
    CHECK(p.glyphs[0].ch == 0xE9);
    CHECK(p.glyphs[0].run == 0);
    CHECK(p.glyphs[1].ch == L' ');
    CHECK(p.glyphs[1].run == 1);
    CHECK(p.bytes == std::vector<uint32_t>{ 0, 2, 3, 4 });
}

TEST_CASE("text: each run measured in its own style - a bold run's wider advances", "[text]")
{
    const Laid l = layOut({ { "aa ", kEven }, { "BBBB", { 14, { { L' ', 12.f } } } }, { " cc dd", kEven } }, 100);
    REQUIRE(l.lines.size() == 2);
    CHECK(l.lines[0].width == 86);   // ("aa " 30, "BBBB" 56)
    CHECK(l.lines[0].end == 7);
    const Paragraph& p = l.prepared.paragraph(0);
    CHECK(p.glyphs[3].run == 1);
    CHECK(p.glyphs[7].run == 2);
}

TEST_CASE("text: a tab breaks a line as a space does; trailing spaces are not counted", "[text]")
{
    const Laid tab = layOut({ { "aaaa\tbbbbbbb", kEven } }, 100);
    CHECK(starts(tab.lines) == std::vector<uint32_t>{ 0, 5 });
    CHECK(tab.lines[0].ending == End::Space);
    const Laid trailing = layOut({ { "aa bb   ", kEven } }, 200, justified());
    REQUIRE(trailing.lines.size() == 1);
    CHECK(trailing.lines[0].width == 50);
    CHECK(trailing.lines[0].next == 8);
}

TEST_CASE("text: a prepare keeps the paragraphs it has seen - an edit measures its own, a resize nothing", "[text]")
{
    Tables t;
    t.runs.push_back(kEven);
    Prepared p;
    const auto prepare = [&](const std::string& text) {
        const size_t before = t.measured;
        p.prepare({ { text, { 1 } } }, t.measure());
        return t.measured - before;
    };
    CHECK(prepare("aa bb\ncc dd\nee ff") == 15);
    const std::vector<Line> first = p.layout(30, optimal());
    CHECK(prepare("aa bb\ncc dX\nee ff") == 5);   // (the one paragraph typed into)
    CHECK(prepare("aa bb\nee ff") == 0);   // (one deleted)
    CHECK(prepare("ee ff\naa bb") == 0);   // (reordered)
    const size_t before = t.measured;
    const std::vector<Line> narrow = p.layout(30, optimal()), wide = p.layout(200, optimal());
    CHECK(t.measured == before);   // (a resize: arithmetic only)
    CHECK(narrow.size() == 4);
    CHECK(wide.size() == 2);
    CHECK(wide[1].start == 6);
    p.prepare({ { "ee ff\naa bb", { 2 } } }, t.measure());   // (another style: measured again)
    CHECK(t.measured == before + 10);
    CHECK(first.size() == 6);
}

TEST_CASE("text: an empty text is one empty line", "[text]")
{
    const Laid l = layOut({ { "", kEven } }, 100, optimal());
    REQUIRE(l.lines.size() == 1);
    CHECK(l.lines[0].start == 0);
    CHECK(l.lines[0].end == 0);
    CHECK(l.lines[0].width == 0);
}

// --- inline boxes (layers.md's "Inline boxes") ----------------------------------------------------------------------

namespace {
// "ab " in a run, a box of `width` over `text`, " cd" in a third
struct Boxed {
    Tables tables;
    Prepared prepared;
    std::vector<Line> lines;
};
Boxed boxed(const std::string& text, float boxWidth, float width, const Options& o = {}, const std::string& after = " cd")
{
    Boxed b;
    b.tables.runs = { kEven, kEven, kEven };
    Style box{ 2 };
    box.boxed = true;
    box.boxWidth = boxWidth;
    b.prepared.prepare({ { "ab ", { 1 } }, { text, box }, { after, { 3 } } }, b.tables.measure());
    b.lines = b.prepared.layout(width, o);
    return b;
}
}

TEST_CASE("text: an inline box is one unbreakable unit of its width: no break, stop or measure inside it", "[text]")
{
    // "ab " 30, the box 50 over "x + y", " cd" 30
    const auto b = boxed("x + y", 50, 80);
    CHECK(starts(b.lines) == std::vector<uint32_t>{ 0, 9 });   // (after the box and its space, never at a space inside it)
    CHECK_THAT(b.lines[0].width, WithinAbs(80, 1e-4));
    CHECK(b.lines[0].spaces == 1);
    CHECK(b.tables.measured == 6);   // ("ab " and " cd")
    const Paragraph& p = b.prepared.paragraph(0);
    for (uint32_t k = 4; k < 8; ++k) CHECK_FALSE(p.stop(k));
    CHECK(p.stop(3));
    CHECK(p.stop(8));
    const LineStops s = stopsOf(p, b.lines[0], 0);
    CHECK(s.nearest(40) == 3);   // (the box's left half: before it)
    CHECK(s.nearest(70) == 8);
    CHECK(b.prepared.wordAt(3) == std::pair<uint32_t, uint32_t>{ 3, 8 });
    CHECK(b.prepared.text(3, 8) == "x + y");
}

TEST_CASE("text: a given break inside a box is passed over", "[text]")
{
    Options o;
    o.breaking = Breaking::Given;
    o.starts = { 5, 9 };
    CHECK(starts(boxed("x + y", 50, 80, o).lines) == std::vector<uint32_t>{ 0, 9 });
}

TEST_CASE("text: a box wider than the line stands on a line of its own; its line feeds end no paragraph", "[text]")
{
    for (const Options& o : { Options{}, optimal() }) {
        const auto b = boxed("x\ny", 200, 100, o);
        CHECK(b.prepared.size() == 1);
        CHECK(starts(b.lines) == std::vector<uint32_t>{ 0, 3, 7 });
        CHECK_THAT(b.lines[1].width, WithinAbs(200, 1e-4));
        CHECK(b.prepared.text(0, b.prepared.units()) == "ab x\ny cd");
    }
}

TEST_CASE("text: a box with no space around it stays in its word, and the word breaks at its edges only", "[text]")
{
    Tables t;
    t.runs = { kEven, kEven, kEven };
    Style box{ 2 };
    box.boxed = true;
    box.boxWidth = 60;
    Prepared p;
    p.prepare({ { "(", { 1 } }, { "q q", box }, { ")", { 3 } } }, t.measure());
    CHECK(starts(p.layout(65, {})) == std::vector<uint32_t>{ 0, 1, 4 });
    CHECK(p.wordAt(1) == std::pair<uint32_t, uint32_t>{ 0, 5 });
}
