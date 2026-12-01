#include "Decorate.h"
#include "Hash.h"
#include "RenderValues.h"
#include <algorithm>
#include <numeric>
#include <set>

namespace ooidget::decor {

using json = nlohmann::json;

namespace {
// (each UTF-16 unit's byte in text, and the text's size after them: a surrogate pair's second unit its first's)
std::vector<uint32_t> unitBytes(const std::string& text)
{
    std::vector<uint32_t> at;
    at.reserve(text.size() + 1);
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        const int n = render::utf8Sequence(text, i, cp);
        at.push_back((uint32_t)i);
        if (n >= 0 && cp > 0xFFFF) at.push_back((uint32_t)i);
        i += n < 0 ? 1 : (size_t)n + 1;
    }
    at.push_back((uint32_t)text.size());
    return at;
}
}

// (counted as unitBytes places them, with nothing allocated: asked for at every frame of an edit with a "place")
size_t unitsBefore(const std::string& text, size_t byte)
{
    size_t units = 0;
    for (size_t i = 0; i < std::min(byte, text.size()); ++units) {
        uint32_t cp = 0;
        const int n = render::utf8Sequence(text, i, cp);
        if (n >= 0 && cp > 0xFFFF) ++units;
        i += n < 0 ? 1 : (size_t)n + 1;
    }
    return units;
}

size_t byteAtUnit(const std::string& text, double units)
{
    const std::vector<uint32_t> at = unitBytes(text);
    return at[(size_t)std::clamp(units, 0.0, (double)(at.size() - 1))];
}

namespace {
constexpr double kMostUnits = 1e5, kMostWeight = 1000;   // (a size or a block's room past this, or a weight, is no layout's)

// (the spans of what was returned, their offsets as bytes within the text; one without a from, a to and a style, or more
// than a paragraph takes: a problem)
std::vector<Span> spansOf(const json& list, const std::string& text, std::string& problem)
{
    std::vector<Span> spans;
    if (list.empty()) return spans;
    const std::vector<uint32_t> at = unitBytes(text);
    const auto byte = [&](const json& v) { return at[(size_t)std::clamp(v.get<double>(), 0.0, (double)(at.size() - 1))]; };
    if (list.size() > kMostSpans) problem = "decorate: a paragraph takes " + std::to_string(kMostSpans) + " spans, not " + std::to_string(list.size());
    for (size_t k = 0; k < std::min(list.size(), kMostSpans); ++k) {
        const json& s = list[k];
        const bool whole = s.is_object() && s.contains("from") && s["from"].is_number() && s.contains("to") && s["to"].is_number() && s.contains("style") && s["style"].is_object();
        if (whole) spans.push_back({ byte(s["from"]), byte(s["to"]), &s["style"] });
        else problem = "decorate: a span is { from, to, style }, not " + s.dump(-1, ' ', false, json::error_handler_t::replace);
    }
    return spans;
}

// (a style's members laid over another's: a block's over the block's, member by member)
void overlay(json& under, const json& over)
{
    for (const auto& [k, v] : over.items())
        if (k != "block") under[k] = v;
        else if (v.is_object()) {   // (what is no object is no block: passed over)
            if (!under.contains(k)) under[k] = nlohmann::json::object();
            under[k].update(v);
        }
}

float numberAt(const json& o, const char* key)
{
    const auto it = o.find(key);
    return it != o.end() && it->is_number() ? (float)std::clamp(it->get<double>(), 0.0, kMostUnits) : 0.f;
}

// (a span's style member that is part of the text style, its value of the kind it takes)
bool textMember(const std::string& k, const json& v)
{
    if (k == "font" || k == "color") return v.is_string();
    if (k == "weight") return v.is_number() && v.get<double>() >= 1 && v.get<double>() <= kMostWeight;
    if (k == "size") return v.is_number() && v.get<double>() > 0 && v.get<double>() <= kMostUnits;
    return k == "italic" && v.is_boolean();
}

// (the look of a style's members: the text style's, a background and its radius, hidden)
Look lookOf(const json& style)
{
    Look look;
    for (const auto& [k, v] : style.items())
        if (textMember(k, v)) look.style[k] = v;
    if (const auto b = style.find("background"); b != style.end() && b->is_string()) look.background = *b;
    if (const auto h = style.find("hidden"); h != style.end() && h->is_boolean()) look.hidden = h->get<bool>();
    look.radius = look.background.is_null() ? 0 : numberAt(style, "radius");
    look.key = json::array({ look.style, look.background, look.radius, look.hidden }).dump(-1, ' ', false, json::error_handler_t::replace);
    return look;
}

// (a box as a name and its error's colour; no name, or an empty one: none)
BoxName boxName(const json& of, const char* name, const char* error)
{
    BoxName box;
    if (const auto n = of.find(name); n != of.end() && n->is_string()) box.name = n->get<std::string>();
    if (const auto e = of.find(error); e != of.end() && e->is_string() && !box.name.empty()) box.error = *e;
    return box;
}

// (the spans over one place after another: those begun at or before it and not ended, in the array's order - found by
// the spans' starts and ends in turn, not by asking each span at each place)
class Over {
public:
    explicit Over(const std::vector<Span>& spans) : spans_(spans), starts_(spans.size()), ends_(spans.size())
    {
        std::iota(starts_.begin(), starts_.end(), size_t{ 0 });
        ends_ = starts_;
        std::sort(starts_.begin(), starts_.end(), [&](size_t a, size_t b) { return spans[a].from < spans[b].from; });
        std::sort(ends_.begin(), ends_.end(), [&](size_t a, size_t b) { return spans[a].to < spans[b].to; });
    }
    // the spans over the stretch from byte `at` to the next place any begins or ends; asked in order
    const std::set<size_t>& from(uint32_t at)
    {
        for (; begun_ < starts_.size() && spans_[starts_[begun_]].from <= at; ++begun_)
            if (spans_[starts_[begun_]].to > at) on_.insert(starts_[begun_]);
        for (; ended_ < ends_.size() && spans_[ends_[ended_]].to <= at; ++ended_) on_.erase(ends_[ended_]);
        return on_;
    }

private:
    const std::vector<Span>& spans_;
    std::vector<size_t> starts_, ends_;
    size_t begun_ = 0, ended_ = 0;
    std::set<size_t> on_;
};

// (a stretch of a text the spans lie over, to byte `end`: its style, and the box span it is in, 0: none)
struct Cut {
    uint32_t end = 0, box = 0;
    json style;
};

// (the last of the spans over a place - from `first` of those on it - that names a box, numbered from 1; none: 0)
uint32_t boxOver(const std::vector<bool>& named, std::set<size_t>::const_iterator first, const std::set<size_t>& on)
{
    for (auto it = on.end(); it != first;)
        if (named[*--it]) return (uint32_t)*it + 1;
    return 0;
}

// (a box span another lies over, in whole or part, has no box: its cuts are not the whole of it)
void dropOverlaid(std::vector<Cut>& cuts, const std::vector<Span>& spans)
{
    std::vector<uint32_t> covered(spans.size(), 0);
    uint32_t from = 0;
    for (const Cut& c : cuts) {
        if (c.box) covered[c.box - 1] += c.end - from;
        from = c.end;
    }
    for (Cut& c : cuts)
        if (c.box && covered[c.box - 1] != spans[c.box - 1].to - spans[c.box - 1].from) c.box = 0;
}

// (the cuts of a text the spans lie over: at every span's ends, each cut's style the styles of the spans over it - the
// last kMostOverlap of them, more a problem - laid one on the other, in order; each told the box span it is in)
std::vector<Cut> cutsOf(const std::vector<Span>& spans, uint32_t size, std::string& problem)
{
    std::vector<uint32_t> at{ 0, size };
    std::vector<bool> named;
    named.reserve(spans.size());
    for (const Span& s : spans) {
        at.push_back(s.from);
        at.push_back(s.to);
        named.push_back(!boxName(*s.style, "box", "boxError").name.empty());
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());
    std::vector<Cut> cuts;
    Over over(spans);
    for (size_t k = 1; k < at.size(); ++k) {
        const std::set<size_t>& on = over.from(at[k - 1]);
        auto first = on.begin();
        if (on.size() > kMostOverlap) {
            problem = "decorate: more than " + std::to_string(kMostOverlap) + " spans over one another";
            first = std::prev(on.end(), (std::ptrdiff_t)kMostOverlap);
        }
        json style = json::object();
        for (auto it = first; it != on.end(); ++it) overlay(style, *spans[*it].style);
        cuts.push_back({ at[k], boxOver(named, first, on), std::move(style) });
    }
    dropOverlaid(cuts, spans);
    return cuts;
}
}

namespace {
// (a host's box as its patch gives it: no size unless its three sides are numbers of 0 or more, not all flat; without a
// viewBox, its drawing's units its ems from its start on the baseline)
std::shared_ptr<const HostBox> hostBox(const json& v)
{
    auto box = std::make_shared<HostBox>();
    const auto side = [&](const char* key) {
        const auto s = v.find(key);
        const double d = s != v.end() && s->is_number() ? s->get<double>() : -1;
        return std::isfinite(d) && d >= 0 ? (float)std::min(d, kMostEms) : -1.f;
    };
    const float width = side("width"), ascent = side("ascent"), descent = side("descent");
    if (width >= 0 && ascent >= 0 && descent >= 0 && ascent + descent > 0) *box = { width, ascent, descent, false, false, {} };
    const auto flagged = [&](const char* key) { return v.contains(key) && v[key].is_boolean() && v[key].get<bool>(); };
    box->center = flagged("center");
    box->error = flagged("error");
    if (const auto least = v.find("minScale"); least != v.end() && least->is_number()) box->minScale = (float)std::clamp(least->get<double>(), 0.0, 1.0);
    box->given = v;
    if (!box->given.contains("viewBox") && box->width > 0) box->given["viewBox"] = { 0, -box->ascent, box->width, box->ascent + box->descent };
    return box;
}
}

bool HostBoxes::merge(const json& patch)
{
    if (!patch.is_object()) return true;
    bool all = true;
    for (const auto& [name, v] : patch.items()) {
        if (v.is_null()) {
            if (boxes_.erase(name)) ++version_;
            continue;
        }
        if (!v.is_object()) continue;
        const auto held = boxes_.find(name);
        if (held == boxes_.end() && boxes_.size() >= kMostBoxes) {
            all = false;
            continue;
        }
        auto box = hostBox(v);
        if (held != boxes_.end() && held->second->given == box->given) continue;   // (the same again: nothing changed)
        boxes_[name] = std::move(box);
        ++version_;
    }
    return all;
}

std::shared_ptr<const HostBox> HostBoxes::find(const std::string& name) const
{
    const auto it = boxes_.find(name);
    return it == boxes_.end() ? nullptr : it->second;
}

struct Decorations::Pass {
    const Decorate& call;
    std::optional<size_t> caret;   // (in the paragraph at hand's bytes, when it is in it)
    std::string state = "null";
    int stateAsks = kStateAsks;
    bool stopped = false;
    bool within = false;   // (the paragraph at hand watches the block the caret is in)
};

void Decorations::clear()
{
    entries_.clear();
    paragraphs_.clear();
    plain_.clear();
    looks_.clear();
    panels_.clear();
    lookNumber_.clear();
    panelNumber_.clear();
    pending_ = false;
    intern(json::object());
}

// (a style's look's number, one the same as another's the same look; past the most kept, the plain one, a problem)
uint32_t Decorations::intern(const json& style)
{
    Look look = lookOf(style);
    if (const auto it = lookNumber_.find(look.key); it != lookNumber_.end()) return it->second;
    if (looks_.size() >= kMostLooks) {
        problem_ = "decorate: more than " + std::to_string(kMostLooks) + " looks";
        return 0;
    }
    lookNumber_.emplace(look.key, (uint32_t)looks_.size());
    looks_.push_back(std::move(look));
    return (uint32_t)looks_.size() - 1;
}

uint32_t Decorations::panelOf(const json& panel)
{
    if (!panel.is_object() || !panel.contains("color")) return 0;
    const std::string key = panel.dump(-1, ' ', false, json::error_handler_t::replace);
    if (const auto it = panelNumber_.find(key); it != panelNumber_.end()) return it->second;
    if (panels_.size() >= kMostPanels) {
        problem_ = "decorate: more than " + std::to_string(kMostPanels) + " panels";
        return 0;
    }
    panels_.push_back({ panel["color"], numberAt(panel, "radius"), numberAt(panel, "pad") });
    return panelNumber_[key] = (uint32_t)panels_.size();
}

namespace {
// (the looks and panels still used given numbers in a row, in their order, the others dropped: old number -> new)
template <class T> std::vector<uint32_t> keepUsed(std::vector<T>& all, const std::vector<bool>& used)
{
    std::vector<uint32_t> to(all.size(), 0);
    std::vector<T> kept;
    for (size_t k = 0; k < all.size(); ++k) {
        if (!used[k]) continue;
        to[k] = (uint32_t)kept.size();
        kept.push_back(std::move(all[k]));
    }
    all = std::move(kept);
    return to;
}
}

// (which looks and panels the paragraphs kept use - the plain look always)
void Decorations::markUsed(std::vector<bool>& looks, std::vector<bool>& panels) const
{
    looks[0] = true;
    for (const auto& [key, variants] : entries_)
        for (const auto& v : variants) {
            for (const Segment& s : v->paragraph.segments) looks[s.look] = true;
            looks[v->paragraph.empty] = true;
            if (v->paragraph.block.panel) panels[v->paragraph.block.panel - 1] = true;
        }
}

// (the paragraphs kept, and the tables' numbers by key, given the looks' and panels' new numbers)
void Decorations::renumber(const std::vector<uint32_t>& look, const std::vector<uint32_t>& panel, const std::vector<bool>& panels)
{
    for (auto& [key, variants] : entries_)
        for (auto& v : variants) {
            for (Segment& s : v->paragraph.segments) s.look = look[s.look];
            v->paragraph.empty = look[v->paragraph.empty];
            if (uint32_t& p = v->paragraph.block.panel) p = panel[p - 1] + 1;
        }
    lookNumber_.clear();
    for (size_t k = 0; k < looks_.size(); ++k) lookNumber_.emplace(looks_[k].key, (uint32_t)k);
    std::unordered_map<std::string, uint32_t> numbers;
    for (const auto& [key, number] : panelNumber_)
        if (panels[number - 1]) numbers.emplace(key, panel[number - 1] + 1);
    panelNumber_ = std::move(numbers);
}

// The looks and panels no paragraph kept uses dropped, once they are most of a table that has grown: a function whose
// styles follow the text (a colour typed) leaves one behind at every change. Numbers change: the next layout measures
// what moved to another number
void Decorations::compact()
{
    constexpr size_t kSlack = 64;
    if (looks_.size() <= kSlack && panels_.size() <= kSlack) return;
    std::vector<bool> looks(looks_.size(), false), panels(panels_.size(), false);
    markUsed(looks, panels);
    const auto count = [](const std::vector<bool>& used) { return (size_t)std::count(used.begin(), used.end(), true); };
    if (looks_.size() <= kSlack + 2 * count(looks) && panels_.size() <= kSlack + 2 * count(panels)) return;
    const std::vector<uint32_t> look = keepUsed(looks_, looks), panel = keepUsed(panels_, panels);
    renumber(look, panel, panels);
}

// (the spans of what the function returned - spans, or { spans, state } -, its state into the paragraph; anything else a
// problem. `r` holds what they point into)
std::vector<Span> Decorations::returnedSpans(const json& r, const std::string& text, Paragraph& out)
{
    static const json none = json::array();
    if (r.is_array()) return spansOf(r, text, problem_);
    if (!r.is_object() || (r.contains("spans") && !r["spans"].is_array())) {
        problem_ = "decorate: returns spans, or { spans, state }";
        return {};
    }
    if (r.contains("state")) out.state = r["state"].dump(-1, ' ', false, json::error_handler_t::replace);
    out.fold = foldOf(r);
    const auto flagged = [&](const char* key) { return r.contains(key) && r[key].is_boolean() && r[key].get<bool>(); };
    out.joins = flagged("joins");
    out.watches = flagged("watches");
    return spansOf(r.contains("spans") ? r["spans"] : none, text, problem_);
}

// (what was returned's "fold": { lines, box, error }; none, or one that is no fold - a problem -: no fold)
Fold Decorations::foldOf(const json& returned)
{
    const auto it = returned.find("fold");
    if (it == returned.end()) return {};
    const json& f = *it;
    const bool whole = f.is_object() && f.contains("lines") && f["lines"].is_number() && f["lines"].get<double>() >= 0 && f.contains("box") && f["box"].is_string();
    if (!whole) {
        problem_ = "decorate: a fold is { lines, box }, not " + f.dump(-1, ' ', false, json::error_handler_t::replace);
        return {};
    }
    const auto from = f.find("from");
    const double unit = from != f.end() && from->is_number() ? std::clamp(from->get<double>(), 0.0, kMostUnits) : 0;
    return { (uint32_t)std::min(f["lines"].get<double>(), kMostUnits), (uint32_t)unit, boxName(f, "box", "error") };
}

// (a paragraph's segments, and its boxes: a box span's cuts share its box - but one hidden at its start has none -,
// cuts of one look and no box are one segment)
void Decorations::readSegments(const std::string& text, const std::vector<Span>& spans, Paragraph& out)
{
    uint32_t span = 0, box = 0;   // (the box span of the cut before, and its box's number: 0, none)
    for (const Cut& cut : cutsOf(spans, (uint32_t)text.size(), problem_)) {
        const uint32_t look = intern(cut.style);
        if (cut.box != span) {
            span = cut.box;
            box = 0;
            if (span && !looks_[look].hidden) {
                out.boxes.push_back(boxName(*spans[span - 1].style, "box", "boxError"));
                box = (uint32_t)out.boxes.size();
            }
        }
        if (!out.segments.empty() && out.segments.back().look == look && out.segments.back().box == box) out.segments.back().end = cut.end;
        else out.segments.push_back({ cut.end, look, box });
    }
}

// What the function returned for a paragraph as its segments, block and state: every span's block laid on the block, an
// empty paragraph's line in the look of all its spans
Paragraph Decorations::read(const std::string& text, const std::string& returned)
{
    Paragraph out;
    if (returned.empty()) {   // (nothing returned, or the call failed: plain)
        if (!text.empty()) out.segments.push_back({ (uint32_t)text.size(), 0 });
        return out;
    }
    const json r = json::parse(returned, nullptr, false);
    const std::vector<Span> spans = returnedSpans(r, text, out);
    json block = json::object(), whole = json::object();
    for (const Span& s : spans) {
        if (const auto b = s.style->find("block"); b != s.style->end() && b->is_object()) block.update(*b);
        overlay(whole, *s.style);
    }
    out.block = { numberAt(block, "indent"), numberAt(block, "before"), numberAt(block, "after"), panelOf(block.value("panel", json())) };
    if (text.empty()) out.empty = intern(whole);
    readSegments(text, spans, out);
    return out;
}

// (a paragraph left plain, handing on the state it got: this update's alone)
const Paragraph& Decorations::plain(size_t size, const std::string& state)
{
    auto p = std::make_unique<Paragraph>();
    if (size) p->segments.push_back({ (uint32_t)size, 0 });
    p->state = state;
    plain_.push_back(std::move(p));
    return *plain_.back();
}

// (the function asked for a paragraph under the pass's state, its answer kept - a failed one too, plain, handing on the
// state it got: not asked again until something of it changes)
const Paragraph& Decorations::ask(Variants& variants, std::string_view line, Pass& pass)
{
    const std::string own(line);
    const json at = pass.caret ? json(unitsBefore(own, *pass.caret)) : json();
    const Answer answer = pass.call(own, at, json::parse(pass.state), pass.within);
    pass.stopped = answer.overBudget;
    auto v = std::make_unique<Variant>(Variant{ pass.state, read(own, answer.returned), update_ });
    if (answer.returned.empty()) v->paragraph.state = pass.state;
    variants.push_back(std::move(v));
    return variants.back()->paragraph;
}

// (a paragraph as decorated under the pass's state: kept; else asked; else - the asks used up, or a call out of its
// budget before it - as it was last decorated, or plain)
const Paragraph& Decorations::decorated(std::string_view line, Pass& pass)
{
    key_.assign(pass.within ? "w" : "").append(pass.caret ? std::to_string(*pass.caret) : std::string()).append(1, '\n').append(line);   // (neither holds a line feed)
    Variants& variants = entries_[key_];
    Variant* last = nullptr;
    for (const auto& v : variants) {
        if (v->state == pass.state) {
            v->used = update_;
            return v->paragraph;
        }
        if (!last || v->used > last->used) last = v.get();
    }
    if (!pass.stopped) {
        if (!last) return ask(variants, line, pass);
        if (pass.stateAsks > 0) {
            --pass.stateAsks;
            return ask(variants, line, pass);
        }
        pending_ = true;
    } else pending_ = true;   // (a call before it ran out of its budget: another update goes on, one such call an update)
    if (!last) return plain(line.size(), pass.state);
    last->used = update_;
    return stale(last->paragraph);
}

// (a decoration kept from another state, as it is shown until asked again: without its boxes and fold, whose names - and
// whose paragraphs - that state gave; this update's alone)
const Paragraph& Decorations::stale(const Paragraph& kept)
{
    if (kept.boxes.empty() && kept.fold.box.name.empty()) return kept;
    auto p = std::make_unique<Paragraph>(kept);
    p->boxes.clear();
    p->fold = {};
    for (Segment& s : p->segments) s.box = 0;
    plain_.push_back(std::move(p));
    return *plain_.back();
}

// (what this update did not have goes: a text no longer there, and of a paragraph's other states all but the last)
void Decorations::prune()
{
    std::erase_if(entries_, [&](auto& entry) {
        Variants& variants = entry.second;
        if (std::none_of(variants.begin(), variants.end(), [&](const auto& v) { return v->used == update_; })) return true;
        uint64_t before = 0;
        for (const auto& v : variants)
            if (v->used != update_) before = std::max(before, v->used);
        std::erase_if(variants, [&](const auto& v) { return v->used != update_ && v->used != before; });
        return false;
    });
}

const std::vector<const Paragraph*>& Decorations::update(std::string_view text, std::optional<size_t> caret, const Decorate& call)
{
    compact();
    ++update_;
    problem_.clear();
    paragraphs_.clear();
    plain_.clear();
    pending_ = false;
    Pass pass{ call, std::nullopt };
    std::vector<size_t> starts;   // (each paragraph's first byte)
    for (size_t from = 0;;) {
        const size_t nl = text.find('\n', from), end = nl == std::string_view::npos ? text.size() : nl;
        pass.caret = caret && *caret >= from && *caret <= end ? std::optional<size_t>(*caret - from) : std::nullopt;
        const Paragraph& p = decorated(text.substr(from, end - from), pass);
        starts.push_back(from);
        paragraphs_.push_back(&p);
        pass.state = p.state;
        if (nl == std::string_view::npos) break;
        from = nl + 1;
    }
    watched(text, starts, caret, pass);
    prune();
    return paragraphs_;
}

void Decorations::watched(std::string_view text, const std::vector<size_t>& starts, std::optional<size_t> caret, Pass& pass)
{
    if (!caret) return;
    size_t first = (size_t)(std::upper_bound(starts.begin(), starts.end(), *caret) - starts.begin()) - 1, end = first + 1;
    while (first > 0 && paragraphs_[first]->joins) --first;
    while (end < paragraphs_.size() && paragraphs_[end]->joins) ++end;
    pass.within = true;
    for (size_t i = first; i < end; ++i) {
        if (!paragraphs_[i]->watches) continue;
        const size_t from = starts[i], to = i + 1 < starts.size() ? starts[i + 1] - 1 : text.size();
        pass.caret = *caret >= from && *caret <= to ? std::optional<size_t>(*caret - from) : std::nullopt;
        pass.state = i ? paragraphs_[i - 1]->state : "null";
        paragraphs_[i] = &decorated(text.substr(from, to - from), pass);
    }
}

namespace {
// (each fold taken, by its first paragraph: asked of each that reaches neither before the text nor into a fold before
// it; `starts`: each paragraph's first byte, and past the last one's line feed)
std::vector<Stretch> takenFolds(std::string_view text, const std::vector<const Paragraph*>& paragraphs, const std::vector<size_t>& starts, const Decorations::Shown& shown)
{
    std::vector<Stretch> taken(paragraphs.size());
    size_t free = 0;   // (the first paragraph no fold before reaches)
    for (size_t i = 0; i < paragraphs.size(); ++i) {
        const Fold& f = paragraphs[i]->fold;
        if (f.box.name.empty() || f.lines > i - std::min(i, free)) continue;
        const size_t first = i - f.lines;
        free = i + 1;
        size_t from = starts[first];
        if (f.from) from += byteAtUnit(std::string(text.substr(from, starts[first + 1] - 1 - from)), f.from);
        Stretch s{ first, i, from, starts[i + 1] - 1, 0, &f.box };
        s.fold = true;
        s.start = starts[first];
        s.run = shown(s);
        if (s.run) taken[first] = s;
    }
    return taken;
}

// (paragraph i's stretches, from its first byte: its segments, those of a box one stretch when it is shown)
void segmentStretches(const Paragraph& p, size_t i, size_t from, const Decorations::Shown& shown, std::vector<Stretch>& out)
{
    for (size_t k = 0, at = from; k < p.segments.size();) {
        const Segment& s = p.segments[k];
        size_t end = k + 1;
        while (s.box && end < p.segments.size() && p.segments[end].box == s.box) ++end;
        const BoxName* box = s.box ? &p.boxes[s.box - 1] : nullptr;
        Stretch whole{ i, i, at, from + p.segments[end - 1].end, s.look, box };
        if (box) whole.run = shown(whole);
        if (whole.run) out.push_back(whole);
        else
            for (size_t j = k, begin = at; j < end; begin = from + p.segments[j++].end) out.push_back({ i, i, begin, from + p.segments[j].end, p.segments[j].look, box });
        at = whole.to;
        k = end;
    }
}

// (what a taken fold leaves of its first paragraph: its stretches up to the fold; a box the fold cuts into, or past it,
// is not asked for - left as text, each of its parts in its own look)
void leadStretches(const Paragraph& p, const Stretch& fold, const Decorations::Shown& shown, std::vector<Stretch>& out)
{
    const size_t before = out.size();
    segmentStretches(p, fold.first, fold.start, [&](const Stretch& s) { return s.to > fold.from ? 0u : shown(s); }, out);
    while (out.size() > before && out.back().from >= fold.from) out.pop_back();
    if (out.size() > before) out.back().to = std::min(out.back().to, fold.from);
}
}

std::vector<Stretch> Decorations::stretches(std::string_view text, const Shown& shown) const
{
    const size_t n = paragraphs_.size();
    std::vector<size_t> starts{ 0 };   // (each paragraph's first byte, and past the last one's line feed)
    for (size_t at = 0; starts.size() <= n; at = starts.back()) starts.push_back(std::min(text.find('\n', at), text.size()) + 1);
    const std::vector<Stretch> folds = takenFolds(text, paragraphs_, starts, shown);
    std::vector<Stretch> out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        bool joins = false;   // (a line feed goes with the segment before it - not a box's, which it would be part of)
        if (folds[i].run) {
            if (folds[i].from > folds[i].start) leadStretches(*paragraphs_[i], folds[i], shown, out);
            out.push_back(folds[i]);
            i = folds[i].last;
        } else {
            segmentStretches(*paragraphs_[i], i, starts[i], shown, out);
            joins = !paragraphs_[i]->segments.empty() && !paragraphs_[i]->segments.back().box;
        }
        if (i + 1 >= n) continue;
        if (joins) ++out.back().to;
        else out.push_back({ i, i, starts[i + 1] - 1, starts[i + 1] });
    }
    return out;
}

}
