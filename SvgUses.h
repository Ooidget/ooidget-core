#pragma once
// An SVG document's <use> elements expanded, for a renderer that has none (nanosvg; Direct2D draws none in a computed
// fragment as the core gives it, and Skia drops a use's opacity): the core's computed fragments and the native canvas's
// documents (namespace ooidget::render).
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ooidget::render {
// (a document grows by no more than this, one element past it at most: uses of uses grow it by a power each time)
inline constexpr size_t kSvgExpandedLimit = 16u << 20;
// where attribute k of a tag's markup stands at or after `from`: its name, and its value inside its quotes ("..." or
// '...'); name npos when there is none
struct SvgAttrAt { size_t name = std::string::npos, value = 0, end = 0; };
inline SvgAttrAt svgFindAttr(std::string_view s, std::string_view k, size_t from = 0)
{
    for (size_t i = s.find(k, from); i != std::string_view::npos; i = s.find(k, i + 1)) {
        const size_t q = i + k.size() + 1;
        if ((i > 0 && !std::isspace((unsigned char)s[i - 1])) || q >= s.size() || s[q - 1] != '=' || (s[q] != '"' && s[q] != '\'')) continue;
        const size_t end = s.find(s[q], q + 1);
        if (end == std::string_view::npos) break;
        return { i, q + 1, end };
    }
    return {};
}
// the name of the element whose tag starts at lt (its "<")
inline std::string svgTagName(const std::string& svg, size_t lt)
{
    size_t ne = lt + 1;
    while (ne < svg.size() && (std::isalnum((unsigned char)svg[ne]) || svg[ne] == ':')) ++ne;
    return svg.substr(lt + 1, ne - lt - 1);
}
// where element `name`'s markup ends, its open tag's ">" at gt: past its closing tag, the same name's opened and closed
// counted on the way; npos when it is not closed
inline size_t svgClosingEnd(const std::string& svg, const std::string& name, size_t gt)
{
    const std::string opening = "<" + name, closing = "</" + name + ">";
    // (each looked for again only once passed: one pass over the element, however deep)
    size_t open = svg.find(opening, gt + 1), close = svg.find(closing, gt + 1);
    for (int depth = 1; close != std::string::npos;) {
        if (open < close) {
            const size_t og = svg.find('>', open);
            const char after = svg[open + opening.size()];
            if (og != std::string::npos && (std::isspace((unsigned char)after) || after == '>' || after == '/') && svg[og - 1] != '/') ++depth;
            open = svg.find(opening, open + 1);
        } else {
            if (--depth == 0) return close + closing.size();
            close = svg.find(closing, close + closing.size());
        }
    }
    return std::string::npos;
}
// the ids a document's <use> elements refer to
inline std::unordered_set<std::string> svgUsedIds(const std::string& svg)
{
    std::unordered_set<std::string> ids;
    for (size_t a = svg.find("<use"); a != std::string::npos; a = svg.find("<use", a + 4)) {
        const std::string_view tag = std::string_view(svg).substr(a, svg.find('>', a) - a);
        for (const char* key : { "href", "xlink:href" })
            if (const SvgAttrAt at = svgFindAttr(tag, key); at.name != std::string::npos && at.end > at.value + 1 && tag[at.value] == '#') ids.emplace(tag.substr(at.value + 1, at.end - at.value - 1));
    }
    return ids;
}
// each element a <use> refers to that it may copy (not a clip path, a mask or a gradient): its markup, from its "<" to
// its end - self-closed, or its closing tag, nested ones counted -, as the document has it
inline std::unordered_map<std::string, std::string_view> svgUsedElements(const std::string& svg)
{
    const std::unordered_set<std::string> used = svgUsedIds(svg);
    std::unordered_map<std::string, std::string_view> byId;
    for (SvgAttrAt at = svgFindAttr(svg, "id"); at.name != std::string::npos; at = svgFindAttr(svg, "id", at.end)) {
        std::string id = svg.substr(at.value, at.end - at.value);
        const size_t lt = used.count(id) ? svg.rfind('<', at.name) : std::string::npos;
        if (lt == std::string::npos) continue;
        const std::string name = svgTagName(svg, lt);
        if (name.empty() || name == "clipPath" || name == "mask" || name == "linearGradient" || name == "radialGradient") continue;
        const size_t gt = svg.find('>', at.end);
        if (gt == std::string::npos) continue;
        const size_t end = svg[gt - 1] != '/' ? svgClosingEnd(svg, name, gt) : gt + 1;
        if (end == std::string::npos) continue;
        byId[std::move(id)] = std::string_view(svg).substr(lt, end - lt);
    }
    return byId;
}
// a <use>'s attribute k taken out of its attributes (k whole: not the end of another's name, href in xlink:href)
inline std::string takeUseAttr(std::string& attrs, const char* k)
{
    const SvgAttrAt at = svgFindAttr(attrs, k);
    if (at.name == std::string::npos) return {};
    const std::string v = attrs.substr(at.value, at.end - at.value);
    attrs.erase(at.name, at.end + 1 - at.name);
    return v;
}
// a <use> (its attributes) expanded: the element it refers to, its id dropped, in a group carrying the rest of the use's
// attributes and its transform, its x, y a translation after it; nothing when it refers to no element of byId
inline std::string svgUseGroup(std::string attrs, const std::unordered_map<std::string, std::string_view>& byId)
{
    std::string ref = takeUseAttr(attrs, "href");
    if (ref.empty()) ref = takeUseAttr(attrs, "xlink:href");
    const std::string x = takeUseAttr(attrs, "x"), y = takeUseAttr(attrs, "y"), tr = takeUseAttr(attrs, "transform");
    const auto it = ref.size() > 1 && ref[0] == '#' ? byId.find(ref.substr(1)) : byId.end();
    if (it == byId.end()) return {};
    std::string copy(it->second);
    takeUseAttr(copy, "id");   // (its id dropped: one element has it)
    std::string t = tr;
    if (!x.empty() || !y.empty()) t += (t.empty() ? "" : " ") + std::string("translate(") + (x.empty() ? "0" : x) + " " + (y.empty() ? "0" : y) + ")";
    return "<g" + attrs + (t.empty() ? "" : " transform=\"" + t + "\"") + ">" + copy + "</g>";
}
// an SVG document's or fragment's <use> elements expanded: each the element it refers to (href="#id", within it), copied
// into a group that carries the use's attributes - its transform, its clip-path, its opacity - and its x, y as a
// translation. A copy that uses another is expanded too (a few levels)
inline std::string expandUses(std::string svg)
{
    const size_t most = svg.size() + kSvgExpandedLimit;
    for (int pass = 0; pass < 4 && svg.size() < most && svg.find("<use") != std::string::npos; ++pass) {
        const auto byId = svgUsedElements(svg);
        std::string out;
        size_t from = 0;
        for (size_t a = svg.find("<use"); a != std::string::npos && out.size() < most; a = svg.find("<use", from)) {
            const size_t gt = svg.find('>', a);
            if (gt == std::string::npos) break;
            size_t end = gt + 1;
            const bool closed = svg[gt - 1] == '/';
            if (!closed) {
                const size_t c = svg.find("</use>", gt);
                end = c == std::string::npos ? gt + 1 : c + 6;
            }
            out += svg.substr(from, a - from);
            out += svgUseGroup(svg.substr(a + 4, (closed ? gt - 1 : gt) - a - 4), byId);
            from = end;
        }
        out += svg.substr(from);
        svg = std::move(out);
    }
    return svg;
}
}
