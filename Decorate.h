#pragma once
// A decorated multi-line input (docs/multiline-input.md's "Decorated input"): its "decorate" function's spans, asked for a
// paragraph at a time, as looks (how a stretch of units is drawn) and blocks (how a paragraph is set). A paragraph is
// asked for again only when its text, the caret in it or the state handed to it changed - and its decoration under the
// state before is kept, for a change undone. A state change that reaches far is carried down over several updates. A span
// may name one of the host's drawings (HostBoxes: "#boxes") to be drawn in its place, and a paragraph fold the ones
// before it into one. Data only: the call is the core's, and so are the measuring and the drawing.
#include "TextLayout.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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

// A box a span or a fold asks for: the name of one of the host's drawings, drawn in the stretch's place while it can be,
// and the colour of its text while that drawing says it failed (null: its own)
struct BoxName {
    std::string name;
    nlohmann::json error;
};

// A stretch of a paragraph in one look: to byte `end` of the paragraph, from the segment before. `box`: which of the
// paragraph's boxes it is, numbered from 1 (0: none) - two side by side are two boxes
struct Segment { uint32_t end = 0, look = 0, box = 0; };

// A paragraph's fold: it and the `lines` paragraphs before it drawn as one box (an empty name: no fold), from the
// first of them's UTF-16 unit `from` on - what is before it stays that paragraph's, on the box's line
struct Fold {
    uint32_t lines = 0, from = 0;
    BoxName box;
};

// A span as read: its stretch in the paragraph's bytes, and its style
struct Span {
    uint32_t from = 0, to = 0;
    const nlohmann::json* style = nullptr;
};

// A paragraph as decorated: its segments (none: an empty one, whose line takes the look `empty`), its block, and the
// state it hands to the next paragraph, as JSON text
struct Paragraph {
    std::vector<Segment> segments;
    std::vector<BoxName> boxes;
    Block block;
    Fold fold;
    uint32_t empty = 0;
    std::string state = "null";
    // whether it is of one block with the paragraph before ("joins"), and whether it looks another way while the caret
    // is in its block ("watches")
    bool joins = false, watches = false;
};

// One of the host's drawings ("#boxes"): its size in ems of the stretch it stands for (width below 0: none), whether a
// line holding only it is centred, whether it failed, the least it is scaled to where its line is narrower (below it
// the box is not drawn), and what draws it - "svg", "viewBox" -, as given
struct HostBox {
    float width = -1, ascent = 0, descent = 0;
    bool center = false, error = false;
    float minScale = 0;
    nlohmann::json given;
    bool sized() const { return width >= 0 && !error; }
};

// The drawings a host gave an instance, by name: kept until it removes them, apart from the state - no expression reads
// them, so their size costs nothing but when they change
class HostBoxes {
public:
    // a "#boxes" patch merged: each member's drawing under its name, null removing it; another value is passed over.
    // False: more names than are kept (those past it left out)
    bool merge(const nlohmann::json& patch);
    std::shared_ptr<const HostBox> find(const std::string& name) const;
    uint64_t version() const { return version_; }   // (another at every change)

private:
    std::unordered_map<std::string, std::shared_ptr<const HostBox>> boxes_;
    uint64_t version_ = 0;
};

// A run of the text as laid out: paragraphs [first, last] - more than one: folded - in bytes [from, to) of the text, in
// the look `look`; the box it asks for (null: none), whether that is a fold's - then `start`, where its first paragraph
// starts: before `from` where the fold leaves that paragraph's beginning -, and, drawn as the box, the number its run is
// given (0: it is text)
struct Stretch {
    size_t first = 0, last = 0, from = 0, to = 0;
    uint32_t look = 0;
    const BoxName* box = nullptr;
    uint32_t run = 0;
    bool fold = false;
    size_t start = 0;
};

// What a call of the function gave: what it returned, as JSON text ("": it failed), and whether it ran out of its budget
struct Answer {
    std::string returned;
    bool overBudget = false;
};
// The decorate function: a paragraph's text, the caret in it (a UTF-16 offset; null: elsewhere), the state before it,
// and whether the caret is in its block - said only to a paragraph that watches it
using Decorate = std::function<Answer(const std::string& text, const nlohmann::json& caret, const nlohmann::json& state, bool within)>;

// The most paragraphs one update asks again only because the state handed to them changed; the most spans a paragraph
// takes, and of those over one place; the most looks and panels kept
inline constexpr int kStateAsks = 64;
inline constexpr size_t kMostSpans = 2000, kMostOverlap = 32, kMostLooks = 1024, kMostPanels = 256, kMostBoxes = 8192;
inline constexpr double kMostEms = 1e3;   // (a host's box's width, ascent and descent at most)

// A byte's offset in text as the function and a "goTo" count it, in UTF-16 units; and the byte of such an offset (clamped
// to the text; a surrogate pair's second unit: its first's)
size_t unitsBefore(const std::string& text, size_t byte);
size_t byteAtUnit(const std::string& text, double units);

class Decorations {
public:
    Decorations() { clear(); }
    // text's paragraphs (split at its line feeds) decorated, the caret a byte in it (none: nowhere), those that watch
    // the caret's block asked again as within it. A paragraph the last update had with the same text, caret, incoming
    // state and place within - or had under it before its last state - is not asked for again. Past kStateAsks paragraphs whose incoming state alone changed, the rest keep their decoration for now; once
    // a call has run out of its budget, no more are made: the rest as they were, a new one plain. Either way pending()
    const std::vector<const Paragraph*>& update(std::string_view text, std::optional<size_t> caret, const Decorate& ask);
    bool pending() const { return pending_; }   // (paragraphs not yet asked that should be: another update goes on)
    const std::vector<const Paragraph*>& paragraphs() const { return paragraphs_; }
    const std::vector<Look>& looks() const { return looks_; }   // (the first: the input's own, nothing laid over it)
    const std::vector<Panel>& panels() const { return panels_; }
    void clear();   // (all forgotten: another function, or what it reads changed)
    // what was wrong with what the function returned in the last update ("": nothing)
    const std::string& problem() const { return problem_; }
    // the text's stretches as the last update decorated it, in order: each segment in its look - a line feed with the
    // segment before it, one of its own in the first look after an empty paragraph or a box -, but a box span's segments
    // one stretch when `shown` gives it a run's number (asked of each, with it in the look at its start; 0: text), and a
    // fold's paragraphs one stretch (its line feed after it) when `shown` gives that one
    using Shown = std::function<uint32_t(const Stretch& stretch)>;
    std::vector<Stretch> stretches(std::string_view text, const Shown& shown) const;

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
    // (the paragraphs of the block the caret's is in - one after another that join - that watch it, asked again as within
    // it, each under the state it was first given; the state handed on stays the first answer's)
    void watched(std::string_view text, const std::vector<size_t>& starts, std::optional<size_t> caret, Pass& pass);
    const Paragraph& ask(Variants& variants, std::string_view line, Pass& pass);
    const Paragraph& plain(size_t size, const std::string& state);
    void prune();
    void compact();
    void markUsed(std::vector<bool>& looks, std::vector<bool>& panels) const;
    void renumber(const std::vector<uint32_t>& look, const std::vector<uint32_t>& panel, const std::vector<bool>& panels);
    Paragraph read(const std::string& text, const std::string& returned);
    Fold foldOf(const nlohmann::json& returned);
    void readSegments(const std::string& text, const std::vector<Span>& spans, Paragraph& out);
    const Paragraph& stale(const Paragraph& kept);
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
