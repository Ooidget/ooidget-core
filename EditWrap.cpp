#include "EditWrap.h"
#include "Hash.h"
#include <algorithm>
#include <cmath>

namespace ooidget::wrap {

void Layout::update(std::string_view text, float width, const typeset::Style& style, const typeset::Measure& measure)
{
    style_ = style.key;
    width_ = width;
    text_ = hashText(text);
    prepared_.prepare({ { text, style } }, measure);
    prepared_.layout(width, {});   // (greedy: lines that do not move while typing)
    assemble();
}

void Layout::assemble()
{
    lines_.clear();
    for (const typeset::Line& l : prepared_.lines()) {
        const typeset::Paragraph& p = prepared_.paragraph(l.para);
        const uint32_t unit = prepared_.unitOf(l.para), g0 = l.start - unit, g1 = l.end - unit;
        const End end = l.ending == typeset::End::Paragraph ? End::Paragraph : l.ending == typeset::End::Space ? End::Space : End::Word;
        const float hyphen = l.ending == typeset::End::Hyphen ? l.width - (p.right(g1) - p.origin(g0)) : 0;
        lines_.push_back({ l.para, g0, l.next - unit, prepared_.byteOf(l.para) + p.bytes[g0], end, hyphen });
    }
}

size_t Layout::lineOf(Caret c) const
{
    const auto it = std::upper_bound(lines_.begin(), lines_.end(), c.byte, [](uint32_t b, const Line& l) { return b < l.byte0; });
    size_t i = it == lines_.begin() ? 0 : (size_t)(it - lines_.begin()) - 1;
    if (c.upstream && i > 0 && lines_[i].byte0 == c.byte && lines_[i - 1].end == End::Word) --i;
    return i;
}

uint32_t Layout::lastStop(const Line& l) const { return l.end == End::Space ? l.g1 - 1 : l.g1; }

uint32_t Layout::glyphOf(const Line& l, uint32_t byte) const
{
    const auto& bytes = para(l).bytes;
    const uint32_t local = byte - std::min(byte, prepared_.byteOf(l.para));
    const auto it = std::lower_bound(bytes.begin() + l.g0, bytes.begin() + l.g1 + 1, local);
    return std::clamp((uint32_t)(it - bytes.begin()), l.g0, l.g1);
}

// (a caret stop's x in its paragraph: its glyph's origin - at a line broken at a soft hyphen, its end after the '-' drawn)
float Layout::stopX(const Line& l, uint32_t glyph) const
{
    const typeset::Paragraph& p = para(l);
    return glyph == l.g1 && l.hyphen > 0 ? p.glyphs[glyph - 1].x + l.hyphen : p.origin(glyph);
}

float Layout::xOf(const Line& l, uint32_t byte) const { return stopX(l, glyphOf(l, byte)) - para(l).origin(l.g0); }

float Layout::extent(const Line& l) const { return stopX(l, lastStop(l)) - para(l).origin(l.g0); }

Caret Layout::nearest(const Line& l, float x) const
{
    const typeset::Paragraph& p = para(l);
    const float x0 = p.origin(l.g0);
    uint32_t best = l.g0;
    float bestD = INFINITY;
    for (uint32_t k = l.g0, last = lastStop(l); k <= last; ++k) {
        if (!p.stop(k)) continue;
        const float d = std::abs(stopX(l, k) - x0 - x);
        if (d < bestD) {
            bestD = d;
            best = k;
        }
    }
    return { byteOf(l, best), best == l.g1 && l.end == End::Word };
}

}
