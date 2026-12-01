#pragma once
// An SVG fragment's texts, which the renderers draw themselves (an SVG renderer draws no text): read out of it, each
// span with its style and its place in the fragment's coordinates.
// Shared by the core and every renderer of its draw list (the native canvas's host, the page's SVG), so that each reads
// these as the others do.
#include "DrawList.h"
#include "RenderValues.h"
#include "SvgUses.h"
#include <cctype>
#include <cmath>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

namespace ooidget::render {
using json = nlohmann::json;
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
    if (const std::string v = svgAttr(tag, "fill"); !v.empty())
        if (const std::string h = hexOf(json(v)); !h.empty()) {   // (read once: its rgb and its alpha)
            const auto [rgb, alpha] = colourAndAlphaOf(json(h), st.fill);
            st.fill = rgb;
            y.fillAlpha = alpha;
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
// whether a tag (from its "<", its ">" left off) opens element `name`, with attributes or none
inline bool svgOpens(const std::string& tag, const char* name)
{
    const size_t n = std::strlen(name);
    if (tag.compare(1, n, name) != 0) return false;
    return tag.size() == n + 1 || tag[n + 1] == '/' || std::isspace((unsigned char)tag[n + 1]);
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
// past an element at `a` (its tag's ">" at gt) whose content is drawn only where something refers to it - its text not
// where it stands; a when it is drawn where it is
inline size_t svgPastDefinition(const std::string& svg, size_t a, size_t gt)
{
    if (svg[gt - 1] == '/') return a;
    for (const std::string_view name : { "defs", "clipPath", "mask", "pattern" }) {
        const char after = svg.compare(a + 1, name.size(), name) == 0 ? svg[a + 1 + name.size()] : '\0';
        if (after == '>' || std::isspace((unsigned char)after)) return std::min(svgClosingEnd(svg, std::string(name), gt), svg.size());
    }
    return a;
}
// an SVG fragment's <text> elements taken out (the SVG renderer draws no text): each drawn by the canvas instead, one span
// for each stretch of text in it - its own and its <tspan>s', each with what it inherits
inline std::vector<SvgText> takeTexts(std::string& svg)
{
    std::vector<SvgText> out;
    if (svg.find("<text") == std::string::npos) return out;   // (most drawings: nothing to read)
    std::vector<SvgTextFrame> frames(1);
    for (size_t a = svg.find('<'); a != std::string::npos; a = svg.find('<', a)) {
        const size_t gt = svg.find('>', a);
        if (gt == std::string::npos) break;
        if (const size_t past = svgPastDefinition(svg, a, gt); past != a) {
            a = past;
            continue;
        }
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
}
