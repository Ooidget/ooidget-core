#pragma once
// A decorated multi-line input (docs/multiline-input.md's "Decorated input"): its "decorate" function's spans, asked for a
// paragraph at a time, as looks (how a stretch of units is drawn) and blocks (how a paragraph is set). A paragraph is
// asked for again only when its text, the caret in it or the state handed to it changed. Data only: the call is the
// core's, and so are the measuring and the drawing.
#include "TextLayout.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ooidget::decor {

// How a stretch of units looks: the text style it lays over the input's (font, size, weight, italic, color), its
// background (null: none) with that one's corner radius, and whether it is hidden. `key` names all of it
struct Look {
    nlohmann::json style = nlohmann::json::object(), background;
    float radius = 0;
    bool hidden = false;
    std::string key;
};

// A panel behind blocks: its colour, corner radius, and the room between its edges and their text
struct Panel {
    nlohmann::json color;
    float radius = 0, pad = 0;
};

// A paragraph's block, in design units: its lines' inset from the left, the space above and below it, its panel (0: none;
// else a number into panels(), from 1)
struct Block {
    float indent = 0, before = 0, after = 0;
    uint32_t panel = 0;
};

// A stretch of a paragraph in one look: to byte `end` of the paragraph, from the segment before
struct Segment { uint32_t end = 0, look = 0; };

// A span as read: its stretch in the paragraph's bytes, and its style
struct Span {
    uint32_t from = 0, to = 0;
    const nlohmann::json* style = nullptr;
};

// A paragraph as decorated: its segments (none: an empty one, whose line takes the look `empty`), its block, and the
// state it hands to the next paragraph, as JSON text
struct Paragraph {
    std::vector<Segment> segments;
    Block block;
    uint32_t empty = 0;
    std::string state = "null";
};

// The decorate function: a paragraph's text, the caret in it (a UTF-16 offset; null: elsewhere) and the state before it,
// to what it returned, as JSON text ("": it failed)
using Decorate = std::function<std::string(const std::string& text, const nlohmann::json& caret, const nlohmann::json& state)>;

class Decorations {
public:
    Decorations() { clear(); }
    // text's paragraphs (split at its line feeds) decorated, the caret a byte in it (none: nowhere). A paragraph the last
    // update had with the same text, caret and incoming state is not asked for again
    const std::vector<const Paragraph*>& update(std::string_view text, std::optional<size_t> caret, const Decorate& ask);
    const std::vector<const Paragraph*>& paragraphs() const { return paragraphs_; }
    const std::vector<Look>& looks() const { return looks_; }   // (the first: the input's own, nothing laid over it)
    const std::vector<Panel>& panels() const { return panels_; }
    void clear();   // (all forgotten: another function, or what it reads changed)
    // what was wrong with what the function returned in the last update ("": nothing)
    const std::string& problem() const { return problem_; }
    // the text's runs for TextLayout.h, as the last update decorated it: each segment in its look's style - its run's number
    // the look's -, a line feed with the segment before it (a run of its own, in the first look, after an empty paragraph)
    std::vector<typeset::Run> runs(std::string_view text, const std::vector<typeset::Style>& looks) const;

private:
    struct Entry {
        Paragraph paragraph;
        uint64_t used = 0;   // (the update that last had it)
    };
    Paragraph read(const std::string& text, const std::string& returned);
    std::vector<Span> returnedSpans(const nlohmann::json& r, const std::string& text, Paragraph& out);
    uint32_t intern(const nlohmann::json& style);
    uint32_t panelOf(const nlohmann::json& panel);
    std::unordered_map<std::string, Entry> entries_;   // (by caret, incoming state and text)
    std::vector<const Paragraph*> paragraphs_;
    std::vector<Look> looks_;
    std::vector<Panel> panels_;
    std::unordered_map<std::string, uint32_t> lookNumber_, panelNumber_;
    std::string key_, problem_;
    uint64_t update_ = 0;
};

}
