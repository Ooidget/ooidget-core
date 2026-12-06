#pragma once
// A multi-line input's text in lines at a width (layers.md's "Multi-line input"): prepared as runs - one in its style, or
// a decorated input's - and broken greedily as TextLayout.h breaks a paragraph - an edit measures again only the paragraph
// it touched, another width only breaks them again. Each line is as tall as its tallest visible run, a paragraph inset
// and spaced as its block says. The lines then answer what an authoring tool asks: the line a caret is on or at a y, its x along
// it, the caret nearest an x. Geometry only, in the units it was measured in: the measure, the box, the scroll and the
// drawing are the core's (Core.cpp's evalWrapped).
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
// the advance of the hyphen it shows when it breaks at a soft hyphen (0: none); its box - its top from the text's, its
// height, its insets from the box's sides -, the tallest ascent and descent on it, and its lead: the space above it that
// is its paragraph's, a first line's block space and panel pad
struct Line {
    uint32_t para = 0, g0 = 0, g1 = 0, byte0 = 0;
    End end = End::Paragraph;
    float hyphen = 0;
    float top = 0, height = 0, ascent = 0, descent = 0, left = 0, right = 0, lead = 0;
    bool whole = false;   // (its paragraph's one unit, entered at its start from above and at its end from below)
};

// What a run adds to its lines: their height it asks (its size times the line height), its face's ascent and descent;
// a hidden run's counts only on a line with no visible one. A line with a box is at least its ascent and descent high
struct RunBox {
    float pitch = 0, ascent = 0, descent = 0;
    bool hidden = false, boxed = false;
};

// A paragraph's block: its lines' insets from the box's sides, the space above and below it, and the panel it is in -
// 0: none; paragraphs one after the other with one panel share it, `pad` above its first line and below its last. An
// empty paragraph's line is as the run numbered `empty` asks
struct Block {
    float left = 0, right = 0, before = 0, after = 0, pad = 0;
    uint32_t panel = 0, empty = 0;
    bool whole = false;   // (Line::whole)
};

// A panel as laid out: its top and bottom from the text's top, and its panel (Block's)
struct Panel {
    float top = 0, bottom = 0;
    uint32_t panel = 0;
};

// What is laid out: the text's runs (their texts together the text), each run number's box, and each paragraph's block
// (fewer than the paragraphs: the rest plain)
struct Source {
    std::vector<typeset::Run> runs;
    std::vector<RunBox> boxes;
    std::vector<Block> blocks;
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
    // a source's runs in lines at width: text and style its keys, what current() is asked by
    void update(std::string_view text, float width, uint64_t style, const Source& source, const typeset::Measure& measure);
    bool current(uint64_t textHash, float width, uint64_t style) const { return textHash == text_ && width == width_ && style == style_; }
    float width() const { return width_; }
    uint64_t style() const { return style_; }
    const std::vector<Line>& lines() const { return lines_; }

    size_t lineOf(Caret c) const;   // (the line a caret is on)
    size_t lineAt(float y) const;   // (the last line whose top, its lead included, is at y or above: the first, above all)
    float contentHeight() const { return height_; }
    const std::vector<Panel>& panels() const { return panels_; }
    bool stopAt(uint32_t byte) const;   // (whether a caret stops at a byte: not inside a character or a hidden stretch)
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
    void assemble(const Source& source);
    void measureLine(Line& l, const Source& source) const;
    void place(const Source& source);
    typeset::LineStops stops(const Line& l) const;   // (its caret stops: TextLayout.h's, as a selection's are)
    typeset::Prepared prepared_;
    std::vector<Line> lines_;
    std::vector<Panel> panels_;
    float width_ = -1, height_ = 0;
    uint64_t style_ = 0, text_ = 0;
};

}
