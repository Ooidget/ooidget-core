#pragma once
// A component's SVG (its `svg`, `svgExpr` and `defs`), held to the spec's subset (effects.md, "SVG subset") before
// anything reads or draws it: a component is data from anywhere, and on the web its markup becomes the page's. What the
// subset leaves out is ignored. An allowlist, read strictly and written again, so that no reader - an HTML parser, an XML
// one, a renderer's own - finds anything in the result that was not checked here:
//   - elements: those listed, with their content; any other with everything inside it. Comments, CDATA, declarations
//     and processing instructions go.
//   - attributes: no event handlers (on...), no other namespace than xlink:href and xml:space; href only within the
//     document (#id), or a raster picture's data: URL on <image>; no value that could load anything from outside it.
//   - text: kept, "<", ">" and a bare "&" escaped; every element closed.
#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ooidget {

namespace svgsubset {

// the spec's elements; and svg (a nested viewport), title, desc, image (data: only) and feDropShadow, which draw nothing
// from outside the document and which components use
inline constexpr std::array<std::string_view, 31> kElements{ "g",        "path",        "rect",    "circle",      "ellipse",        "line",           "polyline",
                                                             "polygon",  "text",        "tspan",   "defs",        "linearGradient", "radialGradient", "stop",
                                                             "clipPath", "mask",        "pattern", "use",         "filter",         "feGaussianBlur", "feOffset",
                                                             "feFlood",  "feComposite", "feMerge", "feMergeNode", "feColorMatrix",  "feBlend",        "feDropShadow",
                                                             "svg",      "title",       "desc" };
// HTML's void elements, written with no end tag: left open, one holds nothing - taken for a container, it would take
// everything after it with it
inline constexpr std::array<std::string_view, 13> kVoidElements{ "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source", "track", "wbr" };
inline constexpr size_t kDepthLimit = 128;   // (elements inside one another: a renderer's reading recurses once each)
inline constexpr size_t kAttributeLimit = 128;   // (a tag's attributes kept: each is looked for among those before it)

inline bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
// whether a byte is written at all: no control but the spaces
inline bool written(char c) { return (unsigned char)c >= 0x20 || space(c); }
inline bool nameStart(char c) { return std::isalpha((unsigned char)c) || c == '_' || c == ':'; }
inline bool nameChar(char c) { return nameStart(c) || std::isdigit((unsigned char)c) || c == '-' || c == '.'; }
inline char low(char c) { return (char)std::tolower((unsigned char)c); }
// whether s starts with, or is, a lower-case word, in any case
inline bool startsLow(std::string_view s, std::string_view word)
{
    return s.size() >= word.size() && std::equal(word.begin(), word.end(), s.begin(), [](char w, char c) { return w == low(c); });
}
inline bool isLow(std::string_view s, std::string_view word) { return s.size() == word.size() && startsLow(s, word); }
inline bool voidElement(std::string_view element)
{
    return std::any_of(kVoidElements.begin(), kVoidElements.end(), [&](std::string_view v) { return isLow(element, v); });
}

// the code of a numeric reference's digits at s[k...] ("&#" taken, then "x" for hex): { where they end, the code };
// { k, 0 } with no digit
inline std::pair<size_t, unsigned> digits(std::string_view s, size_t k, bool hex)
{
    unsigned code = 0;
    for (; k < s.size() && (hex ? std::isxdigit((unsigned char)s[k]) : std::isdigit((unsigned char)s[k])); ++k) {
        const int d = std::isdigit((unsigned char)s[k]) ? s[k] - '0' : low(s[k]) - 'a' + 10;
        code = std::min(code * (hex ? 16u : 10u) + (unsigned)d, 0x110000u);
    }
    return { k, code };
}
// whether XML has a character of this code
inline bool xmlCharacter(unsigned c) { return c == '\t' || c == '\n' || c == '\r' || (c >= 0x20 && c < 0xd800) || (c >= 0xe000 && c < 0xfffe) || (c >= 0x10000 && c <= 0x10ffff); }
// the character reference at s[i] (its "&"): its length and code point, for the forms every reader takes alike - the five
// XML names and numbers, each ended by ";". Length 0 for anything else, whose "&" is then text
inline std::pair<size_t, unsigned> reference(std::string_view s, size_t i)
{
    static constexpr std::array<std::pair<std::string_view, char>, 5> named{ { { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&quot;", '"' }, { "&apos;", '\'' } } };
    for (const auto& [name, c] : named)
        if (s.compare(i, name.size(), name) == 0) return { name.size(), (unsigned char)c };
    if (s.compare(i, 2, "&#") != 0) return { 0, 0 };
    const bool hex = i + 2 < s.size() && s[i + 2] == 'x';
    const size_t from = i + (hex ? 3 : 2);
    const auto [end, code] = digits(s, from, hex);
    if (end == from || end >= s.size() || s[end] != ';' || !xmlCharacter(code)) return { 0, 0 };
    return { end + 1 - i, code };
}
// a value as its reader will have it, in lower case, into o: references resolved (a character past ASCII, which spells
// none of what is looked for, as one byte that matches nothing)
inline void readInto(std::string& o, std::string_view s)
{
    o.clear();
    for (size_t i = 0; i < s.size();) {
        const auto [n, code] = s[i] == '&' ? reference(s, i) : std::pair<size_t, unsigned>{ 0, 0 };
        if (n) o += code < 128 ? low((char)code) : '\x01';
        else if (written(s[i])) o += low(s[i]);
        i += n ? n : 1;
    }
}
// s appended as markup text or an attribute's value: its references kept, what would start markup or end a value escaped
inline void escape(std::string& out, std::string_view s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c == '&' && !reference(s, i).first) out += "&amp;";
        else if (written(c)) out += c;
    }
}

// whether every url(...) in a value (lower case) is a reference within the document
inline bool localUrls(std::string_view v)
{
    for (size_t at = v.find("url("); at != std::string_view::npos; at = v.find("url(", at + 4)) {
        size_t k = at + 4;
        while (k < v.size() && (space(v[k]) || v[k] == '"' || v[k] == '\'')) ++k;
        if (k >= v.size() || v[k] != '#') return false;
    }
    return true;
}
inline bool rasterData(std::string_view v)
{
    for (const std::string_view kind : { "data:image/png", "data:image/jpeg", "data:image/webp", "data:image/gif" })
        if (v.substr(0, kind.size()) == kind) return true;
    return false;
}
// whether an attribute of this name may be there at all: no event handler, nothing that loads, no other namespace
inline bool allowedName(std::string_view n)
{
    if (startsLow(n, "on") || startsLow(n, "data-") || isLow(n, "src")) return false;
    return n.find(':') == std::string_view::npos || isLow(n, "xlink:href") || isLow(n, "xml:space") || isLow(n, "xmlns:xlink");
}
// whether a value (as read) loads nothing from outside the document
inline bool staysInside(std::string_view v)
{
    // (CSS: an escape could spell any of these)
    for (const std::string_view loads : { "\\", "@import", "image-set(", "image(", "cross-fade(", "src(", "javascript:", "expression(" })
        if (v.find(loads) != std::string_view::npos) return false;
    return localUrls(v);
}
// whether an element's attribute stays, its value as read (readInto)
inline bool keeps(std::string_view element, std::string_view name, std::string_view v)
{
    if (!allowedName(name)) return false;
    if (isLow(name, "href") || isLow(name, "xlink:href")) return (!v.empty() && v[0] == '#') || (element == "image" && rasterData(v));
    if (isLow(name, "xmlns") || isLow(name, "xmlns:xlink")) return v.substr(0, 18) == "http://www.w3.org/";
    return staysInside(v);
}

class Filter {
public:
    explicit Filter(std::string_view in) : in_(in) { out_.reserve(in.size()); }

    std::string run()
    {
        while (at_ < in_.size()) {
            const size_t lt = in_.find('<', at_);
            text(in_.substr(at_, lt == std::string_view::npos ? std::string_view::npos : lt - at_));
            if (lt == std::string_view::npos) break;
            at_ = lt;
            markup();
        }
        while (!open_.empty()) close();
        return std::move(out_);
    }

private:
    struct Element {
        std::string_view name;   // (in in_)
        bool kept;
    };
    bool dropping() const { return !open_.empty() && !open_.back().kept; }
    void text(std::string_view s)
    {
        if (!dropping()) escape(out_, s);
    }
    // past the next `end` from at_, or to the end of the input
    void skipPast(std::string_view end)
    {
        const size_t found = in_.find(end, at_);
        at_ = found == std::string_view::npos ? in_.size() : found + end.size();
    }
    // what starts at a "<": a comment, a declaration, a tag, or text
    void markup()
    {
        const char next = at_ + 1 < in_.size() ? in_[at_ + 1] : '\0';
        if (in_.compare(at_, 4, "<!--") == 0) skipPast("-->");
        else if (in_.compare(at_, 9, "<![CDATA[") == 0) skipPast("]]>");
        else if (next == '!' || next == '?') skipPast(">");
        else if (next == '/') endTag();
        else if (nameStart(next)) startTag();
        else {
            text("<");
            ++at_;
        }
    }
    std::string_view name()
    {
        const size_t from = at_;
        while (at_ < in_.size() && nameChar(in_[at_])) ++at_;
        return in_.substr(from, at_ - from);
    }
    void skipSpace()
    {
        while (at_ < in_.size() && (space(in_[at_]) || (in_[at_] == '/' && !(at_ + 1 < in_.size() && in_[at_ + 1] == '>')))) ++at_;
    }
    // the innermost open element of this name closed, with every one opened inside it; none open: the tag is dropped
    void endTag()
    {
        at_ += 2;
        const std::string_view closing = name();
        skipPast(">");
        const auto it = std::find_if(open_.rbegin(), open_.rend(), [&](const Element& e) { return e.name == closing; });
        if (it == open_.rend()) return;
        for (size_t n = (size_t)(it - open_.rbegin()) + 1; n > 0; --n) close();
    }
    void close()
    {
        if (open_.back().kept) {
            out_ += "</";
            out_ += open_.back().name;
            out_ += '>';
        }
        open_.pop_back();
    }
    // an attribute's value at at_ ("=" taken): quoted, or up to a space or the tag's end
    std::string_view value()
    {
        while (at_ < in_.size() && space(in_[at_])) ++at_;
        if (at_ >= in_.size()) return {};
        const char q = in_[at_];
        if (q == '"' || q == '\'') {
            const size_t from = ++at_, end = in_.find(q, from);
            at_ = end == std::string_view::npos ? in_.size() : end + 1;
            return end == std::string_view::npos ? std::string_view() : in_.substr(from, end - from);
        }
        const size_t from = at_;
        while (at_ < in_.size() && !space(in_[at_]) && in_[at_] != '>') ++at_;
        return in_.substr(from, at_ - from);
    }
    // one attribute at at_, written to the output when it stays
    void attribute(std::string_view element)
    {
        const std::string_view key = name();
        while (at_ < in_.size() && space(in_[at_])) ++at_;
        std::string_view v;
        if (at_ < in_.size() && in_[at_] == '=') {
            ++at_;
            v = value();
        }
        readInto(read_, v);
        if (seen_.size() >= kAttributeLimit || std::find(seen_.begin(), seen_.end(), key) != seen_.end() || !keeps(element, key, read_)) return;
        seen_.push_back(key);
        out_ += ' ';
        out_ += key;
        out_ += "=\"";
        escape(out_, v);
        out_ += '"';
    }
    // a tag's attributes up to its end; true when its ">" is there, self then whether it closes itself
    bool attributes(std::string_view element, bool& self)
    {
        seen_.clear();
        for (skipSpace(); at_ < in_.size(); skipSpace()) {
            if (in_[at_] == '>' || in_[at_] == '/') {
                self = in_[at_] == '/';
                at_ += self ? 2 : 1;
                return true;
            }
            if (nameStart(in_[at_])) attribute(element);
            else ++at_;
        }
        return false;
    }
    // a tag written as it is read, and taken back unless its element stays
    void startTag()
    {
        ++at_;
        const std::string_view element = name();
        const size_t mark = out_.size();
        out_ += '<';
        out_ += element;
        bool self = false;
        if (!attributes(element, self)) {
            out_.resize(mark);
            return;
        }
        const bool listed = std::find(kElements.begin(), kElements.end(), element) != kElements.end();
        // (a picture is kept only for the data: URL it holds)
        const bool picture = element == "image" && std::any_of(seen_.begin(), seen_.end(), [](std::string_view k) { return isLow(k, "href") || isLow(k, "xlink:href"); });
        const bool kept = !dropping() && (listed || picture);
        if (kept) out_ += self ? "/>" : ">";
        else out_.resize(mark);
        if (self || (!listed && voidElement(element))) return;
        if (open_.size() < kDepthLimit) {
            open_.push_back({ element, kept });
            return;
        }
        // (nested past the limit: nothing more is read, so that an end tag's search stays short)
        if (kept) out_.resize(mark);
        at_ = in_.size();
    }

    std::string_view in_;
    size_t at_ = 0;
    std::string out_;
    std::vector<Element> open_;
    std::vector<std::string_view> seen_;   // (the tag's attributes so far)
    std::string read_;   // (an attribute's value as read: one buffer for all)
};

}

// markup held to the spec's SVG subset
inline std::string svgSubset(std::string_view markup) { return markup.empty() ? std::string() : svgsubset::Filter(markup).run(); }

}
