#pragma once
// Paragraph layout (layers.md's "Paragraph layout"), in two steps after Pretext's: prepare - a text's runs split into
// paragraphs at its line feeds, each UTF-16 unit measured once in its own run's style and placed, the break
// opportunities found - and layout, arithmetic over those widths alone: greedy (first fit, as editing keeps it) or
// optimal (Knuth and Plass's total fit, the active-node search), justified or not. A resize only lays out again; an edit
// measures again only the paragraphs it changed. The lines are a function of the measured widths, so two runtimes that
// measure alike break alike. Geometry only, in the units measured in: the measure and the drawing are the caller's
// (Core.cpp's paragraphs and multi-line inputs, EditWrap.h's editing).
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ooidget::typeset {

struct Ink { float left = 0, right = 0, advance = 0; };

inline constexpr wchar_t softHyphen = 0xAD;   // (U+00AD: a break opportunity, shown as a hyphen-minus only when broken at)
// (a unit no line draws unless it breaks there - a soft hyphen, then a hyphen-minus -, and which has no advance: the rule a
// paragraph's lines, a multi-line input's and a line of runs all follow)
inline constexpr bool unbrokenHidden(wchar_t ch) { return ch == softHyphen; }

// A run's style as its units are placed: key - everything that places its units, hashed by the caller: its face, size,
// weight and italic, and its spacing, gap and optical too (a prepare keeps a paragraph by its runs' keys: another key is
// measured and placed again) -, and its letterSpacing - or, kern "optical", the gap between two inks
struct Style {
    uint64_t key = 0;
    float spacing = 0, gap = 0;
    bool optical = false;
    float tab = 0;   // (a tab's stops, this far apart from its paragraph's start: it advances to the next; 0: its glyph's own advance)
    bool hidden = false;   // (its units take no room and are no break opportunity; no caret stop between two of them)
    // (an inline box: the run's units are one, boxWidth wide - no break opportunity and no caret stop among them, none of
    // them measured or drawn as text; a line feed among them ends no paragraph)
    bool boxed = false;
    float boxWidth = 0;
};

// (a run numbered by its place among prepare's runs)
inline constexpr uint32_t ownNumber = UINT32_MAX;

// A run: its text (UTF-8; a byte that is not well formed taken as Latin-1) in its style, and the number its units are
// given - its place among the runs, or the caller's own (a style's, shared by many runs: a paragraph keeps its units
// whatever runs come before it)
struct Run {
    std::string_view text;
    Style style;
    uint32_t number = ownNumber;
};

// (one UTF-16 unit's ink in the style of the run of that number)
using Measure = std::function<Ink(uint32_t run, wchar_t unit)>;

// a unit as placed: its origin from its paragraph's start, its advance (a soft hyphen's and a hidden unit's 0; a box's
// first unit's the box's width, its others' 0), its run's number, whether it is hidden, in a box, and after a box's first
// (all in one word: a unit stays 16 bytes - a long text's are thousands)
struct Glyph {
    wchar_t ch = 0;
    uint32_t run : 29 = 0;
    uint32_t hidden : 1 = 0;
    uint32_t boxed : 1 = 0;
    uint32_t inner : 1 = 0;
    float x = 0, advance = 0;
};

// (a count of spaces and tabs, and their advances: before a unit, from its paragraph's start)
struct Spaces {
    uint32_t count = 0;
    float width = 0;
};

// A break opportunity: where the line that breaks there ends (past its last unit drawn) and the next begins, and the
// spaces before each. A space's: before a run of spaces and tabs, the next after it; a soft hyphen's: after it, with the
// hyphen's advance; the paragraph's end: before its trailing spaces. (A hyphenator, later, adds Hyphen breaks inside words
// with no unit of their own: end and next the same unit.)
enum class Kind : uint8_t { Space, Hyphen, End };
struct Break {
    uint32_t end = 0, next = 0;
    Kind kind = Kind::End;
    float hyphen = 0;
    Spaces atEnd, atNext;
};

// A paragraph as prepared: its text (its runs' pieces, each piece's end byte, run and style key: what an unchanged one is
// matched by), its units as placed, each unit's byte in its text (and the text's size after them), its breaks in order -
// the last its end
struct Paragraph {
    struct Piece {
        uint32_t end = 0, run = 0;
        uint64_t key = 0;
        bool operator==(const Piece&) const = default;
    };
    std::string text;
    std::vector<Piece> pieces;
    std::vector<Glyph> glyphs;
    std::vector<uint32_t> bytes;   // (a surrogate pair's second unit has its first's byte: not a caret stop)
    std::vector<Break> breaks;
    float origin(uint32_t k) const { return k < glyphs.size() ? glyphs[k].x : right((uint32_t)glyphs.size()); }
    float right(uint32_t k) const { return k == 0 ? 0 : glyphs[k - 1].x + glyphs[k - 1].advance; }   // (the end of the advance before unit k)
    // (a caret stop before unit k: a character's start, not between two hidden units - a hidden stretch's edges are -, nor
    // inside a box)
    bool stop(uint32_t k) const { return k == 0 || k >= glyphs.size() || (bytes[k] != bytes[k - 1] && !glyphs[k].inner && !(glyphs[k].hidden && glyphs[k - 1].hidden)); }
};

// Given: at the units the caller names (starts) - a paginator's lines, broken by its own measure, kept exactly
enum class Breaking : uint8_t { Greedy, Optimal, Given };

// How a paragraph is broken and set: layers.md's parameters, TeX's defaults
struct Options {
    Breaking breaking = Breaking::Greedy;
    std::vector<uint32_t> starts;   // (Given's: the units lines start at, ascending - a paragraph's own, from its start)
    bool justify = false;
    double stretch = .5, shrink = 1. / 3;   // (a space's glue: fractions of its advance)
    double tolerance = 200;   // (a feasible line's greatest badness, 100 |r|^3)
    double finalTolerance = 10000;   // (the final pass's, when the first finds no breaking: TeX's infinitely bad)
    double linePenalty = 10, hyphenPenalty = 50, doubleHyphenDemerits = 10000, fitnessDemerits = 10000;
    bool operator==(const Options&) const = default;
};

// How a line ends: at its paragraph's end, at spaces (they hang past it), at a soft hyphen (a hyphen shown), or inside a
// word too wide for the line
enum class End : uint8_t { Paragraph, Space, Hyphen, Word };

// A line: its paragraph; in UTF-16 units, its first, the end of its last drawn and the next line's first; its natural
// width (a hyphen included), what each of its spaces grows by (justified or shrunk: layers.md's delta), its spaces, how
// it ends. Units count from the whole text's start - or, from breakParagraph, its paragraph's
struct Line {
    uint32_t para = 0, start = 0, end = 0, next = 0;
    float width = 0, delta = 0;
    uint32_t spaces = 0;
    float glue = 0;   // (its spaces' advances)
    End ending = End::Paragraph;
};

// the lines of a paragraph at width, set as options say; its units counted from its own start
std::vector<Line> breakParagraph(const Paragraph& p, float width, const Options& options);

// A laid-out line's caret stops (layers.md's Multi-line input, and Text selection's places): before each unit on it that
// begins a character - a surrogate pair's second does not -, up to before the last of the spaces it breaks at, else past
// its last unit. A stop's x is from the line's start: its unit's origin, plus the line's delta for each of its spaces
// before it, and a line's last after the hyphen it ends at. Units counted from its paragraph's start
struct LineStops {
    const Paragraph& p;
    uint32_t first = 0, end = 0, next = 0;   // (its first unit, the end of its last drawn, the next line's first)
    bool hangs = false;   // (it breaks at spaces, which hang past it)
    float hyphen = 0, delta = 0;   // (the advance of the hyphen it ends at - 0: none -, and what each of its spaces grows by)
    uint32_t last() const { return hangs ? next - 1 : next; }
    float x(uint32_t unit) const;
    uint32_t nearest(float x) const;   // (the stop nearest x)
};
// (the stops of a line of p, as Prepared lays it out: its units from the whole text's start, p's first at unit)
LineStops stopsOf(const Paragraph& p, const Line& l, uint32_t unit);

// The word around a place, as a double click selects it: from the place after the white space before it to the white
// space after it (white space: ASCII's - the authoring tool's text is UTF-8 and a paragraph's UTF-16, so the caller says what is
// at a place and how a place steps by a character)
template <class Space, class Back, class On> std::pair<int, int> wordAround(int at, int size, const Space& space, const Back& back, const On& on)
{
    int a = std::clamp(at, 0, size), b = a;
    while (a > 0 && !space(back(a))) a = back(a);
    while (b < size && !space(b)) b = on(b);
    return { a, b };
}

class Prepared {
public:
    // the runs' text in paragraphs, each unit measured with measure. The paragraphs the last prepare had - the same text in
    // the same runs and styles - kept as they were, matched from both ends and then among the rest: an edit measures
    // only the paragraphs it changed
    void prepare(const std::vector<Run>& runs, const Measure& measure);
    // its lines at width - paragraph i's at width less insets[i], when given -, set as options say: laid out again only
    // for the paragraphs prepared anew or whose width changed, or all at other options. Arithmetic only: nothing is measured
    const std::vector<Line>& layout(float width, const Options& options, const std::vector<float>& insets = {});
    const std::vector<Line>& lines() const { return lines_; }
    size_t size() const { return paras_.size(); }
    const Paragraph& paragraph(size_t i) const { return *paras_[i].p; }
    uint32_t unitOf(size_t i) const { return paras_[i].unit; }   // (its first unit in the text)
    uint32_t byteOf(size_t i) const { return paras_[i].byte; }   // (and its first byte)
    uint32_t units() const;   // (the text's units: its paragraphs' and the line feeds between them)
    size_t paragraphAt(uint32_t unit) const;   // (the paragraph a unit of the text is in - a line feed: the one it ends)
    // the text of its units [from, to), as UTF-8: its paragraphs' texts, a line feed between two, its soft hyphens left out
    // (one it breaks at is no part of the word, which is whole in the text)
    std::string text(uint32_t from, uint32_t to) const;
    std::pair<uint32_t, uint32_t> wordAt(uint32_t unit) const;   // (the word around a unit, as wordAround finds it, in its paragraph)

private:
    struct Entry {
        std::unique_ptr<Paragraph> p;
        std::vector<Line> lines;   // (its own, as last laid out at `width`; none: prepared anew)
        bool laid = false;
        float width = 0;
        uint32_t unit = 0, byte = 0;
    };
    // (a paragraph's piece of a run, as the runs give it - its text, the run's number, its key and its style: matched
    // against the kept paragraphs before anything is copied)
    struct Span {
        std::string_view text;
        uint32_t run = 0;
        uint64_t key = 0;
        const Style* style = nullptr;
    };
    void split(const std::vector<Run>& runs);
    bool same(const Paragraph& kept, size_t para) const;
    uint64_t keyOf(size_t para) const;
    Entry* keptAs(std::vector<Entry>& old, const std::vector<size_t>& candidates, size_t para) const;
    std::unique_ptr<Paragraph> copied(size_t para) const;
    void reuse(std::vector<Entry>& old, const Measure& measure);
    void placeUnits(Paragraph& p, size_t para, const Measure& measure) const;
    std::vector<Span> spans_;   // (the runs' paragraphs as pieces, each paragraph's from firsts_[i] to firsts_[i + 1]; kept:
    std::vector<uint32_t> firsts_;   // their capacity reused)
    std::vector<Entry> paras_;
    std::vector<Line> lines_;
    Options options_;
};

}
