#pragma once
#include "Occlusion.h"
// The draw list as SVG markup, and what changed from one frame to the next as records a thin renderer applies to its elements.
// A shape's effects are written here for every renderer: as the browser's elements on the web, as Skia's SVG document natively.
//   records: one string, each record's fields apart by 0x1f, the records by 0x1e (markup holds neither); a field's text is as sent:
//     x                     all gone: start again
//     s w h                 the drawing's size
//     c id [tag]            an element made (<g> unless named), not yet placed
//     d id                  an element forgotten
//     o parent id,id,...    a parent's children, in order (0: the root)
//     a id name [value]     an element's attribute (no value: removed)
//     m id markup           an element's whole content
//     h id k kind name r layer state     a host's own drawing, into the element of `oo-host="k"` in that content
//     e id k name [value]   an attribute of the k-th element under id, in document order
//     t id k text           the text of the k-th element under id
#include "DrawList.h"
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace ooidget {

std::string svgNum(double v);   // (to a thousandth, as the web writes paths; no -0, no trailing zeros)
std::string svgPathD(const std::vector<float>& points, const std::vector<uint32_t>& contours = {}, bool closed = true);   // (contours: where each after the first starts)

// an effect as a turned layer draws it: its shape turns, its light stays
nlohmann::json svgEffectTurned(nlohmann::json effect, float turn);
// a stroke's centre line off the outline, outward positive: half its width in for "inside", out for "outside", else on it
inline float svgStrokeMid(const std::string& position, float width) { return position == "inside" ? -width / 2 : position == "outside" ? width / 2 : 0.f; }

// a shape's effects in order. points and box in the layer's design units (one scale over it all: strokes, joins and blurs made at
// their own size). unturn: its gradients' turn back. fieldImage: a procedural field's image, "" while it is not ready (no callback: none).
// contours: the outline's several (ShapeOp::contours) - flat fills and centred strokes only, as Core::joinContours makes them.
// out may hold kSvgUnturned ... kSvgTurned: a stretch written outside the layer's turn (a turned layer's dithered image, on the
// screen's pixels) - svgShapeGroup closes the turn round it
struct SvgEffects { std::string defs, out; };
inline constexpr char kSvgUnturned = '\x01', kSvgTurned = '\x02';
using SvgFieldImage = std::function<std::string(const nlohmann::json& effect, int index)>;
// where the document's units land on the root's device pixels: device = unit * zoom * scale + origin. Given (scale > 0), a
// dithered gradient is written as its pixels (Dither.h), an image exactly on them; else as a plain gradient
// turn: the layer's turn (degrees, about tcx, tcy in its units) - a dithered gradient made on the screen's pixels, turned back
struct SvgDevice {
    float scale = 0, ox = 0, oy = 0;
    bool hairline = false;
    float turn = 0, tcx = 0, tcy = 0;
};   // (hairline: its strokes snapped, Snap.h)
SvgEffects svgShapeEffects(const std::vector<nlohmann::json>& effects, const std::vector<float>& points, Rect box, float zoom, const std::string& id, const std::string& unturn,
                           const SvgFieldImage& fieldImage = {}, const std::vector<uint32_t>& contours = {}, const SvgDevice& device = {}, bool closed = true);
// a dithered gradient fill's image: its data: URL and its place in the document's units ("" when it is none, or turned)
struct SvgDithered {
    std::string url;
    Rect at;
    std::vector<float> screen;
};   // (screen: a turned layer's outline as the screen has it, the image's clip)
// a stroke's centre line (closed, units) snapped onto the device's pixels and its width made whole pixels: the width, in units
float svgSnapped(std::vector<float>& centre, float width, float zoom, const SvgDevice& device);
SvgDithered svgDithered(const nlohmann::json& effect, const std::vector<float>& points, Rect box, float zoom, float opacity, const SvgDevice& device, const float* under = nullptr);
// and those effects under the shape's scale, turn and opacity
std::string svgShapeGroup(float zoom, float turn, float cx, float cy, float opacity, const SvgEffects& effects);
// a backdrop effect (effects.md, Backdrop and glass): scene - the markup of what is painted under it - filtered and tinted,
// clipped to the outline as the screen has it (root units); "" when there is no scene
std::string svgBackdrop(const nlohmann::json& effect, const std::vector<float>& screen, float zoom, const std::string& id, const std::string& scene,
                        float pixelScale = 0);   // (pixelScale: device pixels a unit - refraction's map made on them)

// what only the page can answer of text: a line's width, a font's baseline under the line box's centre and the line box's
// height - its ascent and descent - (each per unit of size)
struct SvgMeasure {
    virtual ~SvgMeasure() = default;
    virtual double width(const std::string& css, const std::string& text) = 0;
    virtual double baseBelow(const std::string& css) = 0;
    virtual double lineBox(const std::string& css) = 0;
};

struct SvgHostHooks { bool slot = false, primitive = false, use = false; };   // (the page draws these itself)

class SvgWriter {
public:
    SvgMeasure* measure = nullptr;
    std::string assetBase;
    const nlohmann::json* assets = nullptr;   // (a bundle's, by name: data: URLs; none: every name against assetBase)
    std::string assetUrl(const std::string& name) const;   // (the bundle's asset of that name, else the name against assetBase)
    SvgHostHooks hooks;
    float pixelScale = 0;   // (the page's device pixels per layout unit - its devicePixelRatio: dithered gradients and snapped strokes made on them; 0 none)
    bool occlusion = true;   // render-only; complete DOM and accessibility/input data remain present
    std::string backdrop;   // (what is painted before the op being written, as markup - uses of the elements that hold it: a backdrop effect's scene)
    std::function<nlohmann::json(const HostOp&, const DrawOp&, const DrawNode&)> painterCalls;
    std::function<nlohmann::json(const HostOp&)> hostState;
    // a procedural field's picture (effects.md, Field), made by the page - w x h pixels, its points the pixels' centres at
    // density pixels a unit: its URL, "" while it is not ready (none: no field drawn, as the specification has it without one)
    std::function<std::string(const nlohmann::json& field, int w, int h, float density)> fieldImage;
    struct Host {
        int k;
        std::string kind, name;
        Rect r;
        std::string layer, state;
    };
    std::string opMarkup(const DrawOp& op, const DrawNode& node, const std::string& id, std::vector<Host>& hosts);   // (its layer's blend mode round it)
    std::string nodeMarkup(const DrawNode& node, const std::string& id, std::vector<Host>& hosts);

private:
    std::string opBody(const DrawOp& op, const DrawNode& node, const std::string& id, std::vector<Host>& hosts);
    std::string host(const HostOp&, const DrawOp& op, const DrawNode& node, const std::string& id, std::vector<Host>& hosts);   // (a host's op: a painter's calls, a placeholder, or its own drawing)
    std::string shape(const ShapeOp&, const std::string& id);
    std::string text(const TextOp&, const nlohmann::json& layer, float zoom);
    double lineBaseline(TextOp::VAlign valign, double y, double bh, double size, int weight, const std::string& css);
    std::string runs(const RunsOp&, float zoom);
    std::string svg(const SvgOp&, const Rect&, const std::string& id);
    std::string image(const ImageOp&, const Rect&, const std::string& id);
};
std::string svgPaintCalls(const nlohmann::json& calls, const std::string& id, const SvgWriter& writer);

// what changed between two pieces of markup as e and t records for the element `id`; false when only the whole will do
bool svgMarkupDiff(const std::string& before, const std::string& after, int id, std::string& records);

// a node's group's CSS: isolation: isolate when it is a group of its own for what blends in it, its instance's
// mix-blend-mode (layers.md, Blending); "" when it has neither
std::string svgNodeStyle(const DrawNode& node);

// the elements a renderer holds, and each frame's changes to them
class SvgDiff {
public:
    explicit SvgDiff(std::string idPrefix) : prefix_(std::move(idPrefix)) {}
    std::string update(const Frame& frame, double width, double height, SvgWriter& writer, float paintScale = 1);
    void reset();   // (all forgotten: the next update starts with x)
    // what it has written, counted: elements made and removed, records sent; live, the elements the page holds now
    struct Work {
        size_t made = 0, removed = 0, records = 0;
        long long live = 0;
    } work;

private:
    OcclusionPlan occlusion_;
    struct Seg {
        int el = 0;
        uint64_t hash = 0;
        float x = 0, y = 0;   // (its node's place when written: its markup's coordinates are absolute)
        bool kept = false;
        std::string html;
    };
    struct NodeEl {
        int el = 0, kidsEl = 0, clipEl = 0;
        bool bodyKept = false;
        uint64_t bodyHash = 0;
        float bodyX = 0, bodyY = 0;   // (where the node was when its body was written)
        std::string opacity;
        std::map<size_t, Seg> body, text;
        std::unordered_map<std::string, NodeEl> kids;
        std::vector<int> order, kidOrder;
        bool clipped = false;
        std::string clipHtml, style;
    };
    int make(const char* tag = nullptr);
    void forget(int el);
    void forget(NodeEl& n);
    void put(const std::vector<std::string_view>& fields);
    void place(int parent, std::vector<int>& was, const std::vector<DrawNode>& nodes, std::unordered_map<std::string, NodeEl>& kept, SvgWriter& writer);
    void node(NodeEl& el, const DrawNode& n, SvgWriter& writer);
    // node's stages: its body's segments (kept whole when its hash holds), its opacity and style, its kids' group and its clip
    void nodeBody(NodeEl& el, const DrawNode& n, SvgWriter& writer, std::vector<int>& order);
    void nodeAttrs(NodeEl& el, const DrawNode& n);
    void nodeKids(NodeEl& el, const DrawNode& n, SvgWriter& writer, std::vector<int>& order);
    void nodeClip(NodeEl& el, const DrawNode& n, std::vector<int>& order);
    void segments(std::map<size_t, Seg>& map, const DrawSegments& list, const DrawNode& n, SvgWriter& writer, std::vector<int>& order);
    // a segment written again: its ops' markup, sent - as a few changes, else whole - when it changed
    void writeSegment(Seg& seg, const DrawSegment& s, const DrawNode& n, SvgWriter& writer);
    std::string segmentHtml(int el, const DrawSegment& s, const DrawNode& n, SvgWriter& writer, std::vector<SvgWriter::Host>& hosts);
    void putMarkup(int el, const std::string& html, const std::vector<SvgWriter::Host>& hosts);   // (an element's whole content, and its hosts')
    void setAttr(int el, const char* name, const std::string& value);
    std::string prefix_, out_;
    int next_ = 0;
    bool fresh_ = false;
    double w_ = -1, h_ = -1;
    std::vector<int> rootOrder_;
    std::vector<int> painted_;   // (the elements painted so far this update, in order: a backdrop's scene)
    std::unordered_map<int, bool> named_;   // (elements given an id for a use)
    std::string sceneOf(const std::vector<int>& els);
    std::unordered_map<std::string, NodeEl> roots_;
};

}
