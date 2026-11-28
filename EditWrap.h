#pragma once
// A multi-line input's text in lines at a width (layers.md's "Multi-line input"): split into paragraphs at its newlines,
// each measured once and kept while its text is unchanged - an edit re-measures only the paragraph it touched - and
// broken greedily, after spaces, a word wider than the line inside it. The lines then answer what an editor asks: the
// line a caret is on, its x along it, the caret nearest an x. Geometry only, in the units it was measured in: the
// measure, the box, the scroll and the drawing are the core's (Core.cpp's evalWrapped).
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ooidget::wrap {

// (a glyph - a UTF-16 unit, as the core's text is drawn: its origin from its paragraph's start, and its advance)
struct Glyph {
    wchar_t ch = 0;
    float x = 0, advance = 0;
};

// (how a line ends: its paragraph's end, after a space it breaks at - that space hangs past the line -, or inside a word
// too wide for the line - the caret after its last glyph is ambiguous with the next line's first, told apart by affinity)
enum class End : uint8_t { Paragraph, Space, Word };

// A paragraph: its text, its glyphs and each one's byte in its text (and its text's length after them), its lines
struct Para {
    std::string src;
    std::vector<Glyph> glyphs;
    std::vector<uint32_t> bytes;   // (a surrogate pair's second unit has its first's byte: not a caret stop)
    std::vector<uint32_t> starts;   // (each line's first glyph)
    std::vector<End> ends;
    float origin(uint32_t k) const { return k < glyphs.size() ? glyphs[k].x : glyphs.empty() ? 0 : glyphs.back().x + glyphs.back().advance; }
    bool stop(uint32_t k) const { return k == 0 || k >= bytes.size() || bytes[k] != bytes[k - 1]; }
};

// (the glyphs and their bytes of a paragraph's src, as measured)
using Measure = std::function<void(Para&)>;

// the paragraph's lines at width: greedily, each as many glyphs as fit; spaces never break a line, they hang
void breakLines(Para& p, float width);

// A line: its paragraph, its glyphs [g0, g1) - g1 the next line's first -, its first byte in the whole text, its end
struct Line {
    uint32_t para = 0, g0 = 0, g1 = 0, byte0 = 0;
    End end = End::Paragraph;
};

// A caret along a line: its byte, and whether it is at a word-broken line's end rather than the next one's start
struct Caret {
    uint32_t byte = 0;
    bool upstream = false;
};

class Layout {
public:
    // the text in lines at width - measured with measure, whose style is style (another style measures every paragraph
    // again; another width breaks them again). Unchanged paragraphs kept, matched from both ends
    void update(std::string_view text, float width, uint64_t style, const Measure& measure);
    bool current(uint64_t textHash, float width, uint64_t style) const { return textHash == text_ && width == width_ && style == style_; }
    float width() const { return width_; }
    uint64_t style() const { return style_; }
    const std::vector<Line>& lines() const { return lines_; }

    size_t lineOf(Caret c) const;   // (the line a caret is on)
    uint32_t lastStop(const Line& l) const;   // (the line's last caret stop, a glyph: before the space it breaks at)
    uint32_t byteOf(const Line& l, uint32_t glyph) const { return paraByte_[l.para] + paras_[l.para]->bytes[glyph]; }
    uint32_t glyphOf(const Line& l, uint32_t byte) const;   // (the glyph a byte on the line is at)
    float xOf(const Line& l, uint32_t byte) const;   // (a caret's x from the line's start)
    float extent(const Line& l) const;   // (its glyphs' width, less a space it breaks at)
    float end(const Line& l) const { return para(l).origin(l.g1) - para(l).origin(l.g0); }   // (its width with that space)
    Caret nearest(const Line& l, float x) const;   // (the caret stop nearest x from the line's start)
    const Para& para(const Line& l) const { return *paras_[l.para]; }
    bool lastParagraph(const Line& l) const { return l.para + 1 == paras_.size(); }

private:
    void reuse(std::vector<std::unique_ptr<Para>>& old, const std::vector<std::string_view>& views, const Measure& measure);
    void assemble();
    std::vector<std::unique_ptr<Para>> paras_;
    std::vector<uint32_t> paraByte_;   // (each paragraph's first byte in the text)
    std::vector<Line> lines_;
    std::vector<std::string_view> views_;   // (kept: its capacity reused)
    float width_ = -1;
    uint64_t style_ = 0, text_ = 0;
};

}
