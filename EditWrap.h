#pragma once
// A multi-line input's text in lines at a width (layers.md's "Multi-line input"): prepared as one run in its style and
// broken greedily as TextLayout.h breaks a paragraph - an edit measures again only the paragraph it touched, another width
// only breaks them again. The lines then answer what an editor asks: the line a caret is on, its x along it, the caret
// nearest an x. Geometry only, in the units it was measured in: the measure, the box, the scroll and the drawing are the
// core's (Core.cpp's evalWrapped).
#include "TextLayout.h"
#include <cstdint>
#include <string_view>
#include <vector>

namespace ooidget::wrap {

// (how a line ends: its paragraph's end, after a space it breaks at - that space hangs past the line -, or inside a word -
// too wide for the line, or at a soft hyphen: the caret after its last glyph is ambiguous with the next line's first, told
// apart by affinity)
enum class End : uint8_t { Paragraph, Space, Word };

// A line: its paragraph, its glyphs [g0, g1) - g1 the next line's first -, its first byte in the whole text, its end, and
// the advance of the hyphen it shows when it breaks at a soft hyphen (0: none)
struct Line {
    uint32_t para = 0, g0 = 0, g1 = 0, byte0 = 0;
    End end = End::Paragraph;
    float hyphen = 0;
};

// A caret along a line: its byte, and whether it is at a word-broken line's end rather than the next one's start
struct Caret {
    uint32_t byte = 0;
    bool upstream = false;
};

class Layout {
public:
    // the text in lines at width, measured with measure in style (another style key measures every paragraph again;
    // another width breaks them again). Unchanged paragraphs kept, matched from both ends
    void update(std::string_view text, float width, const typeset::Style& style, const typeset::Measure& measure);
    bool current(uint64_t textHash, float width, uint64_t style) const { return textHash == text_ && width == width_ && style == style_; }
    float width() const { return width_; }
    uint64_t style() const { return style_; }
    const std::vector<Line>& lines() const { return lines_; }

    size_t lineOf(Caret c) const;   // (the line a caret is on)
    uint32_t lastStop(const Line& l) const;   // (the line's last caret stop, a glyph: before the space it breaks at)
    uint32_t byteOf(const Line& l, uint32_t glyph) const { return prepared_.byteOf(l.para) + para(l).bytes[glyph]; }
    uint32_t glyphOf(const Line& l, uint32_t byte) const;   // (the glyph a byte on the line is at)
    float xOf(const Line& l, uint32_t byte) const;   // (a caret's x from the line's start)
    float extent(const Line& l) const;   // (its glyphs' width, less a space it breaks at)
    float end(const Line& l) const;   // (its width with that space)
    Caret nearest(const Line& l, float x) const;   // (the caret stop nearest x from the line's start)
    const typeset::Paragraph& para(const Line& l) const { return prepared_.paragraph(l.para); }
    bool lastParagraph(const Line& l) const { return l.para + 1 == prepared_.size(); }

private:
    void assemble();
    typeset::LineStops stops(const Line& l) const;   // (its caret stops: TextLayout.h's, as a selection's are)
    typeset::Prepared prepared_;
    std::vector<Line> lines_;
    float width_ = -1;
    uint64_t style_ = 0, text_ = 0;
};

}
