#include "EditWrap.h"
#include "Hash.h"
#include <algorithm>

namespace ooidget::wrap {

namespace {
const Block kPlain;
const Block& blockOf(const Source& s, size_t para) { return para < s.blocks.size() ? s.blocks[para] : kPlain; }
// (a line's box grown to a run's)
void grow(Line& l, const RunBox& r)
{
    l.height = std::max(l.height, r.pitch);
    l.ascent = std::max(l.ascent, r.ascent);
    l.descent = std::max(l.descent, r.descent);
}
}

void Layout::update(std::string_view text, float width, const typeset::Style& style, const typeset::Measure& measure) { update(text, width, style.key, { { { text, style } }, {}, {} }, measure); }

void Layout::update(std::string_view text, float width, uint64_t style, const Source& source, const typeset::Measure& measure)
{
    style_ = style;
    width_ = width;
    text_ = hashText(text);
    prepared_.prepare(source.runs, measure);
    std::vector<float> insets;
    insets.reserve(source.blocks.size());
    for (const Block& b : source.blocks) insets.push_back(b.left + b.right);
    prepared_.layout(width, {}, insets);   // (greedy: lines that do not move while typing)
    assemble(source);
    place(source);
}

void Layout::assemble(const Source& source)
{
    lines_.clear();
    lines_.reserve(prepared_.lines().size());
    for (const typeset::Line& l : prepared_.lines()) {
        const typeset::Paragraph& p = prepared_.paragraph(l.para);
        const uint32_t unit = prepared_.unitOf(l.para), g0 = l.start - unit, g1 = l.end - unit;
        const End end = l.ending == typeset::End::Paragraph ? End::Paragraph : l.ending == typeset::End::Space ? End::Space : End::Word;
        const float hyphen = l.ending == typeset::End::Hyphen ? l.width - (p.right(g1) - p.origin(g0)) : 0;
        Line line{ l.para, g0, l.next - unit, prepared_.byteOf(l.para) + p.bytes[g0], end, hyphen };
        const Block& b = blockOf(source, l.para);
        line.left = b.left;
        line.right = b.right;
        line.whole = b.whole;
        measureLine(line, source);
        lines_.push_back(line);
    }
}

// (its box: the tallest of the visible runs on it; none visible, of those on it; none at all, its block's empty one)
void Layout::measureLine(Line& l, const Source& source) const
{
    if (source.boxes.empty()) return;
    const typeset::Paragraph& p = para(l);
    const uint32_t from = p.bytes[l.g0], to = p.bytes[l.g1];
    const auto first = std::partition_point(p.pieces.begin(), p.pieces.end(), [&](const typeset::Paragraph::Piece& piece) { return piece.end <= from; });
    bool boxed = false;
    const auto each = [&](bool hiddenToo) {
        uint32_t at = first == p.pieces.begin() ? 0 : std::prev(first)->end;
        for (auto piece = first; piece != p.pieces.end() && at < to; at = piece++->end)
            if (piece->run < source.boxes.size() && (hiddenToo || !source.boxes[piece->run].hidden)) {
                grow(l, source.boxes[piece->run]);
                boxed |= source.boxes[piece->run].boxed;
            }
    };
    each(false);
    if (l.height == 0) each(true);
    const uint32_t empty = blockOf(source, l.para).empty;
    if (l.height == 0 && empty < source.boxes.size()) grow(l, source.boxes[empty]);
    if (boxed) l.height = std::max(l.height, l.ascent + l.descent);   // (a box and a deeper face beside it)
}

// (each line's top: the lines one under the other, a paragraph's spaces around it, a panel's pad above its first line and
// below its last)
void Layout::place(const Source& source)
{
    panels_.clear();
    double y = 0;   // (summed in double: a long text's tops stay count x height, as exact as they can be)
    size_t i = 0;
    for (uint32_t para = 0; para < prepared_.size(); ++para) {
        const Block& b = blockOf(source, para);
        const bool opens = b.panel && (para == 0 || blockOf(source, para - 1).panel != b.panel);
        const bool closes = b.panel && (para + 1 == prepared_.size() || blockOf(source, para + 1).panel != b.panel);
        const double above = y;
        y += b.before;
        if (opens) {
            panels_.push_back({ (float)y, (float)y, b.panel });
            y += b.pad;
        }
        const size_t first = i;
        if (first < lines_.size()) lines_[first].lead = (float)(y - above);
        for (; i < lines_.size() && lines_[i].para == para; ++i) {
            lines_[i].top = (float)y;
            y += lines_[i].height;
        }
        if (closes) {
            y += b.pad;
            panels_.back().bottom = (float)y;
        }
        y += b.after;
    }
    height_ = (float)y;
}

size_t Layout::lineAt(float y) const
{
    const auto it = std::upper_bound(lines_.begin(), lines_.end(), y, [](float v, const Line& l) { return v < l.top - l.lead; });
    return it == lines_.begin() ? 0 : (size_t)(it - lines_.begin()) - 1;
}

bool Layout::stopAt(uint32_t byte) const
{
    if (lines_.empty()) return true;
    const Line& l = lines_[lineOf({ byte })];
    const uint32_t g = glyphOf(l, byte);
    return byteOf(l, g) == byte && para(l).stop(g);
}

size_t Layout::lineOf(Caret c) const
{
    const auto it = std::upper_bound(lines_.begin(), lines_.end(), c.byte, [](uint32_t b, const Line& l) { return b < l.byte0; });
    size_t i = it == lines_.begin() ? 0 : (size_t)(it - lines_.begin()) - 1;
    if (c.upstream && i > 0 && lines_[i].byte0 == c.byte && lines_[i - 1].end == End::Word) --i;
    return i;
}

uint32_t Layout::glyphOf(const Line& l, uint32_t byte) const
{
    const auto& bytes = para(l).bytes;
    const uint32_t local = byte - std::min(byte, prepared_.byteOf(l.para));
    const auto it = std::lower_bound(bytes.begin() + l.g0, bytes.begin() + l.g1 + 1, local);
    return std::clamp((uint32_t)(it - bytes.begin()), l.g0, l.g1);
}

// (its caret stops, as a paragraph's laid-out line has them: greedy, never justified - no delta)
typeset::LineStops Layout::stops(const Line& l) const { return { para(l), l.g0, l.g1, l.g1, l.end == End::Space, l.hyphen, 0 }; }

uint32_t Layout::lastStop(const Line& l) const { return stops(l).last(); }

float Layout::xOf(const Line& l, uint32_t byte) const { return stops(l).x(glyphOf(l, byte)); }

float Layout::extent(const Line& l) const
{
    const typeset::LineStops s = stops(l);
    return s.x(s.last());
}

float Layout::end(const Line& l) const { return stops(l).x(l.g1); }

Caret Layout::nearest(const Line& l, float x) const
{
    const uint32_t best = stops(l).nearest(x);
    return { byteOf(l, best), best == l.g1 && l.end == End::Word };
}

}
