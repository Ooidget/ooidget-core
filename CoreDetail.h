#pragma once
#include "Corners.h"
#include "DrawList.h"
#include "Layout.h"
// What the core and its Canvas renderer share: reading values as JS reads them, hashes, an outline's geometry, a
// definition's expressions compiled. Internal: no part of the core's interface.
#include "Motion.h"
#include "OoidgetExpr.h"
#include "Rect.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <numbers>

namespace ooidget::detail {
using json = nlohmann::json;
namespace wexpr = ooidget_ui::wexpr;
namespace motion = ooidget_ui::motion;
// a flag as JS reads it: absent, null, false, 0 or "" are false
inline bool flag(const nlohmann::json& o, const char* k)
{
    if (!o.is_object()) return false;
    const auto it = o.find(k);
    if (it == o.end()) return false;
    const auto& v = *it;
    return v.is_boolean() ? v.get<bool>() : v.is_number() ? v.get<double>() != 0 : v.is_string() ? !v.get<std::string>().empty() : !v.is_null();
}
// a UTF-8 lead byte's count of continuation bytes (0 for a byte that leads none)
inline int utf8Continuations(unsigned char c) { return c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; }
// the UTF-8 sequence at s[i]: its code point into cp, and its count of continuation bytes; -1 when it is not well formed
inline int utf8Sequence(const std::string& s, size_t i, uint32_t& cp)
{
    const unsigned char c = (unsigned char)s[i];
    const int n = utf8Continuations(c);
    cp = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
    bool ok = n == 0 || (c >= 0xC2 && i + n < s.size() + 0);
    for (int k = 1; ok && k <= n; ++k) {
        if (i + k >= s.size() || ((unsigned char)s[i + k] & 0xC0) != 0x80) ok = false;
        else cp = cp << 6 | ((unsigned char)s[i + k] & 0x3F);
    }
    return ok ? n : -1;
}
// a code point appended in UTF-16: a surrogate pair past the basic plane
inline void appendUtf16(std::wstring& w, uint32_t cp)
{
    if (cp >= 0x10000) {
        cp -= 0x10000;
        w += (wchar_t)(0xD800 + (cp >> 10));
        w += (wchar_t)(0xDC00 + (cp & 0x3FF));
    } else w += (wchar_t)cp;
}
inline std::wstring wide(const std::string& s)   // (UTF-8 to UTF-16: a byte that does not fit taken as Latin-1)
{
    std::wstring w;
    w.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        const int n = utf8Sequence(s, i, cp);
        if (n < 0) {
            w += (wchar_t)(unsigned char)s[i];
            ++i;
            continue;
        }
        appendUtf16(w, cp);
        i += (size_t)n + 1;
    }
    return w;
}
// a colour's hex as CSS reads it - "#rgb", "#rgba", "#rrggbb", "#rrggbbaa": its rgb, and its alpha (0..1) apart
inline std::string hexOf(const json& j)
{
    if (!j.is_string()) return {};
    std::string s = j;
    if ((s.size() == 4 || s.size() == 5) && s[0] == '#') {
        std::string w = "#";
        for (size_t i = 1; i < s.size(); ++i) {
            w += s[i];
            w += s[i];
        }
        s = w;
    }
    if ((s.size() != 7 && s.size() != 9) || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return {};
    return s;
}
inline uint32_t colourOf(const json& j, uint32_t fallback)
{
    const std::string s = hexOf(j);
    if (s.empty()) return fallback;
    return (uint32_t)std::stoul(s.substr(1, 6), nullptr, 16);
}
inline float alphaOf(const json& j)
{
    const std::string s = hexOf(j);
    return s.size() == 9 ? std::stoul(s.substr(7), nullptr, 16) / 255.f : 1.f;
}
// a shape's effects all flat colours filling it - most shapes': written colours, no "$key", no gradient - nothing in them
// to resolve or prepare
inline bool flatFills(const json& effects)
{
    return std::all_of(effects.begin(), effects.end(), [](const json& e) {
        const auto ty = e.find("type"), co = e.find("color");
        return ty != e.end() && *ty == "fill" && co != e.end() && co->is_string() && !co->get_ref<const std::string&>().empty() && co->get_ref<const std::string&>()[0] != '$' &&
               !e.contains("linear") && !e.contains("radial") && !e.contains("conic");
    });
}
using SvgText = SvgOp::Text;   // (a span of an SVG fragment's text, which the canvas draws: takeTexts)
inline std::string svgAttr(const std::string& tag, const char* k)
{
    const std::string key = std::string(" ") + k + "=\"";
    const size_t i = tag.find(key);
    if (i == std::string::npos) return {};
    const size_t j = tag.find('"', i + key.size());
    return j == std::string::npos ? std::string() : tag.substr(i + key.size(), j - i - key.size());
}
// an SVG transform as the browser composes it: x' = a x + c y + e, y' = b x + d y + f
struct SvgAffine {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    SvgAffine operator*(const SvgAffine& o) const { return { a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e, b * o.e + d * o.f + f }; }
    void point(float& x, float& y) const
    {
        const float px = x;
        x = a * px + c * y + e;
        y = b * px + d * y + f;
    }
    void vector(float& x, float& y) const
    {
        const float px = x;
        x = a * px + c * y;
        y = b * px + d * y;
    }
    float scale() const { return std::sqrt(std::abs(a * d - b * c)); }   // (a size's: a text keeps its upright shape, its size as the area scales)
};
// the numbers of a transform function's arguments, from q up to stop (anything that does not read as one skipped)
inline std::vector<float> svgArguments(const char* q, const char* stop)
{
    std::vector<float> v;
    while (q < stop) {
        char* e;
        const float n = std::strtof(q, &e);
        if (e == q) {
            ++q;
            continue;
        }
        v.push_back(n);
        q = e;
    }
    return v;
}
// one transform function - translate, scale, rotate (about a point too), matrix - as an affine; identity for another
inline SvgAffine svgTransformFunction(const std::string& name, const std::vector<float>& v)
{
    SvgAffine s;
    if (name == "translate" && !v.empty()) {
        s.e = v[0];
        s.f = v.size() > 1 ? v[1] : 0;
    } else if (name == "scale" && !v.empty()) {
        s.a = v[0];
        s.d = v.size() > 1 ? v[1] : v[0];
    } else if (name == "matrix" && v.size() == 6) s = { v[0], v[1], v[2], v[3], v[4], v[5] };
    else if (name == "rotate" && !v.empty()) {
        const float r = v[0] * std::numbers::pi_v<float> / 180, cs = std::cos(r), sn = std::sin(r);
        s = { cs, sn, -sn, cs, 0, 0 };
        if (v.size() == 3) s = SvgAffine{ 1, 0, 0, 1, v[1], v[2] } * s * SvgAffine{ 1, 0, 0, 1, -v[1], -v[2] };
    }
    return s;
}
// a transform attribute's list - translate, scale, rotate, matrix - composed left to right
inline SvgAffine svgTransform(const std::string& t)
{
    SvgAffine m;
    for (size_t i = 0; i < t.size();) {
        const size_t open = t.find('(', i), close = t.find(')', open);
        if (open == std::string::npos || close == std::string::npos) break;
        std::string name = t.substr(i, open - i);
        name.erase(0, name.find_first_not_of(" ,\t\n"));
        name.erase(name.find_last_not_of(" \t\n") + 1);
        const std::vector<float> v = svgArguments(t.c_str() + open + 1, t.c_str() + close);
        m = m * svgTransformFunction(name, v);
        i = close + 1;
    }
    return m;
}
// a nested <svg>'s viewport: at its x, y, its viewBox fitted whole and centred in its width and height (the default preserveAspectRatio)
inline SvgAffine svgViewport(const std::string& tag)
{
    const auto number = [&](const char* k) {
        const std::string v = svgAttr(tag, k);
        if (v.empty() || v.find('%') != std::string::npos) return std::nanf("");
        try {
            return std::stof(v);
        } catch (...) {
            return std::nanf("");
        }
    };
    const float x = std::isnan(number("x")) ? 0 : number("x"), y = std::isnan(number("y")) ? 0 : number("y"), w = number("width"), h = number("height");
    SvgAffine m{ 1, 0, 0, 1, x, y };
    float box[4];
    const std::string vb = svgAttr(tag, "viewBox");
    const char* q = vb.c_str();
    int n = 0;
    while (*q && n < 4) {
        char* e;
        const float v = std::strtof(q, &e);
        if (e == q) {
            ++q;
            continue;
        }
        box[n++] = v;
        q = e;
    }
    if (n < 4 || !(box[2] > 0) || !(box[3] > 0) || std::isnan(w) || std::isnan(h)) return m;
    const float k = std::min(w / box[2], h / box[3]);
    m.a = m.d = k;
    m.e = x + (w - box[2] * k) / 2 - box[0] * k;
    m.f = y + (h - box[3] * k) / 2 - box[1] * k;
    return m;
}
// a tag's number attribute k; d when it has none, or it does not read as one
inline float svgNumber(const std::string& tag, const char* k, float d)
{
    const std::string v = svgAttr(tag, k);
    try {
        return v.empty() ? d : std::stof(v);
    } catch (...) {
        return d;
    }
}
// what a text's span inherits: its style, and its fill's alpha and fill-opacity apart (the span's alpha the two together)
struct SvgTextStyle {
    SvgText st;
    float fillAlpha = 1, fillOpacity = 1;
};
// a style attribute's font-variation-settings: 'opsz' 14, 'wght' 600 - a variable face's axes, as the browser reads them
inline void svgFontAxes(SvgText& st, const std::string& sty)
{
    const size_t fv = sty.find("font-variation-settings:");
    if (fv == std::string::npos) return;
    st.axes.clear();
    std::string v = sty.substr(fv + 24);
    v = v.substr(0, v.find(';'));
    for (size_t q = v.find('\''); q != std::string::npos;) {
        const size_t e = v.find('\'', q + 1);
        if (e == std::string::npos) break;
        try {
            st.axes.push_back({ v.substr(q + 1, e - q - 1), std::stof(v.substr(e + 1)) });
        } catch (...) {}
        q = v.find('\'', e + 1);
    }
}
// what a tag sets of a text's style; the rest inherited
inline void applySvgTextStyle(SvgTextStyle& y, const std::string& tag)
{
    SvgText& st = y.st;
    if (const std::string v = svgAttr(tag, "fill"); !v.empty() && !hexOf(json(v)).empty()) {
        st.fill = colourOf(json(v), st.fill);
        y.fillAlpha = alphaOf(json(v));
    }
    y.fillOpacity = svgNumber(tag, "fill-opacity", y.fillOpacity);
    st.alpha = y.fillAlpha * y.fillOpacity;
    st.size = svgNumber(tag, "font-size", st.size);
    st.weight = (int)svgNumber(tag, "font-weight", (float)st.weight);
    st.spacing = svgNumber(tag, "letter-spacing", st.spacing);
    if (const std::string v = svgAttr(tag, "text-anchor"); !v.empty()) st.anchor = v;
    if (const std::string v = svgAttr(tag, "dominant-baseline"); !v.empty()) st.baseline = v;
    if (const std::string v = svgAttr(tag, "font-family"); !v.empty()) st.family = v;
    svgFontAxes(st, svgAttr(tag, "style"));
}
// whether a tag (from its "<", its ">" left off) opens element `name`
inline bool svgOpens(const std::string& tag, const char* name)
{
    const size_t n = std::strlen(name);
    return tag.compare(1, n, name) == 0 && tag.size() > n + 1 && (tag[n + 1] == ' ' || tag[n + 1] == '>' || tag[n + 1] == '/');
}
// what a text sits in: each open <g> and <svg> above it, its styles inherited and its place in the fragment's coordinates
struct SvgTextFrame {
    SvgTextStyle style;
    SvgAffine at;
};
// the frame a <g> or <svg> opens, in its parent's: its styles, its viewport (an <svg>'s), its transform
inline SvgTextFrame svgInnerFrame(const SvgTextFrame& parent, const std::string& head)
{
    SvgTextFrame f = parent;
    applySvgTextStyle(f.style, head);
    if (svgOpens(head, "svg")) f.at = f.at * svgViewport(head);
    f.at = f.at * svgTransform(svgAttr(head, "transform"));
    return f;
}
// a <text>'s spans read into out, one for each stretch of its text - its own and its <tspan>s' - each with what it
// inherits and where it goes: a line of its own at x, y (the first, or a tspan's that says where), else going on by dx, dy
struct SvgTextSpans {
    std::vector<SvgText>& out;
    std::vector<SvgTextStyle> stack;   // (the open tspans' styles, over the text's own)
    float x, y, dx = 0, dy = 0;
    bool line = true;   // (the next span starts a line)

    void span(std::string content)
    {
        if (content.empty()) return;
        for (auto [e, ch] : { std::pair{ "&lt;", "<" }, std::pair{ "&gt;", ">" }, std::pair{ "&quot;", "\"" }, std::pair{ "&amp;", "&" } })   // (its entities: as the browser reads them)
            for (size_t i = content.find(e); i != std::string::npos; i = content.find(e, i + 1)) content.replace(i, std::strlen(e), ch);
        SvgText st = stack.back().st;
        st.content = std::move(content);
        st.joined = !line;
        st.x = line ? x + dx : dx;
        st.y = line ? y + dy : dy;
        out.push_back(std::move(st));
        line = false;
        dx = dy = 0;
    }
    // a tag within the text: a <tspan> opened (its style, where it goes) or closed; any other kept out
    void tag(const std::string& t)
    {
        if (t.rfind("</tspan", 0) == 0) {
            if (stack.size() > 1) stack.pop_back();
            return;
        }
        if (t.rfind("<tspan", 0) != 0) return;
        if (t.back() != '/') {
            stack.push_back(stack.back());
            applySvgTextStyle(stack.back(), t);
        }
        if (!svgAttr(t, "x").empty() || !svgAttr(t, "y").empty()) {
            x = svgNumber(t, "x", x);
            y = svgNumber(t, "y", y);
            line = true;
        }
        dx = svgNumber(t, "dx", 0);
        dy = svgNumber(t, "dy", 0);
    }
    void read(const std::string& inner)
    {
        for (size_t i = 0; i < inner.size();) {
            const size_t lt = inner.find('<', i);
            span(inner.substr(i, lt == std::string::npos ? std::string::npos : lt - i));
            if (lt == std::string::npos) break;
            const size_t close = inner.find('>', lt);
            if (close == std::string::npos) break;
            tag(inner.substr(lt, close - lt));
            i = close + 1;
        }
    }
};
// a text's spans, out[first] on, into the fragment's coordinates: a line's start through the whole of `at`, a span's going
// on by its offset alone; their sizes as its area scales
inline void placeSvgSpans(std::vector<SvgText>& out, size_t first, const SvgAffine& at)
{
    const float k = at.scale();
    for (size_t i = first; i < out.size(); ++i) {
        SvgText& st = out[i];
        float x = st.x, y = st.y;
        if (st.joined) at.vector(x, y);
        else at.point(x, y);
        st.x = x;
        st.y = y;
        st.size *= k;
        st.spacing *= k;
    }
}
// one <text> element (its tag, and the markup inside it) as spans into out, in the frame it sits in
inline void takeText(std::vector<SvgText>& out, const SvgTextFrame& frame, const std::string& tag, const std::string& inner)
{
    const SvgAffine at = frame.at * svgTransform(svgAttr(tag, "transform"));
    std::vector<SvgTextStyle> stack(1, frame.style);
    applySvgTextStyle(stack[0], tag);
    const size_t first = out.size();
    SvgTextSpans spans{ out, std::move(stack), svgNumber(tag, "x", 0), svgNumber(tag, "y", 0) };
    spans.read(inner);
    placeSvgSpans(out, first, at);
}
// an SVG fragment's <text> elements taken out (the SVG renderer draws no text): each drawn by the canvas instead, one span
// for each stretch of text in it - its own and its <tspan>s', each with what it inherits
inline std::vector<SvgText> takeTexts(std::string& svg)
{
    std::vector<SvgText> out;
    std::vector<SvgTextFrame> frames(1);
    for (size_t a = svg.find('<'); a != std::string::npos; a = svg.find('<', a)) {
        const size_t gt = svg.find('>', a);
        if (gt == std::string::npos) break;
        const std::string head = svg.substr(a, gt - a);
        if (head.rfind("</g", 0) == 0 || head.rfind("</svg", 0) == 0) {
            if (frames.size() > 1) frames.pop_back();
            a = gt + 1;
            continue;
        }
        if ((svgOpens(head, "g") || svgOpens(head, "svg")) && head.back() != '/') {
            frames.push_back(svgInnerFrame(frames.back(), head));
            a = gt + 1;
            continue;
        }
        if (!svgOpens(head, "text")) {
            a = gt + 1;
            continue;
        }
        const size_t end = svg.find("</text>", a);
        if (end == std::string::npos) break;
        takeText(out, frames.back(), head, svg.substr(gt + 1, end - gt - 1));
        svg.erase(a, end + 7 - a);
    }
    return out;
}
// each <defs> of the fragments but the i-th: on the web a widget's layers are one document, an id defined by one
// layer seen by another (a pattern one layer defines, the next fills with)
inline std::string otherDefs(const json& frags, size_t i)
{
    std::string o;
    for (size_t j = 0; j < frags.size(); ++j)
        if (j != i && frags[j].is_string()) {
            const std::string& f = frags[j].get_ref<const std::string&>();
            for (size_t a = f.find("<defs"); a != std::string::npos; a = f.find("<defs", a)) {
                const size_t e = f.find("</defs>", a);
                if (e == std::string::npos) break;
                o += f.substr(a, e + 7 - a);
                a = e + 7;
            }
        }
    return o;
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
    int depth = 1;
    size_t k = gt + 1;
    while (depth > 0) {
        const size_t open = svg.find("<" + name, k), close = svg.find("</" + name + ">", k);
        if (close == std::string::npos) return std::string::npos;
        if (open != std::string::npos && open < close) {
            const size_t og = svg.find('>', open);
            const char after = svg[open + 1 + name.size()];
            if (og != std::string::npos && (after == ' ' || after == '>' || after == '/') && svg[og - 1] != '/') ++depth;
            k = open + 1;
        } else {
            --depth;
            k = close + name.size() + 3;
        }
    }
    return k;
}
// each element with an id that a <use> may copy (not a clip path, a mask or a gradient): its markup, from its "<" to its
// end - self-closed, or its closing tag, nested ones counted
inline std::unordered_map<std::string, std::string> svgElementsById(const std::string& svg)
{
    std::unordered_map<std::string, std::string> byId;
    for (size_t at = svg.find(" id=\""); at != std::string::npos; at = svg.find(" id=\"", at + 5)) {
        const size_t q = svg.find('"', at + 5);
        if (q == std::string::npos) break;
        const std::string id = svg.substr(at + 5, q - at - 5);
        const size_t lt = svg.rfind('<', at);
        if (lt == std::string::npos) continue;
        const std::string name = svgTagName(svg, lt);
        if (name.empty() || name == "clipPath" || name == "mask" || name == "linearGradient" || name == "radialGradient") continue;
        const size_t gt = svg.find('>', at);
        if (gt == std::string::npos) continue;
        const size_t end = svg[gt - 1] != '/' ? svgClosingEnd(svg, name, gt) : gt + 1;
        if (end == std::string::npos) continue;
        byId[id] = svg.substr(lt, end - lt);
    }
    return byId;
}
// a <use>'s attribute k taken out of its attributes (k whole: not the end of another's name, href in xlink:href)
inline std::string takeUseAttr(std::string& attrs, const char* k)
{
    const std::string key = std::string(k) + "=\"";
    size_t i = attrs.find(key);
    while (i != std::string::npos && i > 0 && attrs[i - 1] != ' ') i = attrs.find(key, i + 1);
    if (i == std::string::npos) return std::string();
    const size_t j = attrs.find('"', i + key.size());
    const std::string v = attrs.substr(i + key.size(), j - i - key.size());
    attrs.erase(i, j + 1 - i);
    return v;
}
// a <use> (its attributes) expanded: the element it refers to, its id dropped, in a group carrying the rest of the use's
// attributes and its transform, its x, y a translation after it; nothing when it refers to no element of byId
inline std::string svgUseGroup(std::string attrs, const std::unordered_map<std::string, std::string>& byId)
{
    std::string ref = takeUseAttr(attrs, "href");
    if (ref.empty()) ref = takeUseAttr(attrs, "xlink:href");
    const std::string x = takeUseAttr(attrs, "x"), y = takeUseAttr(attrs, "y"), tr = takeUseAttr(attrs, "transform");
    const auto it = ref.size() > 1 && ref[0] == '#' ? byId.find(ref.substr(1)) : byId.end();
    if (it == byId.end()) return {};
    std::string copy = it->second;
    const size_t idAt = copy.find(" id=\"");   // (its id dropped: one element has it)
    if (idAt != std::string::npos) copy.erase(idAt, copy.find('"', idAt + 5) + 1 - idAt);
    std::string t = tr;
    if (!x.empty() || !y.empty()) t += (t.empty() ? "" : " ") + std::string("translate(") + (x.empty() ? "0" : x) + " " + (y.empty() ? "0" : y) + ")";
    return "<g" + attrs + (t.empty() ? "" : " transform=\"" + t + "\"") + ">" + copy + "</g>";
}
// an SVG fragment's <use> elements expanded (the SVG renderer has no <use>; the format's subset does): each the element it
// refers to (href="#id", within the fragment), copied into a group that carries the use's attributes - its transform, its
// clip-path, its opacity - and its x, y as a translation. A copy that uses another is expanded too (a few levels)
inline std::string expandUses(std::string svg)
{
    for (int pass = 0; pass < 4 && svg.find("<use") != std::string::npos; ++pass) {
        const auto byId = svgElementsById(svg);
        std::string out;
        size_t from = 0;
        for (size_t a = svg.find("<use"); a != std::string::npos; a = svg.find("<use", from)) {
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
// a definition's layer expressions compiled (OoidgetExpr): when, text (or each run's), boxExpr, opacityExpr, pathExpr,
// svgExpr - ok when every one of them compiled, so a node's view needs no script call
inline std::set<std::string>& uncompiledSources()
{
    static std::set<std::string> s;
    return s;
}   // (what the compiler left to the script - to see what it lacks)
struct LayerExprs {
    std::shared_ptr<const wexpr::Fn> when, text, box, opacity, path, svg;
    std::vector<std::shared_ptr<const wexpr::Fn>> runs;
    std::vector<std::pair<json::json_pointer, std::shared_ptr<const wexpr::Fn>>> props;   // (props: any other property computed - nameExpr)
    const wexpr::Reads* pathReads = nullptr;
    mutable uint64_t pathKey = 0;
    mutable json pathMade;
};   // (an outline of the state alone: made again only when a key it reads changes)
// Any property may be an expression (the spec's nameExpr): wherever a layer - or anything in it, an effect, a gradient - has a key
// "nameExpr", its value is computed and stands for "name". The layer's own pathExpr, opacityExpr, boxExpr and svgExpr keep their
// handling. Each such key's place (a JSON pointer to "name") and its source - as the web runtime's exprProps finds them
// whether a key is one of the expressions a layer handles itself
inline bool ownLayerExpr(const std::string& k) { return k == "pathExpr" || k == "opacityExpr" || k == "boxExpr" || k == "svgExpr"; }
// exprProps' walk through o, at its pointer `at` (top: o the layer itself), each such key found into out
inline void exprPropsIn(const json& o, const std::string& at, bool top, std::vector<std::pair<std::string, std::string>>& out)
{
    if (o.is_array()) {
        for (size_t i = 0; i < o.size(); ++i) exprPropsIn(o[i], at + "/" + std::to_string(i), false, out);
        return;
    }
    if (!o.is_object()) return;
    for (const auto& [k, v] : o.items()) {
        const bool own = top && ownLayerExpr(k);
        if (k.size() > 4 && k.compare(k.size() - 4, 4, "Expr") == 0 && v.is_string() && !own) out.push_back({ at + "/" + k.substr(0, k.size() - 4), v.get<std::string>() });
        else if ((v.is_object() || v.is_array()) && k != "runs" && k != "input") exprPropsIn(v, at + "/" + k, false, out);
    }
}
inline std::vector<std::pair<std::string, std::string>> exprProps(const json& layer)
{
    std::vector<std::pair<std::string, std::string>> out;
    exprPropsIn(layer, "", true, out);
    return out;
}
// which of ui a piece of a definition reads, found in its sources: ui.name as words; ui whole, or by a computed name, is all of it
enum UiReads : uint32_t {
    UiHover = 1,
    UiDown = 2,
    UiFocus = 4,
    UiFocused = 8,
    UiFocusVisible = 16,
    UiRegion = 32,
    UiShift = 64,
    UiCtrl = 128,
    UiAlt = 256,
    UiButton = 512,
    UiPointer = 1024,
    UiSize = 2048,
    UiItem = 4096,
    UiRootPointer = 8192,
    UiRootBox = 16384,
    UiAll = 0xffffffffu
};
inline uint32_t uiReadsOfSource(const std::string& src)
{
    static const std::map<std::string, uint32_t, std::less<>> names{
        { "hover", UiHover },      { "down", UiDown },   { "focus", UiFocus }, { "editing", UiFocus },     { "focused", UiFocused },   { "focusVisible", UiFocusVisible },
        { "region", UiRegion },    { "shift", UiShift }, { "ctrl", UiCtrl },   { "alt", UiAlt },           { "button", UiButton },     { "px", UiPointer },
        { "py", UiPointer },       { "x", UiPointer },   { "y", UiPointer },   { "rootX", UiRootPointer }, { "rootY", UiRootPointer }, { "rootBox", UiRootBox },
        { "rootSize", UiRootBox }, { "w", UiSize },      { "h", UiSize },      { "contentW", UiSize },     { "contentH", UiSize },     { "item", UiItem }
    };
    const auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '$'; };
    uint32_t out = 0;
    for (size_t at = src.find("ui"); at != std::string::npos; at = src.find("ui", at + 2)) {
        if ((at && (word(src[at - 1]) || src[at - 1] == '.')) || (at + 2 < src.size() && word(src[at + 2]))) continue;
        size_t k = at + 2;
        if (src.compare(k, 2, "?.") == 0) k += 2;
        else if (k < src.size() && src[k] == '.') ++k;
        else return UiAll;
        size_t e = k;
        while (e < src.size() && word(src[e])) ++e;
        const auto it = names.find(std::string_view(src).substr(k, e - k));
        if (it == names.end()) return UiAll;
        out |= it->second;
    }
    return out;
}
inline uint32_t uiReadsOf(const json& j)
{
    if (j.is_string()) return uiReadsOfSource(j.get_ref<const std::string&>());
    uint32_t out = 0;
    if (j.is_object() || j.is_array())
        for (const auto& v : j) out |= uiReadsOf(v);
    return out;
}
struct DefExprs {
    bool ok = true;
    std::vector<LayerExprs> layers;
    float margin = 8;
    bool keepable = true, dynamicEffectReach = false;
    std::set<std::string> reads;
    bool readsAll = false;   // (the state keys its layers read - all: unknown, every one)
    uint32_t uiLayers = 0, uiAside = 0;
};   // (what its layers read of ui; what its motions and light do)
struct DefExprsHolder { DefExprs d; };
// how far a layer's fixed box reaches past its component's size, in its units, on any side (0 inside it, or with no fixed box)
inline float boxPast(const json& layer, const json& def)
{
    const auto b = layer.find("box");
    const auto s = def.find("size");
    if (b == layer.end() || !b->is_array() || b->size() != 4 || s == def.end() || !s->is_array() || s->size() != 2) return 0;
    for (const auto& v : *b)
        if (!v.is_number()) return 0;
    if (!(*s)[0].is_number() || !(*s)[1].is_number()) return 0;
    const float x = (*b)[0].get<float>(), y = (*b)[1].get<float>(), w = (*b)[2].get<float>(), h = (*b)[3].get<float>();
    return std::max({ 0.f, -x, -y, x + w - (*s)[0].get<float>(), y + h - (*s)[1].get<float>() });
}
// compileDef's stages, over what the definition has compiled to and read so far
struct DefCompiler {
    DefExprs d;

    // a source the compiler left to the script: the definition not compiled, reading all of the state
    void uncompiled(const std::string& src)
    {
        d.ok = false;
        d.readsAll = true;
        uncompiledSources().insert(src);
    }
    // the state keys a compiled source reads
    void addReads(const std::string& src)
    {
        if (const auto* r = wexpr::readsOf(src)) {
            if (r->all) d.readsAll = true;
            d.reads.insert(r->keys.begin(), r->keys.end());
        }
    }
    // the state keys a formula reads - all of it when they are not known
    void addReadsOrAll(const std::string& src)
    {
        const auto* r = wexpr::readsOf(src);
        if (!r || r->all) d.readsAll = true;
        else d.reads.insert(r->keys.begin(), r->keys.end());
    }
    // the expression at l's key k (when it has one) compiled into out
    void one(const json& l, const char* k, std::shared_ptr<const wexpr::Fn>& out)
    {
        if (!l.contains(k)) return;
        if (!l[k].is_string()) {
            d.ok = false;
            return;
        }
        out = wexpr::cached(l[k].get<std::string>());
        if (!out) {
            uncompiled(l[k].get<std::string>());
            return;
        }
        addReads(l[k].get<std::string>());
    }
    // (what else a layer reads: "$key" colours and props, an edge formula's or a gradient fn's state - the script's, so all)
    void refs(const json& j)
    {
        if (j.is_string()) {
            const auto& v = j.get_ref<const std::string&>();
            if (v.size() > 1 && v[0] == '$') d.reads.insert(v.substr(1));
        } else if (j.is_array() || j.is_object())
            for (const auto& x : j) refs(x);
    }
    // what a layer's formulas read: its rotation's, its anchored box's computed edges', an edge's or a gradient fn's (all)
    void formulaReads(const json& l)
    {
        if (const auto turn = l.find("rotate"); turn != l.end() && turn->is_string()) addReadsOrAll(turn->get_ref<const std::string&>());
        if (const auto f = l.find("frame"); f != l.end() && f->is_object())   // (an anchored box's computed edges: what they read)
            for (const auto& v : *f)
                if (v.is_string()) addReadsOrAll(v.get_ref<const std::string&>());
        if (l.contains("edge") || l.contains("pathExpr")) d.readsAll = true;
        for (const auto& ef : l.value("effects", json::array()))
            for (const char* g : { "conic", "radial", "linear" })
                if (ef.contains(g) && ef[g].contains("fn")) d.readsAll = true;
    }
    // what a layer the host or the state draws reads, and whether it can be kept
    void drawnReads(const json& l)
    {
        if (l.contains("slot")) d.keepable = false;   // (the host's drawing: live)
        if (l.contains("paint")) {
            d.readsAll = true;
            d.keepable = false;
        }   // (a painter reads what state it will; its pixels its own, kept by it - not in a kept picture)
        if (l.contains("primitive")) {
            d.readsAll = true;
            d.keepable = false;
        }   // (the host's too, reading what state it will: live, drawn straight - not into a kept picture at another sub-pixel origin)
        if (l.contains("image") && l["image"].is_string() && l["image"].get_ref<const std::string&>().rfind("$", 0) == 0) d.readsAll = true;   // (its picture the state's)
        if (l.contains("image") && l.contains("frameBy") && l["frameBy"].is_string()) d.reads.insert(l["frameBy"].get<std::string>());   // (a filmstrip's frame: its key's)
    }
    // (how far the layer's own box goes past the component's - a pill a button shares with the next: its kept picture holds it)
    void margin(const json& l, const json& def)
    {
        const float past = boxPast(l, def);
        d.margin = std::max(d.margin, 4 + past);
        for (const auto& ef : l.value("effects", json::array())) {   // (bound numeric effects have their reach resolved with the draw ops)
            const auto amount = [&](const char* key) {
                const auto value = ef.find(key);
                if (value == ef.end()) return 0.f;
                if (value->is_number()) return value->get<float>();
                d.dynamicEffectReach = true;
                return 0.f;
            };
            d.margin =
                std::max(d.margin, 4 + past + amount("blur") * 1.5f + std::abs(amount("spread")) + std::abs(amount("x")) + std::abs(amount("y")) + std::abs(amount("distance")) + amount("width"));
        }
    }
    // a layer's own expressions compiled, its other computed properties, its text's (or each run's)
    LayerExprs layerExprs(const json& l)
    {
        LayerExprs e;
        one(l, "when", e.when);
        one(l, "boxExpr", e.box);
        one(l, "opacityExpr", e.opacity);
        one(l, "pathExpr", e.path);
        one(l, "svgExpr", e.svg);
        if (e.path)
            if (const auto* r = wexpr::readsOf(l["pathExpr"].get<std::string>()); r && !r->all && !r->others) e.pathReads = r;
        for (const auto& [at, src] : exprProps(l)) {   // (any other property computed)
            auto f = wexpr::cached(src);
            if (!f) {
                uncompiled(src);
                continue;
            }
            addReads(src);
            e.props.push_back({ json::json_pointer(at), f });
        }
        if (l.contains("runs"))
            for (const auto& r : l["runs"]) {
                std::shared_ptr<const wexpr::Fn> f;
                if (r.contains("text")) { one(r, "text", f); }
                e.runs.push_back(f);
            }
        else one(l, "text", e.text);
        return e;
    }
};
inline DefExprs compileDef(const json& def)
{
    DefCompiler c;
    const json& ls = def.contains("layers") ? def["layers"] : json::array();
    c.d.uiLayers = uiReadsOf(ls);
    for (const char* k : { "motions", "motion", "light" })
        if (const auto it = def.find(k); it != def.end()) c.d.uiAside |= uiReadsOf(*it);
    for (const auto& l : ls) {
        c.refs(l);
        c.formulaReads(l);
        c.drawnReads(l);
        c.margin(l, def);
        c.d.layers.push_back(c.layerExprs(l));
    }
    return std::move(c.d);
}
inline uint64_t hashJson(const json& j, uint64_t hsh = kHashSeed);
// an expression's value as a view's text: null and undefined none
inline std::string viewString(const wexpr::Val& v) { return v.k == wexpr::Val::Null || v.k == wexpr::Val::Undef ? std::string() : v.toString(); }
// a layer's text in the view: each run's, or its own, or none
inline json viewText(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (!e.runs.empty()) {
        json rs = json::array();
        for (const auto& f : e.runs) {
            if (!f) {
                rs.push_back("");
                continue;
            }
            rs.push_back(viewString((*f)(sc)));
        }
        return rs;
    }
    if (e.text) return viewString((*e.text)(sc));
    return "";
}
// a layer's outline in the view - one of the state alone made again only when a key it reads changes
inline json viewPath(const LayerExprs& e, const json& s, const wexpr::Scope& sc)
{
    if (!e.pathReads) return e.path ? json((*e.path)(sc).toString()) : json();
    uint64_t key = kHashSeed;
    for (const auto& k : e.pathReads->keys) {
        const auto it = s.find(k);
        key = it != s.end() ? hashJson(*it, key) : hashMix(key, 7);
    }
    if (!key) key = 1;
    if (e.pathKey != key) {
        e.pathMade = (*e.path)(sc).toString();
        e.pathKey = key;
    }
    return e.pathMade;
}
// a layer's computed box in the view: [x, y, w, h], else none
inline json viewBox(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (!e.box) return json();
    const auto v = (*e.box)(sc);
    json b = v.toJson();
    return b.is_array() && b.size() == 4 ? b : json();
}
// a layer's other computed properties in the view: [pointer, value] for each that has a value; none when it has none
inline json viewProps(const LayerExprs& e, const wexpr::Scope& sc)
{
    if (e.props.empty()) return json();
    json ps = json::array();
    for (const auto& [at, f] : e.props) {
        const auto v = (*f)(sc);
        if (v.k != wexpr::Val::Undef) ps.push_back(json::array({ at.to_string(), v.toJson() }));
    }
    return ps;
}
// the view __view makes in the script - { show, text, path, svg, box, opacity } - made here from the compiled expressions
inline json nativeView(const DefExprs& d, const json& s, const json& u, const json& m)
{
    const wexpr::Scope sc{ &s, &u, &m };
    json show = json::array(), text = json::array(), path = json::array(), svg = json::array(), box = json::array(), opac = json::array(), props = json::array();
    for (const auto& e : d.layers) {
        show.push_back(e.when ? (*e.when)(sc).truthy() : true);
        text.push_back(viewText(e, sc));
        path.push_back(viewPath(e, s, sc));
        svg.push_back(e.svg ? json((*e.svg)(sc).toString()) : json());
        box.push_back(viewBox(e, sc));
        opac.push_back(e.opacity ? json(std::clamp((*e.opacity)(sc).toNumber(), 0.0, 1.0)) : json());
        props.push_back(viewProps(e, sc));
    }
    // Transfer the completed arrays instead of copying each through a temporary
    // initializer-list pair. Views may contain long generated paths and text.
    json::object_t result;
    result.emplace("show", std::move(show));
    result.emplace("text", std::move(text));
    result.emplace("path", std::move(path));
    result.emplace("svg", std::move(svg));
    result.emplace("box", std::move(box));
    result.emplace("opacity", std::move(opac));
    result.emplace("props", std::move(props));
    return json(std::move(result));
}
// a JSON value's hash, read where it is (no text made): its type, its numbers' bits, its strings, keys and order
inline uint64_t hashJson(const json& j, uint64_t hsh)
{
    auto mix = [&](uint64_t v) { hsh = hashMix(hsh, v); };
    mix((uint64_t)j.type());
    switch (j.type()) {
    case json::value_t::object:
        for (const auto& [k, v] : j.items()) {
            mix(hashText(k));
            hsh = hashJson(v, hsh);
        }
        break;
    case json::value_t::array:
        for (const auto& v : j) hsh = hashJson(v, hsh);
        mix(j.size());
        break;
    case json::value_t::string: mix(hashText(j.get_ref<const std::string&>())); break;
    case json::value_t::boolean: mix(j.get<bool>() ? 1 : 2); break;
    case json::value_t::number_float:
    case json::value_t::number_integer:
    case json::value_t::number_unsigned: {
        const double d = j.get<double>();
        uint64_t b = 0;
        std::memcpy(&b, &d, sizeof d);
        mix(b);
        break;
    }
    default: break;
    }
    return hsh;
}
inline std::string parentOf(const std::string& path)
{
    const size_t k = path.rfind('/');
    return k == std::string::npos ? std::string() : path.substr(0, k);
}

// Layout's expressions - "s.showAuto ? 104 : 44", "(s.start - s.scrollX) * s.px", "s.editor === 0" - compiled once
// (OoidgetExpr) and run natively, as JS reads them (numbers; booleans 1 / 0; NaN 0). What does not compile: ok false -
// the caller asks the script instead.
inline bool evalNum(const std::string& src, const json& s, const json& u, double& out, const json* m = nullptr)
{
    const auto f = wexpr::cached(src);
    if (!f) return false;
    const double v = (*f)(wexpr::Scope{ &s, &u, m }).toNumber();
    out = std::isfinite(v) ? v : 0;
    return true;
}
inline Rect inflate(Rect r, float d) { return { r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d }; }
using Pts = std::vector<float>;   // (x, y pairs: a closed outline, clockwise on screen)
// a path's number as strtof reads it, at i, i moved past it: plain decimals by hand (strtof's long doubles are software on wasm, most of a path's cost), anything else by it
inline float pathNumber(const std::string& d, size_t& i)
{
    static const double tens[] = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15 };
    size_t k = i;
    const bool neg = k < d.size() && d[k] == '-';
    if (neg) ++k;
    uint64_t digits = 0;
    int count = 0, frac = 0;
    bool dot = false;
    for (; k < d.size(); ++k) {
        const char c = d[k];
        if (c == '.' && !dot) {
            dot = true;
            continue;
        }
        if (c < '0' || c > '9') break;
        digits = digits * 10 + (uint64_t)(c - '0');
        ++count;
        frac += dot;
    }
    const char after = k < d.size() ? d[k] : 0;
    if (count == 0 || count > 15 || after == 'e' || after == 'E' || after == '.') {
        char* e = nullptr;
        const float v = std::strtof(d.c_str() + i, &e);
        i = (size_t)(e - d.c_str());
        return v;
    }
    i = k;
    const double v = (double)digits / tens[frac];   // (both exact, so the quotient is the nearest double)
    return (float)(neg ? -v : v);
}
// SVG path closure is explicit; whitespace after Z does not change it.
inline bool pathClosed(const std::string& d)
{
    const auto last = d.find_last_not_of(" \t\r\n");
    return last != std::string::npos && (d[last] == 'Z' || d[last] == 'z');
}
// SVG's path data read as an outline (a primitive's "path"): its commands one by one, each repeated while numbers follow
struct PathOutline {
    const std::string& d;
    size_t i = 0;   // (where the reading is)
    char cmd = 'M';   // (the command in force: none after a Z, till another)
    float cx = 0, cy = 0;   // (the current point)
    Pts p;

    void separators()
    {
        while (i < d.size() && (std::isspace((unsigned char)d[i]) || d[i] == ',')) ++i;
    }
    float num()
    {
        separators();
        return pathNumber(d, i);
    }
    bool more()
    {
        separators();
        return i < d.size() && (std::isdigit((unsigned char)d[i]) || d[i] == '-' || d[i] == '.' || d[i] == '+');
    }
    void point()
    {
        p.push_back(cx);
        p.push_back(cy);
    }
    // a cubic's or a quadratic's curve, in 16 straight steps
    void curve(bool cub)
    {
        const float x1 = num(), y1 = num(), x2 = cub ? num() : 0, y2 = cub ? num() : 0, x3 = num(), y3 = num();
        for (int k = 1; k <= 16; ++k) {
            const float t = k / 16.f, u = 1 - t;
            if (cub) {
                p.push_back(u * u * u * cx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3);
                p.push_back(u * u * u * cy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3);
            } else {
                p.push_back(u * u * cx + 2 * u * t * x1 + t * t * x3);
                p.push_back(u * u * cy + 2 * u * t * y1 + t * t * y3);
            }
        }
        cx = x3;
        cy = y3;
    }
    // one segment of the command in force; false for a command it does not draw (its letter skipped)
    bool segment()
    {
        if (cmd == 'M' || cmd == 'L') {
            cx = num();
            cy = num();
            point();
            if (cmd == 'M') cmd = 'L';
        } else if (cmd == 'H') {
            cx = num();
            point();
        } else if (cmd == 'V') {
            cy = num();
            point();
        } else if (cmd == 'C' || cmd == 'Q') curve(cmd == 'C');
        else {
            ++i;
            return false;
        }
        return true;
    }
    void read()
    {
        while (i < d.size()) {
            separators();
            if (i >= d.size()) break;
            if (std::isalpha((unsigned char)d[i])) cmd = d[i++];
            if (cmd == 'Z' || cmd == 'z') {
                cmd = 0;
                continue;
            }
            do {
                if (!segment()) break;
            } while (more());
        }
    }
};
// (SVG's path data, absolute: M, L, H, V, C, Q, Z - its curves in short straight steps)
inline Pts pathPoints(const std::string& d)
{
    PathOutline o{ d };
    o.read();
    Pts& p = o.p;
    if (pathClosed(d) && p.size() >= 4 && p[0] == p[p.size() - 2] && p[1] == p.back()) p.resize(p.size() - 2);   // (closed: its last point its first)
    return std::move(p);
}
inline Pts polygonPoints(const json& l)
{
    Pts p;
    for (const auto& q : l.value("points", json::array())) {
        p.push_back(q[0].get<float>());
        p.push_back(q[1].get<float>());
    }
    return p;
}
// (in its box, pointing "right" (default), "left", "up" or "down" - an isosceles one, its apex the side's middle)
inline Pts trianglePoints(const std::string& d, float w, float h)
{
    if (d == "left") return { w, 0, w, h, 0, h / 2 };
    if (d == "up") return { 0, h, w / 2, 0, w, h };
    if (d == "down") return { 0, 0, w, 0, w / 2, h };
    return { 0, 0, w, h / 2, 0, h };
}
inline Pts ellipsePoints(float w, float h)
{
    Pts p;
    const int n = 128;
    for (int i = 0; i < n; ++i) {
        const float a = -1.5707963f + 6.2831853f * i / n;
        p.push_back(w / 2 + std::cos(a) * w / 2);
        p.push_back(h / 2 + std::sin(a) * h / 2);
    }
    return p;
}
// the primitive's outline in design units, the box's top left the origin (the web's ooidget-ui-widgets.js makes the same points)
inline Pts primitive(const json& l, float w, float h)
{
    const std::string kind = l.value("shape", std::string("rect"));
    if (kind == "polygon") return polygonPoints(l);
    if (kind == "path") return pathPoints(l.value("d", std::string()));
    if (kind == "triangle") return trianglePoints(l.value("point", std::string("right")), w, h);
    if (kind == "ellipse" || kind == "circle") return ellipsePoints(w, h);
    // (its corners: each its radius, round, smooth, chamfered or notched - Corners.h)
    const auto radii = ooidget_ui::corners::radiiOf(l.value("radius", json(0)));
    if (std::all_of(radii.begin(), radii.end(), [](float v) { return v <= 0; })) return { 0, 0, w, 0, w, h, 0, h };
    return ooidget_ui::corners::outline(w, h, radii, ooidget_ui::corners::kindOf(l.value("corner", std::string("round"))), l.value("smoothing", 0.6f));
}
// an outline's outward normals (its own orientation found from its area's sign)
inline Pts normals(const Pts& p)
{
    const size_t n = p.size() / 2;
    Pts out(p.size(), 0.f);
    if (n < 3) return out;
    double area = 0;
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        area += (double)p[2 * i] * p[2 * j + 1] - (double)p[2 * j] * p[2 * i + 1];
    }
    const float sgn = area > 0 ? 1.f : -1.f;   // (screen y down: clockwise has a positive area here; its outward normal (dy, -dx))
    for (size_t i = 0; i < n; ++i) {
        const size_t a = (i + n - 1) % n, b = (i + 1) % n;
        float dx = p[2 * b] - p[2 * a], dy = p[2 * b + 1] - p[2 * a + 1];
        const float len = std::hypot(dx, dy);
        if (len < 1e-6f) continue;
        out[2 * i] = sgn * dy / len;
        out[2 * i + 1] = -sgn * dx / len;
    }
    return out;
}
// the outline resampled evenly along its length (a formula's edge: t its fraction of the way round)
inline Pts resample(const Pts& p, int n)
{
    if (p.size() < 6 || n < 3) return p;   // (no outline to walk)
    const size_t m = p.size() / 2;
    std::vector<float> acc(m + 1, 0.f);
    for (size_t i = 0; i < m; ++i) {
        const size_t j = (i + 1) % m;
        acc[i + 1] = acc[i] + std::hypot(p[2 * j] - p[2 * i], p[2 * j + 1] - p[2 * i + 1]);
    }
    Pts out;
    out.reserve((size_t)n * 2);
    size_t s = 0;
    for (int k = 0; k < n; ++k) {
        const float d = acc[m] * k / n;
        while (s + 1 < m && acc[s + 1] < d) ++s;
        const size_t j = (s + 1) % m;
        const float seg = std::max(1e-6f, acc[s + 1] - acc[s]), u = (d - acc[s]) / seg;
        out.push_back(p[2 * s] + (p[2 * j] - p[2 * s]) * u);
        out.push_back(p[2 * s + 1] + (p[2 * j + 1] - p[2 * s + 1]) * u);
    }
    return out;
}
// (a barrel warp: each side's middle pushed out by x / y, its ends - the corners - kept)
inline Pts bulged(const Pts& p, const json& op)
{
    const float bx = op.value("x", 0.f), by = op.value("y", 0.f);
    Pts q = resample(p, op.value("samples", 256));
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (size_t i = 0; i < q.size(); i += 2) {
        x0 = std::min(x0, q[i]);
        x1 = std::max(x1, q[i]);
        y0 = std::min(y0, q[i + 1]);
        y1 = std::max(y1, q[i + 1]);
    }
    const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hw = std::max(1e-3f, (x1 - x0) / 2), hh = std::max(1e-3f, (y1 - y0) / 2);
    for (size_t i = 0; i < q.size(); i += 2) {
        const float u = (q[i] - cx) / hw, v = (q[i + 1] - cy) / hh;
        q[i] += u * bx * (1 - v * v);
        q[i + 1] += v * by * (1 - u * u);
    }
    return q;
}
// each of an outline's corners (n of them) rounded by radius r, or chamfered by r; a nearly straight one kept
inline Pts cornersCut(const Pts& p, size_t n, const std::string& kind, float r)
{
    Pts q;
    for (size_t i = 0; i < n; ++i) {
        const size_t a = (i + n - 1) % n, b = (i + 1) % n;
        const float px = p[2 * i], py = p[2 * i + 1];
        float ux = p[2 * a] - px, uy = p[2 * a + 1] - py, vx = p[2 * b] - px, vy = p[2 * b + 1] - py;
        const float lu = std::hypot(ux, uy), lv = std::hypot(vx, vy);
        if (lu < 1e-6f || lv < 1e-6f) continue;
        ux /= lu;
        uy /= lu;
        vx /= lv;
        vy /= lv;
        const float cosA = std::clamp(ux * vx + uy * vy, -1.f, 1.f), ang = std::acos(cosA);   // (the corner's inner angle)
        if (ang > std::numbers::pi_v<float> - .17f) {
            q.push_back(px);
            q.push_back(py);
            continue;
        }   // (nearly straight: no corner)
        float cut = kind == "round" ? r / std::tan(ang / 2) : r;
        cut = std::min({ cut, lu / 2, lv / 2 });
        const float ax = px + ux * cut, ay = py + uy * cut, bx = px + vx * cut, by = py + vy * cut;
        if (kind == "chamfer") {
            q.insert(q.end(), { ax, ay, bx, by });
            continue;
        }
        // (the fillet: a quadratic from one cut to the other, the corner its control - a circle's arc near enough)
        for (int k = 0; k <= 8; ++k) {
            const float t = k / 8.f, u = 1 - t;
            q.push_back(u * u * ax + 2 * u * t * px + t * t * bx);
            q.push_back(u * u * ay + 2 * u * t * py + t * t * by);
        }
    }
    return q;
}
// a vector operation on an outline, as a designer's tool does it: round (each corner sharper than a few degrees filleted
// by radius r), chamfer (cut by d), offset (grown by d, shrunk when negative)
inline Pts offset(const Pts& p, float d);
inline Pts applyOp(const Pts& p, const json& op)
{
    const std::string kind = op.value("op", std::string());
    const size_t n = p.size() / 2;
    if (n < 3) return p;
    if (kind == "offset") return offset(p, op.value("d", 0.f));
    if (kind == "bulge") return bulged(p, op);
    if (kind != "round" && kind != "chamfer") return p;
    const float r = op.value(kind == "round" ? "r" : "d", 0.f);
    if (r <= 0) return p;
    return cornersCut(p, n, kind, r);
}
inline Pts offset(const Pts& p, float d)
{
    if (d == 0) return p;
    const Pts nm = normals(p);
    Pts q = p;
    for (size_t i = 0; i < p.size(); ++i) q[i] += nm[i] * d;
    return q;
}
inline Pts moved(const Pts& p, float dx, float dy)
{
    Pts q = p;
    for (size_t i = 0; i < q.size(); i += 2) {
        q[i] += dx;
        q[i + 1] += dy;
    }
    return q;
}
inline Rect boundsOf(const Pts& p)
{
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (size_t i = 0; i < p.size(); i += 2) {
        x0 = std::min(x0, p[i]);
        x1 = std::max(x1, p[i]);
        y0 = std::min(y0, p[i + 1]);
        y1 = std::max(y1, p[i + 1]);
    }
    return { x0, y0, x1 - x0, y1 - y0 };
}
inline Pts closedOf(const Pts& p)
{
    Pts q = p;
    if (q.size() >= 2) {
        q.push_back(q[0]);
        q.push_back(q[1]);
    }
    return q;
}
// everything outside the outline (a frame round it, its hole the outline - even-odd, one figure)
inline Pts outsideOf(const Pts& p, Rect frame)
{
    Pts q{ frame.x, frame.y, frame.x + frame.w, frame.y, frame.x + frame.w, frame.y + frame.h, frame.x, frame.y + frame.h, frame.x, frame.y };
    for (size_t i = 0; i < p.size(); i += 2) {
        q.push_back(p[i]);
        q.push_back(p[i + 1]);
    }
    q.push_back(p[0]);
    q.push_back(p[1]);
    q.push_back(frame.x);
    q.push_back(frame.y);
    return q;
}
// a box less its padding (CSS: a number, or [top, right, bottom, left] - [vertical, horizontal] too), at a zoom
inline Rect padded(Rect b, const json& p, float z)
{
    float t = 0, r = 0, bo = 0, l = 0;
    if (p.is_number()) t = r = bo = l = p.get<float>();
    else if (p.is_array() && p.size() == 2) {
        t = bo = p[0].get<float>();
        r = l = p[1].get<float>();
    } else if (p.is_array() && p.size() == 4) {
        t = p[0].get<float>();
        r = p[1].get<float>();
        bo = p[2].get<float>();
        l = p[3].get<float>();
    }
    return { b.x + l * z, b.y + t * z, std::max(0.f, b.w - (l + r) * z), std::max(0.f, b.h - (t + bo) * z) };
}
using layout::frameBox;
}
