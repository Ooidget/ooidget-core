#pragma once
// A decorated multi-line input (docs/multiline-input.md's "Decorated input"): its "decorate" function's spans, asked for a
// paragraph at a time, as looks (how a stretch of units is drawn) and blocks (how a paragraph is set). A paragraph is
// asked for again only when its text, the caret in it or the state handed to it changed - and its decoration under the
// state before is kept, for a change undone. A state change that reaches far is carried down over several updates. Data
// only: the call is the core's, and so are the measuring and the drawing.
#include "TextLayout.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <memory>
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

// What a call of the function gave: what it returned, as JSON text ("": it failed), and whether it ran out of its budget
struct Answer {
    std::string returned;
    bool overBudget = false;
};
// The decorate function: a paragraph's text, the caret in it (a UTF-16 offset; null: elsewhere) and the state before it
using Decorate = std::function<Answer(const std::string& text, const nlohmann::json& caret, const nlohmann::json& state)>;

// The most paragraphs one update asks again only because the state handed to them changed; the most spans a paragraph
// takes, and of those over one place; the most looks and panels kept
inline constexpr int kStateAsks = 64;
inline constexpr size_t kMostSpans = 2000, kMostOverlap = 32, kMostLooks = 1024, kMostPanels = 256;

// A byte's offset in text as the function and a "goTo" count it, in UTF-16 units; and the byte of such an offset (clamped
// to the text; a surrogate pair's second unit: its first's)
size_t unitsBefore(const std::string& text, size_t byte);
size_t byteAtUnit(const std::string& text, double units);

class Decorations {
public:
    Decorations() { clear(); }
    // text's paragraphs (split at its line feeds) decorated, the caret a byte in it (none: nowhere). A paragraph the last
    // update had with the same text, caret and incoming state - or had under it before its last state - is not asked for
    // again. Past kStateAsks paragraphs whose incoming state alone changed, the rest keep their decoration for now; once
    // a call has run out of its budget, no more are made: the rest as they were, a new one plain. Either way pending()
    const std::vector<const Paragraph*>& update(std::string_view text, std::optional<size_t> caret, const Decorate& ask);
    bool pending() const { return pending_; }   // (paragraphs not yet asked that should be: another update goes on)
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
    // A paragraph's decoration under one incoming state, and the update that last had it
    struct Variant {
        std::string state;
        Paragraph paragraph;
        uint64_t used = 0;
    };
    using Variants = std::vector<std::unique_ptr<Variant>>;   // (held apart: paragraphs() points into them)
    // an update's way through the text: the caret and the state the next paragraph gets, the asks left, whether a call
    // has run out of its budget
    struct Pass;
    const Paragraph& decorated(std::string_view line, Pass& pass);
    const Paragraph& ask(Variants& variants, std::string_view line, Pass& pass);
    const Paragraph& plain(size_t size, const std::string& state);
    void prune();
    void compact();
    void markUsed(std::vector<bool>& looks, std::vector<bool>& panels) const;
    void renumber(const std::vector<uint32_t>& look, const std::vector<uint32_t>& panel, const std::vector<bool>& panels);
    Paragraph read(const std::string& text, const std::string& returned);
    std::vector<Span> returnedSpans(const nlohmann::json& r, const std::string& text, Paragraph& out);
    uint32_t intern(const nlohmann::json& style);
    uint32_t panelOf(const nlohmann::json& panel);
    std::unordered_map<std::string, Variants> entries_;   // (by caret and text)
    std::vector<std::unique_ptr<Paragraph>> plain_;   // (the last update's paragraphs left plain, not kept)
    std::vector<const Paragraph*> paragraphs_;
    bool pending_ = false;
    std::vector<Look> looks_;
    std::vector<Panel> panels_;
    std::unordered_map<std::string, uint32_t> lookNumber_, panelNumber_;
    std::string key_, problem_;
    uint64_t update_ = 0;
};

}
