#pragma once
// What the core says to draw: a retained list of nodes, each its ordered ops. Boxes are in device units, as the tree is
// laid out; toJson gives the spec's form, in design units. A renderer may keep a segment's picture under its hash; which
// pictures to keep is the core's plan, how to keep them the renderer's. Ops are structs; `layer` is the escape hatch, the
// layer as evaluated, for what a renderer reads that has no field of its own (fonts, input colours).
#include "Hash.h"
#include "Rect.h"
#include "TextDefaults.h"
#include <nlohmann/json.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace ooidget {

struct DrawNode;

// A box-model shape: its outline on screen, then its effects in order. Effects are resolved: state references, the light,
// a gradient function's samples (one period; `repeat` still says how many). Turning is the renderer's: `turn` degrees
// about the box's centre, gradients and shadows turned back.
// `contours`: where each contour after the first starts in `outline` (its floats) - several drawn as one path (Core::joinContours).
struct ShapeOp {
    Rect box;
    std::vector<float> outline;
    std::vector<uint32_t> contours;
    nlohmann::json effects;
    float opacity = 1, turn = 0, turnRadians = 0, zoom = 1;
    size_t index = 0;
    bool clipped = false;
    Rect clip;
    bool closed = true;   // (path Z: fills close implicitly; open strokes follow only the authored segments)
    bool hairline = false;   // (its layer's snap: its strokes on the device's pixels, Snap.h - not turned)
};
// Text in its box. Right alignment is placed by whoever draws it, from the text's own width; its line box (a wrapped text's
// lines) at the top, the middle or the bottom of the box, as valign says; the whole drawn at its opacity. One line is laid
// out whole (shaped, kerned) and starts at the box's left, centred at its natural width (TextMeasure::stops' last), or ends
// at the box's right - from the left when it does not fit, unless clipped: an edited text layer's caret is placed by that
// (the RunsOp of fills under it, Core::textEditMarks; none for a wrapped one).
struct TextOp {
    Rect box;
    std::wstring text;
    float size = 12, opacity = 1;
    bool bold = false, wrap = false, clip = false;
    uint32_t ink = render::defaultTextInk;
    enum class Align { Left, Center, Right } align = Align::Left;
    enum class VAlign { Top, Middle, Bottom } valign = VAlign::Middle;
};
// Styled spans on one baseline - or a paragraph's or a multi-line input's lines -, each glyph already placed
// (TextMeasure), and what an edit shows under them.
struct RunsOp {
    // (a paragraph's line, for a renderer of the JSON draw list: its UTF-16 units [start, end) in its spans' texts, where
    // its first is placed and its baseline, each space's added advance, whether a hyphen ends it - draw-list.md's lines)
    struct Line {
        uint32_t start = 0, end = 0;
        float x = 0, baseline = 0, delta = 0;
        bool hyphen = false;
    };
    struct Glyph {
        wchar_t ch;
        Rect at;
        float size;
        bool bold;
        uint32_t ink;
        size_t run;
        float baseline = 0;
    };
    struct Fill {
        Rect r;
        uint32_t rgb;
        float alpha, radius;
    };
    std::vector<nlohmann::json> styles;
    std::vector<Fill> fills;
    std::vector<Glyph> glyphs;
    std::vector<Line> lines;   // (a paragraph's, and its spans' texts as evaluated; none for any other)
    std::vector<std::string> texts;
    float zoom = 1, opacity = 1;   // (its layer's opacity: the whole of it, fills and glyphs, drawn so)
    bool clip = false;
    Rect clipBox;
};
struct ImageOp {
    std::string name;
    int frame = 0, frames = 1;
    float opacity = 1;
    std::string fit = "fill";   // (layers.md's: CSS object-fit, "fill", "contain" or "cover")
    nlohmann::json radius = 0;   // (its box's corner radii as the layer gives them, in design units: a rect's)
    std::vector<float> outline;   // (that box rounded, on screen: what the picture is clipped to; empty: square, not clipped)
};
// An SVG document drawn in `rect` at (w, h) units, and the text taken out of it for a text renderer to place.
struct SvgOp {
    struct Text {
        float x = 0, y = 0, size = 12;
        uint32_t fill = 0;
        float alpha = 1;
        std::string anchor, baseline, family;
        std::string content;
        int weight = 0;
        std::vector<std::pair<std::string, float>> axes;
        float spacing = 0;
        bool joined = false;   // (letter-spacing; a tspan going on from the span before: x, y then its dx, dy)
    };
    std::string doc;
    float w = 0, h = 0, opacity = 1, zoom = 1;
    bool computed = false;
    std::vector<Text> texts;
    bool hairline = false;   // (its layer's snap: its strokes on the device's pixels, Snap.h)
};
// What the host draws: a "slot", a "primitive", a "paint" (its source in `source`) or a "use" it knows.
struct HostOp {
    std::string kind, name, source;
    std::shared_ptr<const nlohmann::json> state;
    float zoom = 1;
};
// Another component, as a node of its own: a layer's `use`.
struct GroupOp {
    std::string component;
    std::shared_ptr<DrawNode> node;
};

struct DrawOp {
    Rect rect;
    size_t layerIndex = 0;
    uint8_t blend = 0;   // (its layer's blend mode, Blend.h's Mode: composited so onto what is under it in its isolated group)
    bool clearText = false;   // (its text in ClearType where the renderer has it: never over a transparent picture)
    nlohmann::json layer;
    std::variant<ShapeOp, TextOp, RunsOp, ImageOp, SvgOp, HostOp, GroupOp> as;
};
using DrawOps = std::vector<DrawOp>;

// A stretch of a node's layers: drawn as it is, or (`keep`) kept as a picture while `hash` holds.
struct DrawSegment {
    // (a kept segment's hash names its drawing relative to its node's box, not where it is: the same hash with the node
    // elsewhere is the same picture moved - a scroll. A renderer that keeps a picture by where it was drawn - absolute
    // markup, a recording - keeps it only while the node's box is where it was, else draws it again)
    bool keep = false, countLive = false;
    uint64_t hash = 0;
    size_t first = 0, count = 0;
    std::shared_ptr<const DrawOps> ops;
};
using DrawSegments = std::vector<DrawSegment>;

struct DrawNode {
    std::string path;
    Rect rect;
    float zoom = 1, margin = 8;
    bool keep = false;   // (its body kept as one picture under `hash` - relative to rect: the segments' contract)
    bool keepable = false;   // (counted among pictures: drawn or reused)
    uint64_t hash = 0;
    std::shared_ptr<const DrawSegments> body;   // (its layers, or all but its live text)
    DrawSegments text;   // (its text, live over the body)
    bool clip = false;
    float opacity = 1;   // (collapsing: the whole of it, kids too, drawn this faint)
    uint8_t blend = 0;   // (its instance's blend mode, Blend.h's Mode: the whole of it composited so)
    bool isolated = false;   // (a group of its own for what blends inside it: an isolated instance with blending in it)
    bool kidsGroup = false;   // (its children clipped with blending in them that would reach past them: the clipped children a group of their own, as CSS's clip-path makes them)
    std::vector<DrawNode> kids;
};

struct Frame {
    std::vector<DrawNode> roots;   // (the tree, then its overlays over it)
    bool animating = false;
};

// The version of the spec whose draw list toJson gives (draw-list.md's Versions): its `spec`
inline constexpr const char* drawListSpec = "0.1";
// The spec's draw list: { spec, rect, zoom, ops, skipped, animating } - the root's box in the area and its zoom, its ops in
// design units, groups nested.
nlohmann::json toJson(const Frame& frame);
nlohmann::json toJson(const DrawNode& node);

}
