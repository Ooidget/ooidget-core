// EditWrap.h's lines on their own: breaking - at spaces and tabs, inside a word, never inside a surrogate pair -, caret
// stops, and the paragraphs an update keeps.
#include <catch2/catch_test_macros.hpp>
#include "EditWrap.h"
#include <string>
#include <vector>

using namespace ooidget::wrap;

namespace {
// (each UTF-8 character one unit 10 across - one above U+FFFF two, a surrogate pair, its second with the first's byte)
struct Units {
    size_t measured = 0;
    void operator()(Para& p)
    {
        ++measured;
        const std::string& s = p.src;
        for (size_t i = 0; i < s.size();) {
            const auto lead = (unsigned char)s[i];
            const size_t n = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
            for (size_t u = 0; u < (n == 4 ? 2u : 1u); ++u) {
                const wchar_t ch = n == 4 ? (wchar_t)(u ? 0xDC00 : 0xD800) : (wchar_t)lead;
                p.glyphs.push_back({ ch, (float)p.glyphs.size() * 10, 10 });
                p.bytes.push_back((uint32_t)i);
            }
            i += n;
        }
        p.bytes.push_back((uint32_t)s.size());
    }
};
Layout laidOut(const std::string& text, float width, Units& units)
{
    Layout l;
    l.update(text, width, 1, [&](Para& p) { units(p); });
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
        l.update(t, 200, 1, [&](Para& p) { u(p); });
        return u.measured - before;
    };
    CHECK(update("p1\np2\np3\np4") == 4);
    CHECK(update("p1\np3\np4") == 0);   // (p2 deleted)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 3, 6 });
    CHECK(update("p1\nx\ny\np3\np4") == 2);   // (two paragraphs pasted between)
    CHECK(update("p1\npx\nyx\ny3\np4") == 3);   // (a paste inside one: the paragraphs it made)
    CHECK(update("p4\np1") == 0);   // (reordered: each found among the old)
    CHECK(starts(l) == std::vector<uint32_t>{ 0, 3 });
    CHECK(update("p4\np1") == 0);
    l.update("p4\np1", 200, 2, [&](Para& p) { u(p); });   // (another style: all measured again)
    CHECK(u.measured == 4 + 2 + 3 + 2);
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
