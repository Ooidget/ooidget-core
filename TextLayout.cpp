#include "TextLayout.h"
#include "Hash.h"
#include "RenderValues.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <unordered_map>

namespace ooidget::typeset {

namespace {
constexpr float kFit = .01f;   // (a width this little past the line's still fits it: single-precision rounding, not overflow)
constexpr wchar_t kHyphen = L'-';
bool isSpace(wchar_t ch) { return ch == L' ' || ch == L'\t'; }
// (a space a line may break at, counted among its spaces: a hidden one is neither, nor one in a box)
bool breakingSpace(const Glyph& g) { return isSpace(g.ch) && !g.hidden && !g.boxed; }

// --- prepare: a paragraph's units measured and placed, its break opportunities found -----------------------------------

// (a tab at x: to the next of its stops, `stop` apart from the paragraph's start - one a hair past x is the next but one,
// as a tab in a text editor at a stop goes to the next)
float tabAdvance(float x, float stop) { return (std::floor(x / stop + 1e-4f) + 1) * stop - x; }

// (each unit placed after the one before: by its advance and that one's letterSpacing, or - kern "optical" - by its ink,
// as Core's measureRuns places a line's; a soft hyphen and a hidden unit at the end of the advance before them, moving
// nothing; a box's first unit as one as wide as the box, its others at its end)
struct Placer {
    const Measure& measure;
    Paragraph& p;
    std::optional<Glyph> last;   // (the last unit placed that moves the next, its ink and its letterSpacing)
    Ink before;
    float spacing = 0;
    // (inner: not the first unit of its run's piece - a box's are one unit)
    void place(wchar_t ch, uint32_t run, const Style& s, uint32_t byte, bool within)
    {
        const bool inner = s.boxed && within;
        p.bytes.push_back(byte);
        if (s.hidden || inner || (!s.boxed && unbrokenHidden(ch))) {
            p.glyphs.push_back({ ch, run, s.hidden, s.boxed, inner, last ? last->x + last->advance : 0, 0 });
            return;
        }
        Ink ink = s.boxed ? Ink{ 0, s.boxWidth, s.boxWidth } : measure(run, ch);
        const float x = !last ? 0 : s.optical ? last->x + before.right + s.gap - ink.left : last->x + before.advance + spacing;
        if (ch == L'\t' && s.tab > 0 && !s.boxed) ink = { 0, 0, tabAdvance(x, s.tab) };   // (to the next stop; no ink)
        last = Glyph{ ch, run, 0, s.boxed, 0, x, ink.advance };
        p.glyphs.push_back(*last);
        before = ink;
        spacing = s.spacing;
    }
};

// (whether nothing from unit k on takes a line of its own: spaces, and hidden units)
bool trailingFrom(const Paragraph& p, uint32_t k)
{
    return std::all_of(p.glyphs.begin() + k, p.glyphs.end(), [](const Glyph& g) { return g.hidden || (isSpace(g.ch) && !g.boxed); });
}

// (its break opportunities in order: after each run of spaces and tabs but a trailing one - hidden units after it or not -, at each soft hyphen - with the
// hyphen's advance in its run's style -, and its end; each with the spaces before its two places)
void findBreaks(Paragraph& p, const Measure& measure)
{
    const auto n = (uint32_t)p.glyphs.size();
    Spaces sum;
    for (uint32_t k = 0; k < n;) {
        const Glyph& g = p.glyphs[k];
        if (breakingSpace(g)) {
            const Spaces atEnd = sum;
            const uint32_t from = k;
            for (; k < n && breakingSpace(p.glyphs[k]); ++k) sum = { sum.count + 1, sum.width + p.glyphs[k].advance };
            if (trailingFrom(p, k)) {
                p.breaks.push_back({ from, n, Kind::End, 0, atEnd, sum });
                break;
            }
            p.breaks.push_back({ from, k, Kind::Space, 0, atEnd, sum });
            continue;
        }
        if (g.ch == softHyphen && !g.hidden && !g.boxed) p.breaks.push_back({ k + 1, k + 1, Kind::Hyphen, measure(g.run, kHyphen).advance, sum, sum });
        ++k;
    }
    if (p.breaks.empty() || p.breaks.back().kind != Kind::End) p.breaks.push_back({ n, n, Kind::End, 0, sum, sum });
}

// --- layout: the lines, arithmetic over the prepared widths --------------------------------------------------------------

// (where a line begins: its first unit and the spaces before it)
struct Start {
    uint32_t unit = 0;
    Spaces before;
};
Start after(const Break& b) { return { b.next, b.atNext }; }

float naturalWidth(const Paragraph& p, const Start& s, const Break& b)
{
    const float plain = b.end > s.unit ? p.right(b.end) - p.origin(s.unit) : 0;
    return b.kind == Kind::Hyphen ? plain + b.hyphen : plain;
}

End endingOf(Kind k) { return k == Kind::Space ? End::Space : k == Kind::Hyphen ? End::Hyphen : End::Paragraph; }

Line lineTo(const Paragraph& p, const Start& s, const Break& b)
{ return { 0, s.unit, b.end, b.next, naturalWidth(p, s, b), 0, b.atEnd.count - s.before.count, b.atEnd.width - s.before.width, endingOf(b.kind) }; }

// (greedy's break inside a word: at the last caret stop after the line's first unit up to the first unit, not a space,
// that does not fit - a surrogate pair and a hidden stretch kept whole, before it or, when it begins the line, on it;
// none: the word fits, or only what begins the line overflows)
std::optional<uint32_t> wordBreak(const Paragraph& p, uint32_t start, uint32_t end, float width)
{
    for (uint32_t k = start + 1; k < end; ++k) {
        if (breakingSpace(p.glyphs[k]) || p.right(k + 1) - p.origin(start) <= width + kFit) continue;
        uint32_t at = k;
        while (at > start && !p.stop(at)) --at;
        if (at > start) return at;
    }
    return std::nullopt;
}

// Greedy: each line in turn takes the units that fit, breaking at the last opportunity before the first that does not
// (where its width, a hyphen included, fits), else inside that word - layers.md's first fit, which editing keeps
std::vector<Line> greedy(const Paragraph& p, float width)
{
    std::vector<Line> lines;
    Start s;
    const Break* fitting = nullptr;   // (the line's last opportunity that fits, so far)
    for (size_t i = 0; i < p.breaks.size();) {
        const Break& b = p.breaks[i];
        const float plain = b.end > s.unit ? p.right(b.end) - p.origin(s.unit) : 0;
        if (plain > width + kFit && b.end > s.unit + 1) {   // (a unit before b does not fit)
            if (fitting) {
                lines.push_back(lineTo(p, s, *fitting));
                s = after(*fitting);
                fitting = nullptr;
                continue;
            }
            if (const auto k = wordBreak(p, s.unit, b.end, width)) {
                lines.push_back({ 0, s.unit, *k, *k, p.right(*k) - p.origin(s.unit), 0, 0, 0, End::Word });
                s.unit = *k;   // (inside a word: no spaces passed)
                continue;
            }
        }
        if (b.kind == Kind::End) {
            lines.push_back(lineTo(p, s, b));
            break;
        }
        if (b.kind == Kind::Space || plain + b.hyphen <= width + kFit) fitting = &b;
        ++i;
    }
    return lines;
}

// Optimal: Knuth and Plass's total fit, over active nodes - each the best way found to break at an opportunity, by the
// fitness class of the line ending there. A node whose next line would be too wide at any later break is dropped. In the
// final pass, a break no line reaches - every node dropped there, a box wider than the line - is reached by an overfull
// line from the latest start, as TeX's final pass does, so the lines around it stay total fit
struct Node {
    int32_t at = -1;   // (its break; -1 the paragraph's start)
    uint32_t prev = 0;
    uint8_t fitness = 1;   // (0 tight, 1 decent, 2 loose, 3 very loose; the start's taken as decent)
    bool hyphen = false;
    double demerits = 0;
};
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kInfinitelyBad = 10000;   // (TeX's: the badness of a line its glue cannot fill - a tolerance this high takes it)
// (the most starts kept active, layers.md's bound: far more than a real line needs - a book's prose 2400 wide keeps 85 -,
// so a box thousands of words wide stays linear in its words; past it the costliest go)
constexpr size_t kMostActive = 1024;

uint8_t fitnessOf(double r) { return r < -.5 ? 0 : r <= .5 ? 1 : r <= 1 ? 2 : 3; }

// (a line's adjustment ratio: how far its glue stretches or shrinks to fill the width - the last line's fill glue
// stretching without limit; infinite with no glue to give it)
double ratioOf(double excess, const Spaces& glue, bool last, const Options& o)
{
    if (std::abs(excess) <= kFit || (last && excess > 0)) return 0;
    const double give = (excess > 0 ? o.stretch : o.shrink) * glue.width;
    return give > 0 ? excess / give : excess > 0 ? kInfinity : -kInfinity;
}

class TotalFit {
public:
    // (final: the final pass, at finalTolerance and with overfull lines; else the first, at tolerance)
    TotalFit(const Paragraph& p, float width, const Options& o, bool final) : p_(p), width_(width), o_(o), final_(final), tolerance_(final ? o.finalTolerance : o.tolerance) { nodes_.push_back({}); }
    std::optional<std::vector<Line>> lines();

private:
    struct Best {
        double demerits = kInfinity;
        uint32_t from = 0;
    };
    Start startOf(const Node& n) const { return n.at < 0 ? Start{} : after(p_.breaks[(size_t)n.at]); }
    void reach(size_t bi);
    void consider(uint32_t a, const Break& b, std::array<Best, 4>& best);
    void drop(uint32_t a);
    void overfull(size_t bi);
    void dropCostliest();
    std::vector<Line> chain(uint32_t last) const;
    const Paragraph& p_;
    float width_;
    const Options& o_;
    bool final_;
    double tolerance_;
    std::vector<Node> nodes_;
    std::vector<uint32_t> active_{ 0 }, kept_;
    std::optional<uint32_t> dropped_;   // (of the nodes dropped at this break, the latest start - on a tie the least demerits)
};

// (the line from node a to break b: dropped from the active nodes when too wide; when feasible, its demerits against the
// best yet in its class - the earlier start kept on a tie)
void TotalFit::consider(uint32_t a, const Break& b, std::array<Best, 4>& best)
{
    const Node& from = nodes_[a];
    const Start s = startOf(from);
    const Spaces glue{ b.atEnd.count - s.before.count, b.atEnd.width - s.before.width };
    const double r = ratioOf((double)width_ - naturalWidth(p_, s, b), glue, b.kind == Kind::End, o_);
    if (r < -1) return drop(a);
    kept_.push_back(a);
    const double badness = std::min(100 * std::abs(r) * r * r, kInfinitelyBad);
    if (!(badness <= tolerance_)) return;
    const double penalty = b.kind == Kind::Hyphen ? o_.hyphenPenalty : 0;
    const uint8_t fitness = fitnessOf(r);
    double d = (o_.linePenalty + badness) * (o_.linePenalty + badness) + (penalty >= 0 ? 1 : -1) * penalty * penalty;
    if (from.hyphen && b.kind == Kind::Hyphen) d += o_.doubleHyphenDemerits;
    if (std::abs(fitness - from.fitness) > 1) d += o_.fitnessDemerits;
    Best& in = best[fitness];
    if (from.demerits + d < in.demerits) in = { from.demerits + d, a };
}

void TotalFit::drop(uint32_t a)
{
    const Node& n = nodes_[a];
    if (!dropped_ || n.at > nodes_[*dropped_].at || (n.at == nodes_[*dropped_].at && n.demerits < nodes_[*dropped_].demerits)) dropped_ = a;
}

// (break bi reached from each active node: the best of each class a new node, unless worse than the best of all by more
// than a class jump costs - it could never win; none, and no node left, in the final pass: an overfull line)
void TotalFit::reach(size_t bi)
{
    const Break& b = p_.breaks[bi];
    std::array<Best, 4> best;
    kept_.clear();
    dropped_.reset();
    for (const uint32_t a : active_) consider(a, b, best);
    active_.swap(kept_);
    double least = kInfinity;
    for (const Best& c : best) least = std::min(least, c.demerits);
    for (uint8_t f = 0; f < 4; ++f) {
        if (best[f].demerits == kInfinity || best[f].demerits > least + o_.fitnessDemerits) continue;
        nodes_.push_back({ (int32_t)bi, best[f].from, f, b.kind == Kind::Hyphen, best[f].demerits });
        active_.push_back((uint32_t)nodes_.size() - 1);
    }
    if (final_ && least == kInfinity && active_.empty() && dropped_) overfull(bi);
    while (active_.size() > kMostActive) dropCostliest();
}

// (past the bound, the start of the highest total demerits - on a tie the later - no longer active; the rest in order)
void TotalFit::dropCostliest()
{
    auto worst = active_.begin();
    for (auto it = active_.begin(); it != active_.end(); ++it)
        if (nodes_[*it].demerits >= nodes_[*worst].demerits) worst = it;
    active_.erase(worst);
}

// (the final pass's last resort: break bi reached from the latest start dropped there, by a line wider than the width - an
// infinitely bad one's demerits, tight)
void TotalFit::overfull(size_t bi)
{
    const double d = (o_.linePenalty + kInfinitelyBad) * (o_.linePenalty + kInfinitelyBad);
    nodes_.push_back({ (int32_t)bi, *dropped_, 0, p_.breaks[bi].kind == Kind::Hyphen, nodes_[*dropped_].demerits + d });
    active_.push_back((uint32_t)nodes_.size() - 1);
}

// (the lines of the least demerits; none when some stretch of the paragraph has no feasible line)
std::optional<std::vector<Line>> TotalFit::lines()
{
    const size_t last = p_.breaks.size() - 1;
    for (size_t bi = 0; bi <= last; ++bi) {
        reach(bi);
        if (active_.empty()) return std::nullopt;
    }
    std::optional<uint32_t> end;   // (the least at the end; on a tie the tighter last line)
    for (const uint32_t a : active_)
        if (nodes_[a].at == (int32_t)last && (!end || nodes_[a].demerits < nodes_[*end].demerits)) end = a;
    if (!end) return std::nullopt;
    return chain(*end);
}

std::vector<Line> TotalFit::chain(uint32_t last) const
{
    std::vector<uint32_t> back;
    for (uint32_t k = last; nodes_[k].at >= 0; k = nodes_[k].prev) back.push_back(k);
    std::vector<Line> lines;
    lines.reserve(back.size());
    Start s;
    for (auto it = back.rbegin(); it != back.rend(); ++it) {
        const Break& b = p_.breaks[(size_t)nodes_[*it].at];
        lines.push_back(lineTo(p_, s, b));
        s = after(b);
    }
    return lines;
}

// (the break at a soft hyphen whose next line starts at unit `to`; none: null)
const Break* hyphenInto(const Paragraph& p, uint32_t to)
{
    const auto it = std::find_if(p.breaks.begin(), p.breaks.end(), [&](const Break& b) { return b.kind == Kind::Hyphen && b.next == to; });
    return it == p.breaks.end() ? nullptr : &*it;
}

// (the given line of units [from, to), the spaces at its end hanging past it; a start right after a soft hyphen ends it at
// a hyphen, shown and counted in its width as at any break there)
Line givenLine(const Paragraph& p, uint32_t from, uint32_t to, bool last)
{
    uint32_t end = to;
    while (end > from && breakingSpace(p.glyphs[end - 1])) --end;
    Line l{ 0, from, end, to, end > from ? p.right(end) - p.origin(from) : 0, 0, 0, 0, last ? End::Paragraph : end < to ? End::Space : End::Word };
    if (const Break* hyphen = !last && end == to ? hyphenInto(p, to) : nullptr) {
        l.width += hyphen->hyphen;
        l.ending = End::Hyphen;
    }
    for (uint32_t k = from; k < end; ++k)
        if (breakingSpace(p.glyphs[k])) {
            ++l.spaces;
            l.glue += p.glyphs[k].advance;
        }
    return l;
}

// Given: a line from each start to the next - the spaces before a start hanging past its line, as at any space break; a
// start inside a word breaks it there. Starts outside the paragraph, or not after the one before, are passed over
std::vector<Line> given(const Paragraph& p, const std::vector<uint32_t>& starts)
{
    const auto n = (uint32_t)p.glyphs.size();
    std::vector<Line> lines;
    uint32_t from = 0;
    for (const uint32_t s : starts) {
        if (s <= from || s >= n || p.glyphs[s].inner) continue;   // (none inside a box: it is one unit)
        lines.push_back(givenLine(p, from, s, false));
        from = s;
    }
    lines.push_back(givenLine(p, from, n, true));
    return lines;
}

// (each line's delta: justified - every line but its paragraph's last - or wider than the width, its spaces share the
// difference; shrunk no further than their shrink - an overfull line overflows)
void setLines(std::vector<Line>& lines, float width, const Options& o)
{
    for (Line& l : lines) {
        const bool justified = o.justify && l.ending != End::Paragraph;
        if (l.spaces == 0 || !(justified || l.width > width)) continue;
        l.delta = std::max((width - l.width) / (float)l.spaces, -(float)o.shrink * l.glue / (float)l.spaces);
    }
}
}

std::vector<Line> breakParagraph(const Paragraph& p, float width, const Options& options)
{
    assert(!p.breaks.empty() && p.breaks.back().kind == Kind::End);
    std::optional<std::vector<Line>> lines;
    if (options.breaking == Breaking::Given) lines = given(p, options.starts);
    if (options.breaking == Breaking::Optimal) lines = TotalFit(p, width, options, false).lines();
    if (options.breaking == Breaking::Optimal && !lines) lines = TotalFit(p, width, options, true).lines();   // (TeX's final pass)
    if (!lines) lines = greedy(p, width);   // (the default, and optimal's last resort when the final pass finds nothing)
    setLines(*lines, width, options);
    return std::move(*lines);
}

// --- a line's caret stops ------------------------------------------------------------------------------------------------

LineStops stopsOf(const Paragraph& p, const Line& l, uint32_t unit)
{
    const uint32_t first = l.start - unit, end = l.end - unit;
    const float hyphen = l.ending == End::Hyphen ? l.width - (p.right(end) - p.origin(first)) : 0;
    return { p, first, end, l.next - unit, l.ending == End::Space, hyphen, l.delta };
}

// (a stop at unit's x, given the spaces on the line before it: at a line's end after the hyphen it shows there)
static float stopAt(const LineStops& s, uint32_t unit, uint32_t spaces)
{
    const float at = unit == s.next && s.hyphen > 0 ? s.p.glyphs[unit - 1].x + s.hyphen : s.p.origin(unit);
    return at - s.p.origin(s.first) + s.delta * (float)spaces;
}

float LineStops::x(uint32_t unit) const
{
    uint32_t spaces = 0;
    if (delta != 0)
        for (uint32_t k = first; k < std::min(unit, end); ++k) spaces += breakingSpace(p.glyphs[k]);
    return stopAt(*this, unit, spaces);
}

uint32_t LineStops::nearest(float x) const
{
    uint32_t best = first, spaces = 0;
    float bestD = INFINITY;
    for (uint32_t k = first, stop = last(); k <= stop; ++k) {
        if (k > first && k - 1 < end && breakingSpace(p.glyphs[k - 1])) ++spaces;   // (the spaces before k, as x counts them)
        if (!p.stop(k)) continue;
        // (a hidden stretch's two edges are at one x: the first, but at the line's end the last - after what is hidden)
        const bool afterHidden = k == stop && k > first && p.glyphs[k - 1].hidden;
        if (const float d = std::abs(stopAt(*this, k, spaces) - x); d < bestD || (afterHidden && d == bestD)) {
            bestD = d;
            best = k;
        }
    }
    return best;
}

// --- Prepared: the paragraphs kept between prepares, and their lines between layouts -------------------------------------

uint32_t Prepared::units() const { return paras_.empty() ? 0 : paras_.back().unit + (uint32_t)paras_.back().p->glyphs.size(); }

size_t Prepared::paragraphAt(uint32_t unit) const
{
    const auto it = std::upper_bound(paras_.begin(), paras_.end(), unit, [](uint32_t u, const Entry& e) { return u < e.unit; });
    return it == paras_.begin() ? 0 : (size_t)(it - paras_.begin()) - 1;
}

std::string Prepared::text(uint32_t from, uint32_t to) const
{
    static constexpr std::string_view kSoftHyphen = "\xC2\xAD";   // (U+00AD in UTF-8)
    std::string out;
    for (size_t i = paras_.empty() ? 0 : paragraphAt(from); i < paras_.size() && paras_[i].unit <= to; ++i) {
        const Paragraph& p = *paras_[i].p;
        const uint32_t u0 = paras_[i].unit, n = (uint32_t)p.glyphs.size();
        const uint32_t a = std::clamp(from, u0, u0 + n) - u0, b = std::clamp(to, u0, u0 + n) - u0;
        const std::string_view piece = std::string_view(p.text).substr(p.bytes[a], p.bytes[b] - p.bytes[a]);
        for (size_t at = 0; at < piece.size();) {
            const size_t hy = piece.find(kSoftHyphen, at);
            out.append(piece.substr(at, hy == std::string_view::npos ? std::string_view::npos : hy - at));
            at = hy == std::string_view::npos ? piece.size() : hy + kSoftHyphen.size();
        }
        if (to > u0 + n && i + 1 < paras_.size()) out += '\n';   // (its line feed, selected)
    }
    return out;
}

std::pair<uint32_t, uint32_t> Prepared::wordAt(uint32_t unit) const
{
    if (paras_.empty()) return { 0, 0 };
    const size_t i = paragraphAt(unit);
    const Paragraph& p = *paras_[i].p;
    const uint32_t u0 = paras_[i].unit;
    const int n = (int)p.glyphs.size();
    // (a box is no space, whatever its text begins with: a word with it holds it whole)
    const auto space = [&](int k) {
        const Glyph& g = p.glyphs[(size_t)k];
        return !g.boxed && g.ch < 128 && std::isspace((int)g.ch) != 0;
    };
    const auto back = [&](int k) {
        do --k;
        while (k > 0 && !p.stop((uint32_t)k));
        return k;
    };
    const auto on = [&](int k) {
        do ++k;
        while (k < n && !p.stop((uint32_t)k));
        return k;
    };
    const auto [a, b] = wordAround((int)(unit - std::min(unit, u0)), n, space, back, on);
    return { u0 + (uint32_t)a, u0 + (uint32_t)b };
}

// (the runs' text split at its line feeds - but a box's - into paragraphs, each its non-empty pieces of the runs: views,
// not yet copied)
void Prepared::split(const std::vector<Run>& runs)
{
    spans_.clear();
    firsts_.assign(1, 0);
    for (uint32_t r = 0; r < runs.size(); ++r) {
        const std::string_view t = runs[r].text;
        for (size_t from = 0;;) {
            const size_t nl = runs[r].style.boxed ? std::string_view::npos : t.find('\n', from);
            const std::string_view piece = t.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from);
            if (!piece.empty()) spans_.push_back({ piece, runs[r].number == ownNumber ? r : runs[r].number, runs[r].style.key, &runs[r].style });
            if (nl == std::string_view::npos) break;
            firsts_.push_back((uint32_t)spans_.size());
            from = nl + 1;
        }
    }
    firsts_.push_back((uint32_t)spans_.size());
}

// (whether a kept paragraph is the runs' paragraph para: the same text in the same pieces of the same runs and styles)
bool Prepared::same(const Paragraph& kept, size_t para) const
{
    if (kept.pieces.size() != firsts_[para + 1] - firsts_[para]) return false;
    uint32_t at = 0;
    for (uint32_t k = firsts_[para], i = 0; k < firsts_[para + 1]; ++k, ++i) {
        const Span& s = spans_[k];
        const Paragraph::Piece& piece = kept.pieces[i];
        if (piece.run != s.run || piece.key != s.key || piece.end != at + s.text.size() || kept.text.compare(at, s.text.size(), s.text) != 0) return false;
        at = piece.end;
    }
    return at == kept.text.size();
}

// (the runs' paragraph para as a paragraph of its own: its text and pieces, to be measured)
std::unique_ptr<Paragraph> Prepared::copied(size_t para) const
{
    auto p = std::make_unique<Paragraph>();
    for (uint32_t k = firsts_[para]; k < firsts_[para + 1]; ++k) {
        p->text += spans_[k].text;
        p->pieces.push_back({ (uint32_t)p->text.size(), spans_[k].run, spans_[k].key });
    }
    return p;
}

void Prepared::prepare(const std::vector<Run>& runs, const Measure& measure)
{
    std::vector<Entry> old = std::move(paras_);
    paras_.clear();
    split(runs);
    reuse(old, measure);
    uint32_t unit = 0, byte = 0;
    for (Entry& e : paras_) {
        e.unit = unit;
        e.byte = byte;
        unit += (uint32_t)e.p->glyphs.size() + 1;   // (and its line feed)
        byte += (uint32_t)e.p->text.size() + 1;
    }
}

namespace {
// (a paragraph's content as a key: its pieces' texts, runs and style keys - a kept one's, or the runs' as spans)
uint64_t contentKey(uint64_t h, std::string_view text, uint32_t run, uint64_t key) { return hashMix(hashMix(hashMix(h, hashText(text)), run), key); }
uint64_t paragraphKey(const Paragraph& p)
{
    uint64_t h = 0;
    uint32_t at = 0;
    for (const Paragraph::Piece& piece : p.pieces) {
        h = contentKey(h, std::string_view(p.text).substr(at, piece.end - at), piece.run, piece.key);
        at = piece.end;
    }
    return h;
}
}

uint64_t Prepared::keyOf(size_t para) const
{
    uint64_t h = 0;
    for (uint32_t k = firsts_[para]; k < firsts_[para + 1]; ++k) h = contentKey(h, spans_[k].text, spans_[k].run, spans_[k].key);
    return h;
}

// (the paragraphs: those unchanged at the start and the end kept as they were, the ones between kept where one of the old
// ones between is the same - found by their content's key, built once -, measured otherwise)
void Prepared::reuse(std::vector<Entry>& old, const Measure& measure)
{
    const size_t n = firsts_.size() - 1, m = old.size();
    size_t head = 0, tail = 0;
    while (head < n && head < m && same(*old[head].p, head)) ++head;
    while (tail < n - head && tail < m - head && same(*old[m - 1 - tail].p, n - 1 - tail)) ++tail;
    paras_.reserve(n);
    for (size_t k = 0; k < head; ++k) paras_.push_back(std::move(old[k]));
    std::unordered_map<uint64_t, std::vector<size_t>> middle;   // (the old between, by content key, in order)
    if (head + tail < n)
        for (size_t j = head; j < m - tail; ++j) middle[paragraphKey(*old[j].p)].push_back(j);
    for (size_t k = head; k < n - tail; ++k) {
        const auto bucket = middle.find(keyOf(k));
        Entry* found = bucket == middle.end() ? nullptr : keptAs(old, bucket->second, k);
        if (found) {
            paras_.push_back(std::move(*found));
            continue;
        }
        auto p = copied(k);
        placeUnits(*p, k, measure);
        findBreaks(*p, measure);
        paras_.push_back({ std::move(p) });
    }
    for (size_t k = m - tail; k < m; ++k) paras_.push_back(std::move(old[k]));
}

// (the paragraph para's units: each UTF-8 sequence of its text as UTF-16, a byte not well formed as Latin-1, each unit's
// byte its sequence's first, its run the one that byte is in - a sequence its runs split is one character, in the run it
// starts in)
void Prepared::placeUnits(Paragraph& p, size_t para, const Measure& measure) const
{
    Placer placer{ measure, p };
    p.glyphs.reserve(p.text.size());
    p.bytes.reserve(p.text.size() + 1);
    size_t piece = 0, placed = SIZE_MAX;   // (the piece of the unit before)
    for (size_t i = 0; i < p.text.size();) {
        while (i >= p.pieces[piece].end) ++piece;
        uint32_t cp = 0;
        const int n = render::utf8Sequence(p.text, i, cp);
        std::wstring units;
        if (n < 0) units += (wchar_t)(unsigned char)p.text[i];
        else render::appendUtf16(units, cp);
        const Style& style = *spans_[firsts_[para] + piece].style;
        for (const wchar_t ch : units) placer.place(ch, p.pieces[piece].run, style, (uint32_t)i, std::exchange(placed, piece) == piece);
        i += n < 0 ? 1 : (size_t)n + 1;
    }
    p.bytes.push_back((uint32_t)p.text.size());
}

// (of the old paragraphs whose content has the key the runs' paragraph para has, the first not yet taken that is it)
Prepared::Entry* Prepared::keptAs(std::vector<Entry>& old, const std::vector<size_t>& candidates, size_t para) const
{
    for (const size_t j : candidates)
        if (old[j].p && same(*old[j].p, para)) return &old[j];
    return nullptr;
}

namespace {
// (Given's starts in the text, as one paragraph's - the units from `unit` to its end, `units` long -, from its start)
Options givenIn(const Options& o, uint32_t unit, uint32_t units)
{
    Options own = o;
    own.starts.clear();
    for (const uint32_t s : o.starts)
        if (s > unit && s < unit + units) own.starts.push_back(s - unit);
    return own;
}
}

const std::vector<Line>& Prepared::layout(float width, const Options& options, const std::vector<float>& insets)
{
    const bool again = !(options == options_);
    options_ = options;
    lines_.clear();
    for (uint32_t i = 0; i < paras_.size(); ++i) {
        Entry& e = paras_[i];
        const float room = i < insets.size() ? width - insets[i] : width;
        if (again || !e.laid || e.width != room) e.lines = breakParagraph(*e.p, room, options.breaking == Breaking::Given ? givenIn(options, e.unit, (uint32_t)e.p->glyphs.size()) : options);
        e.laid = true;
        e.width = room;
        for (Line l : e.lines) {
            l.para = i;
            l.start += e.unit;
            l.end += e.unit;
            l.next += e.unit;
            lines_.push_back(l);
        }
    }
    return lines_;
}

}
