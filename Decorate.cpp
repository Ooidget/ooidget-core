#include "Decorate.h"
#include "Hash.h"
#include "RenderValues.h"
#include <algorithm>

namespace ooidget::decor {

using json = nlohmann::json;

namespace {
constexpr double kMostUnits = 1e5, kMostWeight = 1000;   // (a size or a block's room past this, or a weight, is no layout's)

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

// (a byte's offset in text as the function counts it: in UTF-16 units)
size_t unitsBefore(std::string_view text, size_t byte)
{
    const std::vector<uint32_t> at = unitBytes(std::string(text.substr(0, byte)));
    return at.size() - 1;
}

// (the spans of what was returned, their offsets as bytes within the text; one without a from, a to and a style: a problem)
std::vector<Span> spansOf(const json& list, const std::string& text, std::string& problem)
{
    std::vector<Span> spans;
    if (list.empty()) return spans;
    const std::vector<uint32_t> at = unitBytes(text);
    const auto byte = [&](const json& v) { return at[(size_t)std::clamp(v.get<double>(), 0.0, (double)(at.size() - 1))]; };
    for (const json& s : list) {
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

// (the segments of a text the spans lie over: cut at every span's ends, each cut's style the styles of the spans over it
// laid one on the other, in order)
std::vector<std::pair<uint32_t, json>> cutsOf(const std::vector<Span>& spans, uint32_t size)
{
    std::vector<uint32_t> at{ 0, size };
    for (const Span& s : spans) {
        at.push_back(s.from);
        at.push_back(s.to);
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());
    std::vector<std::pair<uint32_t, json>> cuts;
    for (size_t k = 1; k < at.size(); ++k) {
        json style = json::object();
        for (const Span& s : spans)
            if (s.from <= at[k - 1] && s.to >= at[k]) overlay(style, *s.style);
        cuts.emplace_back(at[k], std::move(style));
    }
    return cuts;
}
}

void Decorations::clear()
{
    entries_.clear();
    paragraphs_.clear();
    looks_.clear();
    panels_.clear();
    lookNumber_.clear();
    panelNumber_.clear();
    intern(json::object());
}

// (a style's look's number, one the same as another's the same look)
uint32_t Decorations::intern(const json& style)
{
    Look look = lookOf(style);
    const auto [it, added] = lookNumber_.try_emplace(look.key, (uint32_t)looks_.size());
    if (added) looks_.push_back(std::move(look));
    return it->second;
}

uint32_t Decorations::panelOf(const json& panel)
{
    if (!panel.is_object() || !panel.contains("color")) return 0;
    const auto [it, added] = panelNumber_.try_emplace(panel.dump(-1, ' ', false, json::error_handler_t::replace), (uint32_t)panels_.size() + 1);
    if (added) panels_.push_back({ panel["color"], numberAt(panel, "radius"), numberAt(panel, "pad") });
    return it->second;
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
    return spansOf(r.contains("spans") ? r["spans"] : none, text, problem_);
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
    for (const auto& [end, style] : cutsOf(spans, (uint32_t)text.size())) {
        const uint32_t look = intern(style);
        if (!out.segments.empty() && out.segments.back().look == look) out.segments.back().end = end;
        else out.segments.push_back({ end, look });
    }
    return out;
}

const std::vector<const Paragraph*>& Decorations::update(std::string_view text, std::optional<size_t> caret, const Decorate& ask)
{
    ++update_;
    problem_.clear();
    paragraphs_.clear();
    std::string state = "null";
    for (size_t from = 0;;) {
        const size_t nl = text.find('\n', from), end = nl == std::string_view::npos ? text.size() : nl;
        const std::string_view line = text.substr(from, end - from);
        const bool here = caret && *caret >= from && *caret <= end;
        const json at = here ? json(unitsBefore(line, *caret - from)) : json();
        key_.assign(here ? at.dump() : std::string()).append(1, '\n').append(state).append(1, '\n').append(line);   // (neither holds a line feed)
        auto it = entries_.find(key_);
        if (it == entries_.end()) {
            const std::string own(line);
            Paragraph made = read(own, ask(own, at, json::parse(state)));
            it = entries_.emplace(key_, Entry{ std::move(made) }).first;
        }
        it->second.used = update_;
        paragraphs_.push_back(&it->second.paragraph);
        state = it->second.paragraph.state;
        if (nl == std::string_view::npos) break;
        from = nl + 1;
    }
    std::erase_if(entries_, [&](const auto& e) { return e.second.used != update_; });
    return paragraphs_;
}

std::vector<typeset::Run> Decorations::runs(std::string_view text, const std::vector<typeset::Style>& looks) const
{
    std::vector<typeset::Run> runs;
    runs.reserve(paragraphs_.size() * 2);
    size_t from = 0;
    for (size_t i = 0; i < paragraphs_.size(); ++i) {
        const Paragraph& p = *paragraphs_[i];
        const size_t feed = i + 1 < paragraphs_.size() ? 1 : 0;
        size_t at = 0;
        for (const Segment& s : p.segments) {
            const size_t more = &s == &p.segments.back() ? feed : 0;
            runs.push_back({ text.substr(from + at, s.end - at + more), looks[s.look], s.look });
            at = s.end;
        }
        if (p.segments.empty() && feed) runs.push_back({ text.substr(from, 1), looks[0], 0 });
        from += at + feed;
    }
    return runs;
}

}
