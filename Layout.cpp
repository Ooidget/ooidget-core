// The steps of the spec's Layout chapter, in its order (the reference and how a change goes: Layout.h).
#include "Layout.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>

namespace ooidget::layout {

using json = nlohmann::json;

namespace {
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kDefaultMinScale = 0.7;

// Math.min, Math.max: NaN goes through, as it does not with std::min
double jsMin(double a, double b) { return (std::isnan(a) || std::isnan(b)) ? kNaN : (a < b ? a : b); }
double jsMax(double a, double b) { return (std::isnan(a) || std::isnan(b)) ? kNaN : (a > b ? a : b); }

const json* member(const json& o, const char* k)
{
    if (!o.is_object()) return nullptr;
    const auto it = o.find(k);
    return it == o.end() ? nullptr : &*it;
}
std::optional<double> number(const json* v) { return v && v->is_number() ? std::optional<double>(v->get<double>()) : std::nullopt; }
std::optional<double> numberOf(const json& o, const char* k) { return number(member(o, k)); }
double numberAt(const json& a, size_t i, double fallback) { return i < a.size() && a[i].is_number() ? a[i].get<double>() : fallback; }
// JavaScript's truth, for what the reference tests by truth
bool truthy(const json* v)
{
    if (!v || v->is_null()) return false;
    if (v->is_boolean()) return v->get<bool>();
    if (v->is_number()) {
        const double d = v->get<double>();
        return d != 0 && !std::isnan(d);
    }
    if (v->is_string()) return !v->get_ref<const std::string&>().empty();
    return true;
}
Align alignOf(const json* v)
{
    if (!truthy(v)) return Align::None;
    if (!v->is_string()) return Align::Start;   // (anything else that is true: no stretch, no offset)
    const auto& s = v->get_ref<const std::string&>();
    return s == "stretch" ? Align::Stretch : s == "center" ? Align::Center : s == "end" ? Align::End : Align::Start;
}
Align effective(Align own, const Container& L) { return own != Align::None ? own : L.align != Align::None ? L.align : Align::Stretch; }

// the position past the digits from e in s; `digits` set when there is one
size_t pastDigits(const std::string& s, size_t e, bool& digits)
{
    while (e < s.size() && std::isdigit((unsigned char)s[e])) {
        ++e;
        digits = true;
    }
    return e;
}
// the position past an exponent at e in s (e or E, a sign, digits); e itself when none is written whole
size_t pastExponent(const std::string& s, size_t e)
{
    if (e >= s.size() || (s[e] != 'e' && s[e] != 'E')) return e;
    size_t x = e + 1;
    if (x < s.size() && (s[x] == '+' || s[x] == '-')) ++x;
    if (x >= s.size() || !std::isdigit((unsigned char)s[x])) return e;
    while (x < s.size() && std::isdigit((unsigned char)s[x])) ++x;
    return x;
}
// parseFloat: the longest decimal number the string starts with; 0 for none (the reference's parseFloat(s) || 0)
double leadingNumber(const std::string& s)
{
    size_t i = s.find_first_not_of(" \t\r\n");
    if (i == std::string::npos) return 0;
    size_t e = i;
    if (e < s.size() && (s[e] == '+' || s[e] == '-')) ++e;
    bool digits = false;
    e = pastDigits(s, e, digits);
    if (e < s.size() && s[e] == '.') e = pastDigits(s, e + 1, digits);
    if (!digits) return 0;
    e = pastExponent(s, e);
    const double v = std::strtod(s.substr(i, e - i).c_str(), nullptr);
    return std::isnan(v) ? 0 : v;
}
std::string trimmed(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
bool endsWith(const std::string& s, const char* tail)
{
    const std::string t(tail);
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}

std::vector<Track> tracksFrom(const json* defs)
{
    std::vector<Track> out;
    if (!defs || !defs->is_array()) return out;
    out.reserve(defs->size());
    for (const auto& d : *defs) {
        if (d.is_number()) {
            out.push_back({ Track::Kind::Fixed, d.get<double>() });
            continue;
        }
        if (!d.is_string()) {
            out.push_back({});
            continue;
        }
        const std::string s = trimmed(d.get<std::string>());
        if (endsWith(s, "fr")) out.push_back({ Track::Kind::Fr, leadingNumber(s) });
        else if (endsWith(s, "%")) out.push_back({ Track::Kind::Percent, leadingNumber(s) });
        else out.push_back({});
    }
    return out;
}

// tracksOf: one grid axis, each track's offset and size in `len`, with `gap` between. A track is a number (fixed), "Nfr"
// (a share of what the others leave), "N%" (of `len`) or "auto" (as large as its largest one-track item, from `need`).
std::vector<Span> tracksOf(const std::vector<Track>& defs, double len, double gap, const std::vector<double>& need)
{
    double fixed = gap * jsMax(0, (double)defs.size() - 1), frs = 0;
    std::vector<double> sizes;
    sizes.reserve(defs.size());   // (a fixed size, or -fr for a flexible track until the share is known)
    for (size_t i = 0; i < defs.size(); ++i) {
        const Track& d = defs[i];
        if (d.kind == Track::Kind::Fixed) {
            sizes.push_back(d.value);
            fixed += d.value;
            continue;
        }
        if (d.kind == Track::Kind::Fr) {
            sizes.push_back(-d.value);
            frs += d.value;
            continue;
        }
        if (d.kind == Track::Kind::Percent) {
            const double v = len * d.value / 100;
            sizes.push_back(v);
            fixed += v;
            continue;
        }
        const double v = i < need.size() ? need[i] : 0;
        sizes.push_back(v);
        fixed += v;
    }
    const double left = jsMax(0, len - fixed);
    std::vector<Span> out;
    out.reserve(defs.size());
    double at = 0;
    for (size_t i = 0; i < defs.size(); ++i) {
        const double size = defs[i].kind == Track::Kind::Fr ? (frs != 0 ? left * -sizes[i] / frs : 0) : sizes[i];
        out.push_back({ at, size });
        at += size + gap;
    }
    return out;
}

// autoRow, for dir "auto": true for a row. A row when the items fit across - their least main sizes (min, else basis or
// design size; nothing for one with an importance, which may give way), margins and gaps within the width, and each
// one's cross size within the height - else a column when they fit down; when both or neither fit, a row if the
// container is at least flipAt (1) times as wide as it is tall.
bool autoRow(const Container& L, double iw, double ih, const std::vector<Item>& items)
{
    const auto fits = [&](bool row) {
        const double main = row ? iw : ih, cross = row ? ih : iw;
        const int a = row ? 0 : 1;
        double need = (row ? L.colGap : L.rowGap) * jsMax(0, (double)items.size() - 1), tall = 0;
        for (const Item& it : items) {
            const Sides& m = it.margin;
            const double least = it.min ? *it.min : it.importance ? 0 : it.basis ? *it.basis : it.size[a];
            need += least + (row ? m[1] + m[3] : m[0] + m[2]);
            if (!it.importance) tall = jsMax(tall, it.size[1 - a] + (row ? m[0] + m[2] : m[1] + m[3]));
        }
        return need <= main && tall <= cross;
    };
    const bool across = fits(true), down = fits(false);
    return across != down ? across : iw >= ih * L.flipAt;
}

// gridCells: each item's cell (its own, or the next free one, row by row), then the tracks sized to the inner box.
struct Cell { size_t col, rw, cs, rs; };
struct Cells {
    std::vector<Cell> cells;
    std::vector<Span> X, Y;
};
Cells gridCells(const Container& L, const std::array<double, 4>& inner, const std::vector<Item>& items)
{
    static const std::vector<Track> oneColumn{ { Track::Kind::Fr, 1 } };
    const std::vector<Track>& cols = L.columns.empty() ? oneColumn : L.columns;
    std::vector<Cell> cells;
    cells.reserve(items.size());
    size_t next = 0;
    for (const Item& it : items) {
        const size_t cs = (size_t)std::max(1, it.columnSpan), rs = (size_t)std::max(1, it.rowSpan);
        size_t col, rw;
        if (it.placed) {
            col = (size_t)std::max(1, it.column) - 1;
            rw = (size_t)std::max(1, it.row) - 1;
        } else {
            col = next % cols.size();
            rw = next / cols.size();
        }
        next = std::max(next, rw * cols.size() + col + cs);
        cells.push_back({ col, rw, cs, rs });
    }
    size_t nRows = L.rows.size();
    for (const Cell& c : cells) nRows = std::max(nRows, c.rw + c.rs);
    std::vector<Track> rowDefs(L.rows);
    rowDefs.resize(nRows);   // (the rows past those written: auto)
    // (an auto track: as large as its largest item that sits in it alone)
    const auto need = [&](int axis, size_t count) {
        std::vector<double> out(count, 0.0);
        for (size_t k = 0; k < items.size(); ++k) {
            const size_t start = axis ? cells[k].rw : cells[k].col, span = axis ? cells[k].rs : cells[k].cs;
            if (start < count && span == 1) out[start] = jsMax(out[start], items[k].size[axis]);
        }
        return out;
    };
    auto X = tracksOf(cols, inner[2], L.colGap, need(0, cols.size()));
    auto Y = tracksOf(rowDefs, inner[3], L.rowGap, need(1, nRows));
    return { std::move(cells), std::move(X), std::move(Y) };
}

// gridBoxes: each item in its cell, stretched unless aligned.
std::vector<Placed> gridBoxes(const Container& L, const std::array<double, 4>& inner, const std::vector<Item>& items)
{
    const auto [cells, X, Y] = gridCells(L, inner, items);
    std::vector<Placed> out;
    out.reserve(items.size());
    for (size_t k = 0; k < items.size(); ++k) {
        const Item& it = items[k];
        const Cell& c = cells[k];
        const Sides& m = it.margin;
        const double x0 = c.col < X.size() ? X[c.col].at : 0;
        const Span x1 = X[std::min(c.col + c.cs - 1, X.size() - 1)];
        const double y0 = c.rw < Y.size() ? Y[c.rw].at : 0;
        const Span y1 = Y[std::min(c.rw + c.rs - 1, Y.size() - 1)];
        const double cw = x1.at + x1.size - x0 - m[1] - m[3], ch = y1.at + y1.size - y0 - m[0] - m[2];
        const Align a = effective(it.align, L);
        const double bw = a == Align::Stretch ? cw : it.size[0], bh = a == Align::Stretch ? ch : it.size[1];
        const double ox = a == Align::Center ? (cw - bw) / 2 : a == Align::End ? cw - bw : 0;
        const double oy = a == Align::Center ? (ch - bh) / 2 : a == Align::End ? ch - bh : 0;
        out.push_back({ { inner[0] + x0 + m[3] + ox, inner[1] + y0 + m[0] + oy, bw, bh }, 1 });
    }
    return out;
}

// a justified line's lead: where its first item starts, of the free length left by its n items
double justifyLead(Justify j, double free, double nf)
{ return j == Justify::Center ? free / 2 : j == Justify::End ? free : j == Justify::SpaceAround ? free / nf / 2 : j == Justify::SpaceEvenly ? free / (nf + 1) : 0; }
// a justified line's spacing: what each of its n items adds to the gap after it, of the free length
double justifySpacing(Justify j, double free, double nf, size_t n)
{ return j == Justify::SpaceBetween ? (n > 1 ? free / (nf - 1) : 0) : j == Justify::SpaceAround ? free / nf : j == Justify::SpaceEvenly ? free / (nf + 1) : 0; }

}

namespace detail {
Align effectiveAlign(Align own, const Container& L) { return effective(own, L); }
bool autoRow(const Container& L, double iw, double ih, const std::vector<Item>& items) { return ::ooidget::layout::autoRow(L, iw, ih, items); }

// 6. justify and align: a line's items placed along it from its start, and across it at lineAt
void placeLine(const Container& L, bool row, const std::array<double, 4>& inner, double main, double lc, double lineAt, Run* ln, size_t n, const double* gaps)
{
    double used = 0;
    for (size_t i = 0; i < n; ++i) used += ln[i].size + ln[i].mm + gaps[i];
    const double free = jsMax(0, main - used), nf = (double)n;
    const Justify j = L.justify;
    double pos = justifyLead(j, free, nf);
    const double extra = justifySpacing(j, free, nf, n);
    for (size_t i = 0; i < n; ++i) {
        Run& x = ln[i];
        const Sides& m = x.it->margin;
        const Align a = effective(x.it->align, L);
        const double avail = lc - x.cm;
        const double cs = a == Align::Stretch ? avail : (row ? x.it->size[1] : x.it->size[0]);
        const double co = (row ? m[0] : m[3]) + (a == Align::Center ? (avail - cs) / 2 : a == Align::End ? avail - cs : 0);
        const double at = pos + (row ? m[3] : m[0]);
        std::array<double, 4> r;
        if (x.fade < 1) {
            const double c = at + x.size / 2, mw = x.full * x.fade, cw = cs * x.fade, cc = lineAt + co + cs / 2;
            r = row ? std::array<double, 4>{ c - mw / 2, cc - cw / 2, mw, cw } : std::array<double, 4>{ cc - cw / 2, c - mw / 2, cw, mw };
        } else r = row ? std::array<double, 4>{ at, lineAt + co, x.size, cs } : std::array<double, 4>{ lineAt + co, at, cs, x.size };
        x.rect = { r[0] + inner[0], r[1] + inner[1], r[2], r[3] };
        pos += x.size + x.mm + gaps[i] + extra;
    }
}
}
using detail::Run;

namespace {
// a widget's pair o[k] ([w, h]), each value not given a or b
std::array<double, 2> pairOr(const json& o, const char* k, double a, double b)
{
    const json* v = member(o, k);
    return v && v->is_array() ? std::array<double, 2>{ numberAt(*v, 0, a), numberAt(*v, 1, b) } : std::array<double, 2>{ a, b };
}
// a widget's aspect rule at width w: the one given, or of a list the first whose `below` w is under (or that has none)
const json* aspectAt(const json& widget, double w)
{
    const json* asp = member(widget, "aspect");
    if (!asp || !asp->is_array()) return asp;
    for (const auto& a : *asp) {
        const auto below = numberOf(a, "below");
        if (!below || w < *below) return &a;
    }
    return nullptr;
}
// w x h held within an aspect rule's min and max: the height cut for the least, then the width for the most
void withinAspect(const json* asp, double& w, double& h)
{
    if (!asp) return;
    if (const auto lo = numberOf(*asp, "min"); lo && w / h < *lo) h = std::floor(w / *lo);
    if (const auto hi = numberOf(*asp, "max"); hi && w / h > *hi) w = std::floor(h * *hi);
}
}

Fit fitOf(const json& widget, double aw, double ah)
{
    const auto [sw, sh] = pairOr(widget, "size", aw, ah);
    const auto [minW, minH] = pairOr(widget, "minSize", 0, 0);
    const auto [maxW, maxH] = pairOr(widget, "maxSize", kInf, kInf);
    const json* sc = member(widget, "scaling");
    double bw = sw, bh = sh;
    if (const json* base = sc ? member(*sc, "base") : nullptr; base && base->is_array()) {
        bw = numberAt(*base, 0, sw);
        bh = numberAt(*base, 1, sh);
    }
    const double k = truthy(sc) ? jsMin(numberOf(*sc, "max").value_or(2), jsMax(numberOf(*sc, "min").value_or(0.5), std::sqrt((aw / bw) * (ah / bh)))) : 1;
    double w = jsMin(maxW, jsMax(jsMax(minW, 1), std::floor(aw / k)));
    double h = jsMin(maxH, jsMax(jsMax(minH, 1), std::floor(ah / k)));
    withinAspect(aspectAt(widget, w), w, h);
    return { w, h, jsMin(jsMin(k, aw / w), ah / h) };
}

Sides sides(const json* v)
{
    if (!v) return {};
    if (v->is_number()) {
        const double a = v->get<double>();
        return { a, a, a, a };
    }
    if (!v->is_array()) return {};
    if (v->size() == 2) {
        const double a = numberAt(*v, 0, 0), b = numberAt(*v, 1, 0);
        return { a, b, a, b };
    }
    if (v->size() == 4) return { numberAt(*v, 0, 0), numberAt(*v, 1, 0), numberAt(*v, 2, 0), numberAt(*v, 3, 0) };
    const double a = numberAt(*v, 0, 0);
    return { a, a, a, a };
}

namespace {
std::vector<std::string> names(const json* v)
{
    std::vector<std::string> out;
    if (v && v->is_string()) out.push_back(v->get<std::string>());
    else if (v && v->is_array())
        for (const auto& x : *v)
            if (x.is_string()) out.push_back(x.get<std::string>());
    return out;
}
Break breakOf(const json* v)
{
    if (!v) return {};
    if (v->is_number()) return { Break::Kind::Cost, v->get<double>() };
    if (v->is_string()) return { *v == "always" ? Break::Kind::Always : *v == "avoid" ? Break::Kind::Avoid : Break::Kind::None, 0 };
    return {};
}
// "landscape", "portrait", "square" or a list of them, as Orientation bits; 0 for none given
unsigned char orientationsOf(const json* o)
{
    const auto bit = [](const json& v) -> unsigned char { return v == "landscape" ? Landscape : v == "portrait" ? Portrait : v == "square" ? Square : 0; };
    if (!o) return 0;
    if (!o->is_array()) return bit(*o);
    unsigned char out = 0;
    for (const auto& x : *o) out |= bit(x);
    return out;
}
std::optional<Snap::Edge> edgeOf(const std::string& s)
{
    using E = Snap::Edge;
    return s == "left" ? E::Left : s == "right" ? E::Right : s == "top" ? E::Top : s == "bottom" ? E::Bottom : s == "centerX" ? E::CenterX : s == "centerY" ? E::CenterY : std::optional<E>();
}
// an arrange member: given, else the token layout.arrange.<name>, else its default
double arrangeNumber(const json& a, const json* tokens, const char* k, double fallback)
{
    if (const auto v = numberOf(a, k)) return *v;
    if (tokens && tokens->is_object())
        if (const auto t = tokens->find(std::string("layout.arrange.") + k); t != tokens->end() && t->is_number()) return t->get<double>();
    return fallback;
}
// a layout.arrange that is on (a its value: an object, else true), each member given, a token, or its default
void readArrange(Arrange& r, const json* a, const json* tokens)
{
    static const json none = json::object();
    const json& o = a->is_object() ? *a : none;
    r.on = true;
    r.fill = arrangeNumber(o, tokens, "fill", r.fill);
    r.size = arrangeNumber(o, tokens, "size", r.size);
    r.order = arrangeNumber(o, tokens, "order", r.order);
    r.lines = arrangeNumber(o, tokens, "lines", r.lines);
    r.step = arrangeNumber(o, tokens, "step", r.step);
    if (!(r.step > 0)) r.step = 1;
    r.orders = (int)std::clamp(arrangeNumber(o, tokens, "orders", r.orders), 1.0, 256.0);
    r.info = arrangeNumber(o, tokens, "info", r.info);
    r.hold = arrangeNumber(o, tokens, "hold", r.hold);
    r.placements = (int)std::clamp(arrangeNumber(o, tokens, "placements", r.placements), 1.0, 256.0);
    r.scaleFloor = std::clamp(arrangeNumber(o, tokens, "scaleFloor", r.scaleFloor), 0.05, 1.0);
    const json* t = member(o, "target");
    r.targetAspect = t ? numberOf(*t, "aspect") : std::nullopt;
    const auto weight = t ? numberOf(*t, "weight") : std::nullopt;
    r.targetWeight = weight ? *weight : arrangeNumber(none, tokens, "targetWeight", r.targetWeight);
}
// a justify keyword's value; any other, start
Justify justifyOf(const std::string& s)
{
    return s == "center"        ? Justify::Center :
           s == "end"           ? Justify::End :
           s == "space-between" ? Justify::SpaceBetween :
           s == "space-around"  ? Justify::SpaceAround :
           s == "space-evenly"  ? Justify::SpaceEvenly :
                                  Justify::Start;
}
// gapsOf: the two gaps, row gap and column gap, from a number or a pair
void readGaps(Container& c, const json& g)
{
    if (g.is_array()) {
        c.rowGap = numberAt(g, 0, 0);
        c.colGap = numberAt(g, 1, 0);
    } else if (g.is_number()) c.rowGap = c.colGap = g.get<double>();
}

// o[k] into out when it is a string
void readString(const json& o, const char* k, std::string& out)
{
    if (const json* v = member(o, k); v && v->is_string()) out = v->get<std::string>();
}
// aspect: a fixed ratio (a number, 0 none), or a range (an object or array of min and max)
void readAspect(Item& it, const json* a)
{
    if (!a) return;
    if (a->is_number()) {
        if (a->get<double>() != 0) {
            it.aspect = Item::Aspect::Ratio;
            it.ratio = a->get<double>();
        }
    } else if (a->is_object() || a->is_array()) {
        it.aspect = Item::Aspect::Range;
        it.aspectMin = numberOf(*a, "min").value_or(0);
        it.aspectMax = numberOf(*a, "max").value_or(0);
    }
}
// cell: the lines it starts at and its spans, each 1 when not given (or 0); placed when it names a column or a row
void readCell(Item& it, const json* c)
{
    if (!c) return;
    const auto line = [&](const char* k) {
        const double v = numberOf(*c, k).value_or(0);
        return v != 0 ? (int)v : 1;
    };
    it.placed = numberOf(*c, "column") || numberOf(*c, "row");
    it.column = line("column");
    it.row = line("row");
    it.columnSpan = line("columnSpan");
    it.rowSpan = line("rowSpan");
}
// a snap entry v under the edge it places, k: none unless k is an edge and v an object that names its target
std::optional<Snap> snapOf(const std::string& k, const json& v)
{
    const auto key = edgeOf(k);
    if (!key || !v.is_object()) return std::nullopt;
    Snap sn;
    sn.key = *key;
    sn.side = *key;
    if (const json* sd = member(v, "side"); sd && sd->is_string())
        if (const auto e2 = edgeOf(sd->get<std::string>())) sn.side = *e2;
    if (const json* to = member(v, "to"); to && to->is_string()) sn.to = to->get<std::string>();
    else return std::nullopt;
    sn.gap = numberOf(v, "gap");
    return sn;
}
void readSnaps(Item& it, const json* s)
{
    if (!s || !s->is_object()) return;
    for (const auto& [k, v] : s->items())
        if (auto sn = snapOf(k, v)) it.snaps.push_back(std::move(*sn));
}
// a placement's edge keyword; any other, none (in the flow)
Placement::Edge placementEdge(const json& v)
{ return v == "top" ? Placement::Edge::Top : v == "bottom" ? Placement::Edge::Bottom : v == "left" ? Placement::Edge::Left : v == "right" ? Placement::Edge::Right : Placement::Edge::None; }
// placements: the candidate places, each an object
void readPlacements(Item& it, const json* ps)
{
    if (!ps || !ps->is_array()) return;
    for (const auto& p : *ps) {
        if (!p.is_object()) continue;
        Placement c;
        readString(p, "id", c.id);
        readString(p, "presentation", c.presentation);
        if (const json* v = member(p, "edge"); v && v->is_string()) c.edge = placementEdge(*v);
        c.rank = numberOf(p, "prefer").value_or(0);
        c.orientations = orientationsOf(member(p, "orientation"));
        it.placements.push_back(std::move(c));
    }
}
void readPrefer(Prefer& pr, const json* p)
{
    if (!p || !p->is_object()) return;
    pr.size = numberOf(*p, "size");
    pr.aspect = numberOf(*p, "aspect");
    pr.weight = numberOf(*p, "weight").value_or(1);
}
void readPlace(Place& pl, const json* p)
{
    if (!p || !p->is_object()) return;
    if (const json* pin = member(*p, "pin")) pl.pin = *pin == "start" ? Place::Pin::Start : *pin == "end" ? Place::Pin::End : truthy(pin) ? Place::Pin::Keep : Place::Pin::None;
    pl.before = names(member(*p, "before"));
    pl.after = names(member(*p, "after"));
    readString(*p, "with", pl.with);
    pl.alone = truthy(member(*p, "alone"));
    pl.lineStart = numberOf(*p, "lineStart").value_or(0);
    pl.lineEnd = numberOf(*p, "lineEnd").value_or(0);
    pl.breakBefore = breakOf(member(*p, "breakBefore"));
    pl.breakAfter = breakOf(member(*p, "breakAfter"));
}
}

Container containerOf(const json& L, const json* tokens)
{
    Container c;
    if (const json* a = member(L, "arrange"); truthy(a)) readArrange(c.arrange, a, tokens);
    if (const json* d = member(L, "dir"); d && d->is_string()) c.dir = *d == "auto" ? Dir::Auto : *d == "column" ? Dir::Column : Dir::Row;
    if (const json* j = member(L, "justify"); j && j->is_string()) c.justify = justifyOf(j->get_ref<const std::string&>());
    c.align = alignOf(member(L, "align"));
    c.wrap = truthy(member(L, "wrap"));
    c.pad = sides(member(L, "pad"));
    c.flipAt = numberOf(L, "flipAt").value_or(1);
    if (const json* g = member(L, "gap")) readGaps(c, *g);
    if (const json* g = member(L, "grid"); truthy(g)) {
        c.grid = true;
        c.columns = tracksFrom(member(*g, "columns"));
        c.rows = tracksFrom(member(*g, "rows"));
    }
    return c;
}

Item itemOf(const json& e, double w, double h, std::optional<double> basis)
{
    Item it;
    it.size[0] = w;
    it.size[1] = h;
    it.basis = basis;
    it.flex = numberOf(e, "flex").value_or(0);
    it.min = numberOf(e, "min");
    it.max = numberOf(e, "max");
    it.importance = numberOf(e, "importance");
    it.minScale = numberOf(e, "minScale");
    it.align = alignOf(member(e, "align"));
    it.margin = sides(member(e, "margin"));
    if (const json* y = member(e, "yield"); y && y->is_string()) it.shrink = *y == "shrink";
    readAspect(it, member(e, "aspect"));
    readCell(it, member(e, "cell"));
    readString(e, "id", it.id);
    it.optional = truthy(member(e, "optional"));
    readSnaps(it, member(e, "snap"));
    it.presentations = presentationsOf(member(e, "presentations"));   // (a conformance item's own; the core reads its component's)
    readPlacements(it, member(e, "placements"));
    readString(e, "placement", it.placement);
    readString(e, "group", it.group);
    readPrefer(it.prefer, member(e, "prefer"));
    readPlace(it.place, member(e, "place"));
    return it;
}

std::vector<Presentation> presentationsOf(const json* list)
{
    std::vector<Presentation> out;
    if (!list || !list->is_array()) return out;
    const auto pair = [](const json& o, const char* k) -> std::optional<Pair> {
        const json* v = member(o, k);
        return v && v->is_array() && v->size() == 2 ? std::optional<Pair>(Pair{ numberAt(*v, 0, 0), numberAt(*v, 1, 0) }) : std::nullopt;
    };
    for (const auto& p : *list) {
        if (!p.is_object()) continue;
        Presentation r;
        if (const json* id = member(p, "id"); id && id->is_string()) r.id = id->get<std::string>();
        r.info = numberOf(p, "info").value_or(1);
        r.min = pair(p, "min");
        r.prefer = pair(p, "prefer");
        r.max = pair(p, "max");
        r.orientations = orientationsOf(member(p, "orientation"));
        out.push_back(std::move(r));
    }
    return out;
}

unsigned char orientationOf(double r, unsigned char previous, bool resizing, double t, double hold)
{
    const double lo = 1 / t, hi = t;
    const auto plain = [&](double l, double h) -> unsigned char { return r < l ? Portrait : r > h ? Landscape : Square; };
    if (!resizing || !previous || !(r > 0)) return plain(lo, hi);
    if (previous == Portrait) return r > lo * (1 + hold) ? plain(lo, hi) : Portrait;
    if (previous == Landscape) return r < hi * (1 - hold) ? plain(lo, hi) : Landscape;
    return plain(lo * (1 - hold), hi * (1 + hold));
}

const char* orientationName(unsigned char o) { return o == Portrait ? "portrait" : o == Square ? "square" : "landscape"; }

Item withPresentation(const Item& it, int k, bool row)
{
    if (k < 0 || k >= (int)it.presentations.size()) return it;
    Item out = it;
    applyPresentation(out, it.presentations[(size_t)k], k, row);
    return out;
}

void applyPresentation(Item& out, const Presentation& p, int k, bool row)
{
    const int a = row ? 0 : 1;
    const std::optional<Pair> size = p.prefer ? p.prefer : p.min;
    if (size) {
        out.size[0] = (*size)[0];
        out.size[1] = (*size)[1];
        out.basis = (*size)[a];
    }
    out.min = p.min ? std::optional<double>((*p.min)[a]) : std::nullopt;
    out.max = p.max ? std::optional<double>((*p.max)[a]) : std::nullopt;
    out.shown = k;
}

Item sizingOf(const Item& it)
{
    Item v;
    v.size[0] = it.size[0];
    v.size[1] = it.size[1];
    v.basis = it.basis;
    v.min = it.min;
    v.max = it.max;
    v.importance = it.importance;
    v.minScale = it.minScale;
    v.flex = it.flex;
    v.align = it.align;
    v.margin = it.margin;
    v.aspect = it.aspect;
    v.ratio = it.ratio;
    v.aspectMin = it.aspectMin;
    v.aspectMax = it.aspectMax;
    v.shrink = it.shrink;
    v.prefer = it.prefer;
    v.shown = it.shown;
    return v;
}

int compactOf(const Item& it)
{
    for (size_t k = 0; k < it.presentations.size(); ++k)
        if (it.presentations[k].id == "compact") return (int)k;
    return it.presentations.size() >= 2 ? (int)it.presentations.size() - 1 : -1;
}

Item itemOf(const json& e)
{
    const json& s = e.at("size");
    return itemOf(e, s.at(0).get<double>(), s.at(1).get<double>(), numberOf(e, "basis"));
}

namespace {
// The steps of "Laying out a row or column", each its own: the items' main sizes, their lines, and on each line growing,
// collapsing and never overlapping before it is justified and aligned (detail::placeLine)

// an aspect range's limits on a run's main size, from the cross size c: a row's width is c x aspect, a column's height
// c / aspect
void clampToAspect(Run& x, bool row, double c)
{
    const double lo = x.it->aspectMin, hi = x.it->aspectMax;
    if (lo != 0) {
        if (row) x.min = jsMax(x.min, c * lo);
        else x.max = jsMin(x.max, c / lo);
    }
    if (hi != 0) {
        if (row) x.max = jsMin(x.max, c * hi);
        else x.min = jsMax(x.min, c / hi);
    }
    if (x.min > x.max) x.min = x.max;
    x.size = jsMin(x.max, jsMax(x.min, x.size));
}

// 1. main sizes: an item's basis (else its size) within its min and max - a fixed aspect's taken from the cross size
std::vector<Run> mainSizes(const Container& L, bool row, double cross, const std::vector<Item>& items)
{
    std::vector<Run> its;
    its.reserve(items.size());
    for (const Item& it : items) {
        const Sides& m = it.margin;
        Run x{ &it, row ? m[3] + m[1] : m[0] + m[2], row ? m[0] + m[2] : m[3] + m[1], it.basis ? *it.basis : (row ? it.size[0] : it.size[1]), it.flex, it.min.value_or(0), it.max.value_or(kInf), 0, 1,
               {} };
        x.size = jsMin(x.max, jsMax(x.min, x.size));
        if (it.aspect == Item::Aspect::Ratio && !L.wrap) {
            const double c = cross - x.cm;
            x.size = row ? c * it.ratio : c / it.ratio;
            x.flex = 0;
        }
        if (it.aspect == Item::Aspect::Range && !L.wrap) clampToAspect(x, row, cross - x.cm);
        its.push_back(x);
    }
    return its;
}

// 2. lines, each a range of the runs: one unless the flow wraps, then as many items as fit the main length each
struct LineRange { size_t start, end; };
std::vector<LineRange> linesOf(const Container& L, const std::vector<Run>& its, double gap, double main)
{
    std::vector<LineRange> lines;
    if (!L.wrap) {
        lines.push_back({ 0, its.size() });
        return lines;
    }
    size_t start = 0;
    double used = 0;
    for (size_t i = 0; i < its.size(); ++i) {
        const Run& x = its[i];
        const double need = x.size + x.mm + (i > start ? gap : 0);
        if (i > start && used + need > main) {
            lines.push_back({ start, i });
            start = i;
            used = 0;
        }
        used += x.size + x.mm + (i > start ? gap : 0);
    }
    if (start < its.size()) lines.push_back({ start, its.size() });
    return lines;
}

// one line's runs and the gap after each (gaps[i]: the gap after item i), with the buffers its steps reuse line to line
struct FlowLine {
    Run* ln;
    size_t n;
    std::vector<double>& gaps;
    double length() const   // (its items, their margins and gaps, along the main axis)
    {
        double a = 0;
        for (size_t i = 0; i < n; ++i) a += ln[i].size + ln[i].mm + gaps[i];
        return a;
    }
    double crossSize(bool row) const   // (a wrapped line's: its tallest item, with its margins, across)
    {
        double lc = 0;
        for (size_t i = 0; i < n; ++i) lc = jsMax(lc, (row ? ln[i].it->size[1] : ln[i].it->size[0]) + ln[i].cm);
        return lc;
    }
};

// 3. growing: the free room shared by flex, an item clamped by its min or max frozen and the rest shared again
void grow(const FlowLine& f, double main, std::vector<char>& frozen, std::vector<double>& base)
{
    Run* ln = f.ln;
    const size_t n = f.n;
    frozen.resize(n);
    for (size_t i = 0; i < n; ++i) frozen[i] = ln[i].flex == 0;
    base.resize(n);
    for (size_t round = 0; round <= n; ++round) {
        size_t open = 0;
        double totalFlex = 0;
        for (size_t i = 0; i < n; ++i)
            if (!frozen[i]) {
                ++open;
                totalFlex += ln[i].flex;
            }
        const double free = main - f.length();
        if (!open || free <= 0 || totalFlex <= 0) break;
        for (size_t i = 0; i < n; ++i) base[i] = ln[i].size;
        bool clamped = false;
        for (size_t i = 0; i < n; ++i) {
            if (frozen[i]) continue;
            Run& x = ln[i];
            const double want = base[i] + free * x.flex / totalFlex;
            x.size = jsMin(x.max, jsMax(x.min, want));
            if (x.size != want) {
                frozen[i] = true;
                clamped = true;
            }
        }
        if (!clamped) break;
        for (size_t i = 0; i < n; ++i)
            if (!frozen[i]) ln[i].size = base[i];
    }
}

// a group's items that shrink, shrunk toward their minimums in proportion to what each has above it: what they gave
double shrinkGroup(Run* ln, const size_t* group, size_t count, double over)
{
    const auto above = [&](size_t i) { return jsMax(0, ln[i].size - ln[i].it->min.value_or(0)); };
    double spare = 0;
    for (size_t g = 0; g < count; ++g)
        if (ln[group[g]].it->shrink) spare += above(group[g]);
    if (!(spare > 0)) return 0;
    const double give = jsMin(over, spare);
    for (size_t g = 0; g < count; ++g) {
        Run& x = ln[group[g]];
        if (!x.it->shrink) continue;
        const double d = give * above(group[g]) / spare;
        x.size -= d;
        x.full -= d;
    }
    return give;
}

// a group faded, with the gaps beside it (each once), the same share all: what they gave of what overflows
double fadeGroup(const FlowLine& f, const size_t* group, size_t count, std::vector<size_t>& gs, double over)
{
    Run* ln = f.ln;
    gs.clear();
    if (f.n > 1)
        for (size_t g = 0; g < count; ++g) {
            const size_t i = group[g], at = i > 0 ? i - 1 : 0;
            if (std::find(gs.begin(), gs.end(), at) == gs.end()) gs.push_back(at);
        }
    double room = 0;
    for (size_t g = 0; g < count; ++g) room += ln[group[g]].size;
    for (const size_t g : gs) room += f.gaps[g];
    const double take = jsMin(room, over);
    const double keep = room > 0 ? 1 - take / room : 0;
    for (const size_t g : gs) f.gaps[g] *= keep;
    for (size_t g = 0; g < count; ++g) {
        Run& x = ln[group[g]];
        x.size *= keep;
        x.fade = x.full != 0 ? x.size / x.full : 0;
    }
    return take;
}

// 4. collapsing: what overflows taken from the least important first, a group of equal importance at a time - shrunk to
// its minimums, then faded with the gaps beside it. Returns what still overflows
double collapse(const FlowLine& f, bool wrap, double main, std::vector<size_t>& order, std::vector<size_t>& gs)
{
    Run* ln = f.ln;
    const size_t n = f.n;
    for (size_t i = 0; i < n; ++i) ln[i].full = ln[i].size;
    double over = wrap ? 0 : f.length() - main;
    order.clear();
    for (size_t i = 0; i < n; ++i)
        if (ln[i].it->importance) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const double ia = *ln[a].it->importance, ib = *ln[b].it->importance;
        return ia != ib ? ia < ib : a < b;
    });
    // (items of equal importance are one group: they shrink and give way together, all shown or none)
    for (size_t s = 0; s < order.size();) {
        if (over <= 1e-9) break;
        size_t e = s;
        while (e < order.size() && *ln[order[e]].it->importance == *ln[order[s]].it->importance) ++e;
        const size_t* group = order.data() + s;
        const size_t count = e - s;
        s = e;
        over -= shrinkGroup(ln, group, count, over);   // (nothing to give: over less 0, itself)
        if (over <= 1e-9) break;
        over -= fadeGroup(f, group, count, gs, over);
    }
    return over;
}

// 5. never overlapping: what still overflows taken from the unfaded items, in proportion
void neverOverlap(const FlowLine& f, double over)
{
    if (over <= 1e-9) return;
    Run* ln = f.ln;
    double total = 0;
    for (size_t i = 0; i < f.n; ++i)
        if (ln[i].fade >= 1) total += ln[i].size;
    if (total <= 0) return;
    const double k = jsMax(0, (total - over) / total);
    for (size_t i = 0; i < f.n; ++i)
        if (ln[i].fade >= 1) {
            ln[i].size *= k;
            ln[i].full = ln[i].size;
        }
}

std::vector<Placed> flowBoxes(const Container& L, double w, double h, const std::vector<Item>& items, const std::array<double, 4>& inner);

// 7. an item faded past its minScale is gone: laid out again without it, its room and gap go to the rest
std::vector<Placed> placedOf(const Container& L, double w, double h, const std::vector<Run>& its, const std::array<double, 4>& inner)
{
    const auto stays = [](const Run& x) { return x.fade >= x.it->minScale.value_or(kDefaultMinScale); };
    std::vector<Placed> out;
    out.reserve(its.size());
    if (!L.wrap && !std::all_of(its.begin(), its.end(), stays)) {
        std::vector<Item> kept;
        kept.reserve(its.size());
        for (const Run& x : its)
            if (stays(x)) kept.push_back(*x.it);
        const auto again = flowBoxes(L, w, h, kept, inner);
        size_t k = 0;
        for (const Run& x : its) out.push_back(stays(x) ? again[k++] : Placed{ {}, 0 });
        return out;
    }
    for (const Run& x : its) out.push_back({ x.rect, x.fade });
    return out;
}

// a row or column, every item in the flow
std::vector<Placed> flowBoxes(const Container& L, double w, double h, const std::vector<Item>& items, const std::array<double, 4>& inner)
{
    const bool row = L.dir == Dir::Auto ? autoRow(L, inner[2], inner[3], items) : L.dir != Dir::Column;
    const double gap = row ? L.colGap : L.rowGap, lineGap = row ? L.rowGap : L.colGap;
    const double main = row ? inner[2] : inner[3], cross = row ? inner[3] : inner[2];

    std::vector<Run> its = mainSizes(L, row, cross, items);
    std::vector<double> gaps, base;
    std::vector<char> frozen;
    std::vector<size_t> order, gs;   // (kept across lines)
    double lineAt = 0;
    for (const LineRange& line : linesOf(L, its, gap, main)) {
        const FlowLine f{ its.data() + line.start, line.end - line.start, gaps };
        const double lc = L.wrap ? f.crossSize(row) : cross;
        gaps.assign(f.n, gap);
        if (f.n) gaps[f.n - 1] = 0;
        grow(f, main, frozen, base);
        neverOverlap(f, collapse(f, L.wrap, main, order, gs));
        detail::placeLine(L, row, inner, main, lc, lineAt, f.ln, f.n, gaps.data());   // (6. justify and align)
        lineAt += lc + lineGap;
    }
    return placedOf(L, w, h, its, inner);
}
}

std::array<double, 4> innerOf(const Container& L, double w, double h)
{
    const Sides& pad = L.pad;
    return { pad[3], pad[0], w - pad[1] - pad[3], h - pad[0] - pad[2] };
}

GridTracks gridTracks(const Container& L, double w, double h, const std::vector<Item>& items)
{
    const auto inner = innerOf(L, w, h);
    auto c = gridCells(L, inner, items);
    return { inner, std::move(c.X), std::move(c.Y) };
}

std::vector<Placed> layoutBoxes(const Container& L, double w, double h, const std::vector<Item>& items)
{
    const auto inner = innerOf(L, w, h);
    if (L.grid) return gridBoxes(L, inner, items);
    if (L.arrange.on && L.wrap) return arrangeBoxes(L, w, h, items).boxes;
    const bool snapped = std::any_of(items.begin(), items.end(), [](const Item& it) { return !it.snaps.empty(); });
    if (!snapped) return flowBoxes(L, w, h, items, inner);
    std::vector<Item> flow;
    std::vector<size_t> at;
    for (size_t i = 0; i < items.size(); ++i)
        if (!items[i].outOfFlow()) {
            flow.push_back(items[i]);
            at.push_back(i);
        }
    const auto placed = flowBoxes(L, w, h, flow, inner);
    std::vector<Placed> out(items.size(), Placed{ {}, 1 });
    for (size_t j = 0; j < at.size(); ++j) out[at[j]] = placed[j];
    detail::snapBoxes(L, inner, items, out);
    return out;
}

namespace {
// an edge's coordinate in the box r
double edgeAt(const std::array<double, 4>& r, Snap::Edge e)
{
    using E = Snap::Edge;
    return e == E::Left ? r[0] : e == E::Right ? r[0] + r[2] : e == E::Top ? r[1] : e == E::Bottom ? r[1] + r[3] : e == E::CenterX ? r[0] + r[2] / 2 : r[1] + r[3] / 2;
}
bool horizontal(Snap::Edge e)
{
    using E = Snap::Edge;
    return e == E::Left || e == E::Right || e == E::CenterX;
}
// one axis of a snapped box, its offset and size, from the edges its snaps put it at: both, stretched between them; one,
// moved to it; the centre line, centred on it
void placeAxis(double& at, double& size, const std::optional<double>& lo, const std::optional<double>& hi, const std::optional<double>& mid)
{
    if (lo && hi) {
        at = *lo;
        size = *hi - *lo;
    } else if (lo) at = *lo;
    else if (hi) at = *hi - size;
    else if (mid) at = *mid - size / 2;
}

// snapBoxes' items and their boxes as the snaps are solved, and which are done
struct Snapping {
    const Container& L;
    const std::array<double, 4>& inner;
    const std::vector<Item>& items;
    std::vector<Placed>& boxes;
    size_t n = items.size();
    std::vector<char> done = std::vector<char>(n, 0);   // (solved, or with nothing to solve)

    // (each snap's target: an item index, or n for a box - its group's or the parent's)
    std::optional<size_t> targetOf(size_t i, const Snap& s, std::array<double, 4>& box) const
    {
        if (s.to == "@parent" || (s.to == "@group" && items[i].group.empty())) {
            box = inner;
            return n;
        }
        if (s.to == "@group") {
            if (!groupBox(i, box)) box = inner;
            return n;
        }
        for (size_t k = 0; k < n; ++k)
            if (k != i && items[k].id == s.to && boxes[k].fade > 0) {
                box = boxes[k].rect;
                return k;
            }
        return std::nullopt;
    }
    // the box around the other shown items of item i's group; false when there are none
    bool groupBox(size_t i, std::array<double, 4>& box) const
    {
        bool any = false;
        double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        for (size_t k = 0; k < n; ++k) {
            if (k == i || items[k].group != items[i].group || boxes[k].fade <= 0) continue;
            const auto& r = boxes[k].rect;
            if (!any) {
                x0 = r[0];
                y0 = r[1];
                x1 = r[0] + r[2];
                y1 = r[1] + r[3];
                any = true;
            } else {
                x0 = std::min(x0, r[0]);
                y0 = std::min(y0, r[1]);
                x1 = std::max(x1, r[0] + r[2]);
                y1 = std::max(y1, r[1] + r[3]);
            }
        }
        if (any) box = { x0, y0, x1 - x0, y1 - y0 };
        return any;
    }
    // (targets before what snaps to them: an item waits while one of its sibling targets has snaps still to solve)
    bool ready(size_t i) const
    {
        bool ok = true;
        std::array<double, 4> box{};
        for (const Snap& s : items[i].snaps) {
            const auto t = targetOf(i, s, box);
            if (t && *t < n && !done[*t]) ok = false;
            if (s.to == "@group")
                for (size_t k = 0; k < n; ++k)
                    if (k != i && items[k].group == items[i].group && !items[i].group.empty() && !done[k]) ok = false;
        }
        return ok;
    }
    // item i's box put at the edges its snaps name, on each axis
    void solve(size_t i)
    {
        using E = Snap::Edge;
        auto& r = boxes[i].rect;
        std::array<double, 4> box{};
        std::optional<double> lo[2], hi[2], mid[2];   // (per axis: the near edge, the far edge, the centre line)
        for (const Snap& s : items[i].snaps) {
            if (!targetOf(i, s, box)) continue;
            const int ax = horizontal(s.key) ? 0 : 1;
            const double g = s.gap ? *s.gap : (ax == 0 ? L.colGap : L.rowGap), t = edgeAt(box, s.side);
            if (s.key == E::Left || s.key == E::Top) lo[ax] = t + g;
            else if (s.key == E::Right || s.key == E::Bottom) hi[ax] = t - g;
            else mid[ax] = t + g;
        }
        for (int ax = 0; ax < 2; ++ax) placeAxis(r[(size_t)ax], r[(size_t)ax + 2], lo[ax], hi[ax], mid[ax]);
    }
};
}

namespace detail {
void snapBoxes(const Container& L, const std::array<double, 4>& inner, const std::vector<Item>& items, std::vector<Placed>& boxes)
{
    const size_t n = items.size();
    for (size_t i = 0; i < n; ++i)
        if (items[i].outOfFlow() && boxes[i].fade > 0) boxes[i] = { { inner[0], inner[1], items[i].size[0], items[i].size[1] }, 1 };
    Snapping sn{ L, inner, items, boxes };
    for (size_t i = 0; i < n; ++i) sn.done[i] = items[i].snaps.empty() || boxes[i].fade <= 0;
    for (bool progress = true; progress;) {
        progress = false;
        for (size_t i = 0; i < n; ++i) {
            if (sn.done[i] || !sn.ready(i)) continue;
            sn.solve(i);
            sn.done[i] = 1;
            progress = true;
        }
    }
}
}

}
