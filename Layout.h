// Placing boxes, headless: anchored frames, rows, columns and grids, and how a root fits its area. No Canvas, no OS.
// The reference is the spec's Layout chapter (ooidget-website/routes/spec/layout.md), held by the conformance suite
// (ooidget-spec/conformance/tests/layout*.json); change those first, then this code, which the web runtime runs as
// WebAssembly (ooidget-web/src/core, synced by ooidget-web/tools/sync-core.mjs): one implementation, not a port.
//
//   fitOf(widget, aw, ah)         how a root widget fits a host area: { w, h, scale }
//   layoutBoxes(L, w, h, items)   a container's items placed: [{ rect: [x, y, w, h], fade }]
//
// Everything is in double, as the reference's numbers are: the suite compares at 1e-9. Records hold no strings or JSON:
// containerOf and itemOf read the document once, and the pass itself touches neither.
#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace ooidget::layout {

using Sides = std::array<double, 4>;   // (top, right, bottom, left)

// A frame (CSS absolute: l t r b w h, any of them) inside a W x H box: [x, y, w, h]. Each value read by `num`, a number
// or an expression. Both edges given: stretched between them. One: anchored to it at its size. Neither: centred.
template <class Num> std::array<double, 4> frameBox(const nlohmann::json& f, double W, double H, Num num)
{
    auto get = [&](const char* k, bool& has) {
        has = f.contains(k) && !f[k].is_null();
        return has ? num(f[k]) : 0.0;
    };
    bool hl, hr, ht, hb, hw, hh;
    const double l = get("l", hl), r = get("r", hr), t = get("t", ht), b = get("b", hb), w0 = get("w", hw), h0 = get("h", hh);
    double x, y, w = hw ? w0 : W, h = hh ? h0 : H;
    if (hl && hr) {
        x = l;
        w = W - l - r;
    } else if (hl) x = l;
    else if (hr) x = W - r - w;
    else x = (W - w) / 2;
    if (ht && hb) {
        y = t;
        h = H - t - b;
    } else if (ht) y = t;
    else if (hb) y = H - b - h;
    else y = (H - h) / 2;
    return { x, y, w, h };
}

struct Fit { double w = 0, h = 0, scale = 1; };
// fitOf: how a root widget fits an area of aw x ah, the layout size in design units and the factor it is shown at.
Fit fitOf(const nlohmann::json& widget, double aw, double ah);
// sides: four sides from a number, [vertical, horizontal] or four values, as CSS writes them.
Sides sides(const nlohmann::json* v);

enum class Align : unsigned char { None, Stretch, Start, Center, End };
enum class Justify : unsigned char { Start, Center, End, SpaceBetween, SpaceAround, SpaceEvenly };
enum class Dir : unsigned char { Row, Column, Auto };

struct Track {
    enum class Kind : unsigned char { Fixed, Fr, Percent, Auto } kind = Kind::Auto;
    double value = 0;
};

// env.orientation, as bits so a presentation can name several
enum Orientation : unsigned char { Landscape = 1, Portrait = 2, Square = 4 };
// an area's orientation from its width / height r: portrait below 1 / t, landscape above t; while resizing, a change
// from `previous` (0: none) only once r is past its threshold by a further share `hold`
unsigned char orientationOf(double r, unsigned char previous, bool resizing, double t = 1.15, double hold = 0.05);
const char* orientationName(unsigned char o);

// layout.arrange: a wrapping container that chooses its breaks, order and sizes by cost (Layout chapter, Arranged rows)
struct Arrange {
    bool on = false;
    double fill = 1, size = 0.3, order = 0.2, lines = 0.1, targetWeight = 0.3, step = 1;
    std::optional<double> targetAspect;   // (not given: the inner box's)
    int orders = 64;
    double scaleFloor = 0.8, info = 2;
    int placements = 16;
    double hold = 24;
    unsigned char orientation = 0;   // (the root's, set by the host: Orientation bits; 0 any)
};

struct Container {
    Dir dir = Dir::Row;
    Justify justify = Justify::Start;
    Align align = Align::None;
    bool wrap = false, grid = false;
    double rowGap = 0, colGap = 0, flipAt = 1;
    Sides pad{};
    std::vector<Track> columns, rows;
    Arrange arrange;
};

// An arranged item's place wishes: hard (pin, before/after, alone, "always"/"avoid") and soft (costs)
struct Break {
    enum class Kind : unsigned char { None, Always, Avoid, Cost } kind = Kind::None;
    double cost = 0;
};
struct Place {
    enum class Pin : unsigned char { None, Keep, Start, End } pin = Pin::None;
    std::vector<std::string> before, after;
    std::string with;
    bool alone = false;
    double lineStart = 0, lineEnd = 0;
    Break breakBefore, breakAfter;
};
struct Prefer {
    std::optional<double> size, aspect;
    double weight = 1;
};
// snap: one of an item's edges placed at a distance from a sibling's edge, its group's or its container's (CSS anchor insets)
struct Snap {
    enum class Edge : unsigned char { Left, Right, Top, Bottom, CenterX, CenterY };
    Edge key = Edge::Left, side = Edge::Left;
    std::string to;   // (an id, "@group" or "@parent")
    std::optional<double> gap;   // (not given: the container's gap on that axis)
};
// One of a component's presentations: its sizes ([w, h]) while it is shown, and how much it keeps
using Pair = std::array<double, 2>;
struct Presentation {
    std::string id;
    double info = 1;
    std::optional<Pair> min, prefer, max;
    unsigned char orientations = 0;   // (Orientation bits it is a candidate in; 0 all)
};
std::vector<Presentation> presentationsOf(const nlohmann::json* list);
// One of an item's candidate places: in the flow, or docked along an edge in a presentation (a grid edge track)
struct Placement {
    enum class Edge : unsigned char { None, Top, Bottom, Left, Right } edge = Edge::None;
    std::string id, presentation;
    double rank = 0;
    unsigned char orientations = 0;
};

struct Item {
    double size[2] = { 0, 0 };
    std::optional<double> basis, min, max, importance, minScale;
    double flex = 0;
    Align align = Align::None;
    Sides margin{};
    enum class Aspect : unsigned char { None, Ratio, Range } aspect = Aspect::None;
    double ratio = 0, aspectMin = 0, aspectMax = 0;   // (a bound of 0: not given)
    bool shrink = false;   // (yield "shrink")
    bool placed = false;   // (its cell names a column or a row; else the next free one)
    int column = 1, row = 1, columnSpan = 1, rowSpan = 1;   // (cell: lines from 1)
    std::string id, group;   // (arranged: its name, and the block it moves with)
    Place place;
    Prefer prefer;
    bool optional = false;   // (arranged: may be removed when nothing fits even compact)
    std::vector<Snap> snaps;
    bool outOfFlow() const { return !snaps.empty() && !basis; }   // (snapped with no basis: placed over the flow)
    std::vector<Presentation> presentations;   // (its component's; empty: one, its own sizes)
    int shown = -1;   // (the presentation laid out; -1: its own sizes, or the first)
    std::vector<Placement> placements;
    std::string placement;   // (a pin: only the candidate of that id)
};
// an item as it is while its presentation k is shown: sizes along `row` or a column from the presentation's pairs
Item withPresentation(const Item& it, int k, bool row);
void applyPresentation(Item& it, const Presentation& p, int k, bool row);
// an item's sizes and alignment only: what lays it out in a line, without its names, place, snaps or alternatives
Item sizingOf(const Item& it);
// a presentation's index named compact: id "compact", else the last of two or more; -1 none
int compactOf(const Item& it);

// An item as placed: its box as drawn, and the share of its room it kept (1 unless it collapsed; 0 and an empty box, gone).
struct Placed {
    std::array<double, 4> rect{};
    double fade = 1;
};

// tokens: a flat map of resolved design tokens; an arrange member not given reads layout.arrange.<name> from it
Container containerOf(const nlohmann::json& L, const nlohmann::json* tokens = nullptr);
// An item from its entry in a container's children, its size and evaluated basis the caller's.
Item itemOf(const nlohmann::json& entry, double w, double h, std::optional<double> basis);
// A conformance case's item, or anything else that holds its numbers in place: size and basis read from it.
Item itemOf(const nlohmann::json& entry);

// A grid's tracks as laid out: each column's and row's offset and size within the inner box (x, y, w, h: the container
// less its pad), relative to the container - what a tool draws its grid lines from.
struct Span { double at, size; };
struct GridTracks {
    std::array<double, 4> inner{};
    std::vector<Span> columns, rows;
};
GridTracks gridTracks(const Container& L, double w, double h, const std::vector<Item>& items);

// layoutBoxes: the boxes of a container's items, relative to the container (w x h).
std::vector<Placed> layoutBoxes(const Container& L, double w, double h, const std::vector<Item>& items);

// An arranged container's result: boxes in array order, and the choice itself for tests, tools and hysteresis
struct Arranged {
    std::vector<Placed> boxes;
    std::vector<std::vector<size_t>> lines;   // (item indices per line, in their order)
    long long cost = 0;   // (millionths)
    size_t orderIndex = 0, ordersTried = 0, lineEvaluations = 0;
    double height = 0;   // (the lines and their gaps, without pad, before scale)
    double scale = 1;   // (laid out at w / scale x h / scale, every box then times scale)
    bool fits = true;   // (no line past main, the lines within cross; else it scrolls)
    std::vector<int> shown;   // (per item: its presentation laid out, -1 its own sizes)
    std::vector<int> placed;   // (per item: its placement candidate taken, -1 none)
    int level = 0;   // (fallback steps taken before it fit, or all of them)
};
// held: while the host resizes, the arrangement shown (its last result), kept while it stands and costs at most a line hold short more
Arranged arrangeBoxes(const Container& L, double w, double h, const std::vector<Item>& items, const Arranged* held = nullptr);

namespace detail {   // (shared by Layout.cpp and Arrange.cpp)
struct Run {
    const Item* it;
    double mm, cm, size, flex, min, max, full, fade;
    std::array<double, 4> rect;
};
Align effectiveAlign(Align own, const Container& L);
void placeLine(const Container& L, bool row, const std::array<double, 4>& inner, double main, double lc, double lineAt, Run* ln, size_t n, const double* gaps);
bool autoRow(const Container& L, double iw, double ih, const std::vector<Item>& items);
// snap: items out of the flow put at their design size at the inner box's start, then every snap solved, targets first
void snapBoxes(const Container& L, const std::array<double, 4>& inner, const std::vector<Item>& items, std::vector<Placed>& boxes);
}

}
