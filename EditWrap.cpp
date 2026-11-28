#include "EditWrap.h"
#include "Hash.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace ooidget::wrap {

namespace {
constexpr float kFitSlack = .01f;   // (a glyph ending this little past the width still fits: float rounding, not overflow)
bool breaksAfter(wchar_t ch) { return ch == L' ' || ch == L'\t'; }
}

void breakLines(Para& p, float width)
{
    p.starts.assign(1, 0);
    p.ends.clear();
    uint32_t start = 0, after = 0;   // (the line's first glyph; the glyph after its last space, 0: none)
    const auto n = (uint32_t)p.glyphs.size();
    for (uint32_t k = 0; k < n; ++k) {
        if (breaksAfter(p.glyphs[k].ch)) {
            after = k + 1;
            continue;
        }
        if (k == start || p.glyphs[k].x + p.glyphs[k].advance - p.origin(start) <= width + kFitSlack) continue;
        const bool atSpace = after > start;
        uint32_t next = atSpace ? after : k;
        if (!p.stop(next)) {   // (a surrogate pair kept whole: the line broken before it - or, its first character, after it)
            if (next - 1 == start) continue;
            --next;
        }
        p.ends.push_back(atSpace ? End::Space : End::Word);
        p.starts.push_back(next);
        start = next;
        after = 0;
        k = next - 1;   // (the new line's glyphs measured from its own start)
    }
    p.ends.push_back(End::Paragraph);
}

void Layout::update(std::string_view text, float width, uint64_t style, const Measure& measure)
{
    std::vector<std::unique_ptr<Para>> old = std::move(paras_);
    paras_.clear();
    if (style != style_) old.clear();   // (another face or size: every paragraph measured again)
    const bool rebreak = width != width_;
    style_ = style;
    width_ = width;
    text_ = hashText(text);
    views_.clear();
    for (size_t from = 0;;) {
        const size_t nl = text.find('\n', from);
        views_.push_back(text.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from));
        if (nl == std::string_view::npos) break;
        from = nl + 1;
    }
    reuse(old, views_, measure);
    if (rebreak)
        for (auto& p : paras_) breakLines(*p, width_);
    assemble();
}

// (the paragraphs: those unchanged at the start and the end kept as they were, the ones between kept where one of the old
// ones between has the same text, measured otherwise)
void Layout::reuse(std::vector<std::unique_ptr<Para>>& old, const std::vector<std::string_view>& views, const Measure& measure)
{
    const size_t n = views.size(), m = old.size();
    size_t head = 0, tail = 0;
    while (head < n && head < m && old[head]->src == views[head]) ++head;
    while (tail < n - head && tail < m - head && old[m - 1 - tail]->src == views[n - 1 - tail]) ++tail;
    paras_.reserve(n);
    for (size_t k = 0; k < head; ++k) paras_.push_back(std::move(old[k]));
    for (size_t k = head; k < n - tail; ++k) {
        auto same = std::find_if(old.begin() + (std::ptrdiff_t)head, old.end() - (std::ptrdiff_t)tail, [&](const std::unique_ptr<Para>& p) { return p && p->src == views[k]; });
        if (same != old.end() - (std::ptrdiff_t)tail) {
            paras_.push_back(std::move(*same));
            continue;
        }
        auto p = std::make_unique<Para>();
        p->src = std::string(views[k]);
        measure(*p);
        assert(p->bytes.size() == p->glyphs.size() + 1 && p->bytes.back() == p->src.size());
        breakLines(*p, width_);
        paras_.push_back(std::move(p));
    }
    for (size_t k = m - tail; k < m; ++k) paras_.push_back(std::move(old[k]));
}

void Layout::assemble()
{
    lines_.clear();
    paraByte_.clear();
    uint32_t byte = 0;
    for (uint32_t pi = 0; pi < paras_.size(); ++pi) {
        const Para& p = *paras_[pi];
        paraByte_.push_back(byte);
        for (size_t li = 0; li < p.starts.size(); ++li) {
            const uint32_t g0 = p.starts[li], g1 = li + 1 < p.starts.size() ? p.starts[li + 1] : (uint32_t)p.glyphs.size();
            lines_.push_back({ pi, g0, g1, byte + p.bytes[g0], p.ends[li] });
        }
        byte += (uint32_t)p.src.size() + 1;   // (and its newline)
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
    const uint32_t local = byte - std::min(byte, paraByte_[l.para]);
    const auto it = std::lower_bound(bytes.begin() + l.g0, bytes.begin() + l.g1 + 1, local);
    return std::clamp((uint32_t)(it - bytes.begin()), l.g0, l.g1);
}

float Layout::xOf(const Line& l, uint32_t byte) const { return para(l).origin(glyphOf(l, byte)) - para(l).origin(l.g0); }

float Layout::extent(const Line& l) const { return para(l).origin(lastStop(l)) - para(l).origin(l.g0); }

Caret Layout::nearest(const Line& l, float x) const
{
    const Para& p = para(l);
    const float x0 = p.origin(l.g0);
    uint32_t best = l.g0;
    float bestD = INFINITY;
    for (uint32_t k = l.g0, last = lastStop(l); k <= last; ++k) {
        if (!p.stop(k)) continue;
        const float d = std::abs(p.origin(k) - x0 - x);
        if (d < bestD) {
            bestD = d;
            best = k;
        }
    }
    return { byteOf(l, best), best == l.g1 && l.end == End::Word };
}

}
