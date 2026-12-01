#include "SvgWrite.h"
#include "Backdrop.h"
#include "LayerFilter.h"
#include "GradientRepeat.h"
#include "CoreDetail.h"
#include "SlotPlaceholder.h"
#include "Blend.h"
#include "Dither.h"
#include "Snap.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <numbers>

namespace ooidget {

using json = nlohmann::json;
using detail::alphaOf;
using detail::boundsOf;
using detail::colourOf;
using detail::narrow;
using detail::moved;
using detail::offset;
using Pts = std::vector<float>;

namespace {
constexpr char kField = '\x1f', kRecord = '\x1e';

std::string hex(uint32_t rgb)
{
    char h[8];
    std::snprintf(h, sizeof h, "#%06x", (unsigned)(rgb & 0xffffff));
    return h;
}

// <digits> (d.ddd's, no point) times 10^exp, in fixed notation: 0.000ddd, ddd000 or dd.d
std::string fixedFromDigits(bool neg, const std::string& d, int exp)
{
    const int n = (int)d.size(), point = exp + 1;   // (the digits before the point)
    std::string o = neg ? "-" : "";
    if (point <= 0) return o + "0." + std::string(-point, '0') + d;
    if (point >= n) return o + d + std::string(point - n, '0');
    return o + d.substr(0, point) + "." + d.substr(point);
}
// a number as ECMAScript writes one: as short as holds it (the fewest significant digits that read back as it, in fixed
// notation - std::to_chars(chars_format::fixed)'s, which libc++ has only from macOS 13.3 on)
std::string jsNum(double v)
{
    if (v == std::floor(v) && std::abs(v) < 1e15) return std::to_string((long long)v);
    if (!std::isfinite(v)) return std::isnan(v) ? "nan" : v < 0 ? "-inf" : "inf";
    char b[400];
    if (v == std::floor(v)) {   // (a whole number from 1e15 on: every digit, as to_chars writes it)
        std::snprintf(b, sizeof b, "%.0f", v);
        return b;
    }
    for (int p = 0; p < 17; ++p) {
        std::snprintf(b, sizeof b, "%.*e", p, v);
        if (std::strtod(b, nullptr) == v) break;
    }
    std::string d;   // ("-d.ddde+xx": the digits, then the exponent; the point is the locale's)
    const char* c = b + (*b == '-');
    for (; *c && *c != 'e'; ++c)
        if (*c >= '0' && *c <= '9') d += *c;
    return fixedFromDigits(v < 0, d, std::atoi(c + 1));
}
std::string jsText(const json& j)
{
    if (j.is_number()) return jsNum(j.get<double>());
    if (j.is_string()) return j.get<std::string>();
    return j.dump();
}
double jsNumber(const json& j) { return j.is_number() ? j.get<double>() : 0; }

std::string esc(std::string_view s)
{
    std::string o;
    o.reserve(s.size());
    for (const char ch : s) {
        if (ch == '&') o += "&amp;";
        else if (ch == '<') o += "&lt;";
        else if (ch == '>') o += "&gt;";
        else if ((unsigned char)ch >= 0x20 || ch == '\t' || ch == '\n' || ch == '\r') o += ch;   // (none of the records' marks)
    }
    return o;
}
std::string attr(std::string_view s)
{
    std::string o;
    for (const char ch : esc(s)) {
        if (ch == '"') o += "&quot;";
        else o += ch;
    }
    return o;
}

std::string cssFamily(const std::string& font)
{
    const std::string fallback = "Inter, system-ui, sans-serif";
    if (font.empty()) return fallback;
    return (font.find_first_of(",'\"") != std::string::npos ? font : "'" + font + "'") + ", " + fallback;
}
std::string familyAttr(const std::string& font)
{
    std::string o = attr(cssFamily(font));
    size_t at = 0;
    while ((at = o.find("&quot;", at)) != std::string::npos) o.replace(at, 6, "'");
    return o;
}
std::string stretchOf(const json& st)
{
    static const char* words[] = { "", "ultra-condensed", "extra-condensed", "condensed", "semi-condensed", "normal", "semi-expanded", "expanded", "extra-expanded", "ultra-expanded" };
    if (st.is_number()) {
        const int k = st.get<int>();
        return k >= 0 && k < 10 ? words[k] : "normal";
    }
    return st.is_string() && !st.get_ref<const std::string&>().empty() ? st.get<std::string>() : "normal";
}
std::string axesStyle(const json& axes)
{
    if (!axes.is_object() || axes.empty()) return {};
    std::string o = ";font-variation-settings:";
    bool first = true;
    for (const auto& [k, v] : axes.items()) {
        o += (first ? "'" : ",'") + k + "' " + jsText(v);
        first = false;
    }
    return o;
}
std::string scaled(float z, std::string inner)   // (made at its design size, then scaled, as the reference: the same glyphs)
{ return z == 1 || inner.empty() ? inner : "<g transform=\"scale(" + jsNum(z) + ")\">" + inner + "</g>"; }
std::string stopsSvg(const json& stops)   // ([offset, colour, alpha?]; its offset to 1e-5: a sampled gradient's stops a few thousandths apart)
{
    std::string o;
    for (const auto& t : stops)
        if (t.is_array() && t.size() >= 2) {
            char ob[24];
            std::snprintf(ob, sizeof ob, "%.5f", t[0].get<float>());
            const auto [rgb, alpha] = detail::colourAndAlphaOf(t[1], 0);
            o += "<stop offset=\"" + std::string(ob) + "\" stop-color=\"" + hex(rgb) + "\" stop-opacity=\"" + svgNum((t.size() > 2 ? t[2].get<float>() : 1.f) * alpha) + "\"/>";
        }
    return o;
}
// ids made unique to their op: every id, and what refers to one
std::string scopeIds(const std::string& svg, const std::string& prefix)
{
    std::string o;
    o.reserve(svg.size() + 32);
    static const char* const marks[] = { "id=\"", "url(#", "href=\"#" };
    for (size_t i = 0; i < svg.size();) {
        bool hit = false;
        for (const char* m : marks) {
            const size_t len = std::char_traits<char>::length(m);
            if (svg.compare(i, len, m) != 0) continue;
            if (m[0] == 'i' && i > 0 && svg[i - 1] != ' ') continue;   // (an attribute named id, not grid="...")
            o.append(m, len);
            o += prefix;
            i += len;
            hit = true;
            break;
        }
        if (!hit) o += svg[i++];
    }
    return o;
}
// n thousandths (n >= 0) written with three decimal places, a minus sign before them when neg
std::string thousandths(long long n, bool neg)
{
    char b[48];
    char *e = b + sizeof b, *p = e;
    *--p = 0;
    for (int d = 0; d < 3; ++d) {
        *--p = char('0' + n % 10);
        n /= 10;
    }
    *--p = '.';
    do {
        *--p = char('0' + n % 10);
        n /= 10;
    } while (n);
    if (neg) *--p = '-';
    return p;
}
// a number written with three decimal places, its trailing zeros (and then its point) dropped; no -0
std::string trimmedNum(std::string t)
{
    while (t.size() > 1 && t.back() == '0') t.pop_back();
    if (t.back() == '.') t.pop_back();
    return t == "-0" ? std::string("0") : t;
}
}

std::string svgNum(double v)
{
    // (thousandths as whole numbers: printf's %.3f, without its long doubles - software on wasm, most of a path's cost; a tie's rounding, and a large or odd value, left to it)
    const double k = v * 1000, whole = std::floor(k), part = k - whole;
    if (std::abs(k) < 1e15 && std::abs(part - .5) > 1e-4) {
        long long n = (long long)whole + (part > .5 ? 1 : 0);
        const bool neg = n < 0 || std::signbit(v);
        if (n < 0) n = -n;
        return trimmedNum(thousandths(n, neg));
    }
    char b[48];
    std::snprintf(b, sizeof b, "%.3f", v);
    return trimmedNum(b);
}
std::string svgPathD(const Pts& q, const std::vector<uint32_t>& contours, bool closed)
{
    std::string d;
    d.reserve(q.size() * 8);
    size_t next = 0;
    for (size_t i = 0; i + 1 < q.size(); i += 2) {
        const bool starts = i == 0 || (next < contours.size() && contours[next] == i);
        if (starts && i) {
            if (closed) d += 'Z';
            ++next;
        }
        d += starts ? 'M' : 'L';
        d += svgNum(q[i]);
        d += ' ';
        d += svgNum(q[i + 1]);
    }
    return d + (closed ? "Z" : "");
}
json svgEffectTurned(json e, float turn)
{
    if (turn != 0 && (e.contains("x") || e.contains("y"))) {
        const float q = turn * std::numbers::pi_v<float> / 180, cq = std::cos(q), sq = std::sin(q), x = e.value("x", 0.f), y = e.value("y", 0.f);
        e["x"] = cq * x + sq * y;
        e["y"] = -sq * x + cq * y;
    }
    return e;
}

SvgDithered svgDithered(const json& e, const Pts& P, Rect bl, float zoom, float opacity, const SvgDevice& dv, const float* under)
{
    ooidget_ui::dither::Spec sp;
    if (dv.scale <= 0 || P.size() < 2 || !ooidget_ui::dither::computed(e, sp)) return {};
    const double k = (double)zoom * dv.scale;   // (units to device pixels)
    // (turned: the outline as the screen has it - its gradient stays on the screen, as its light does - the image made there)
    Pts screen = P;
    if (dv.turn != 0) {
        const double q = dv.turn * std::numbers::pi / 180, cq = std::cos(q), sq = std::sin(q);
        for (size_t i = 0; i + 1 < screen.size(); i += 2) {
            const double x = P[i] - dv.tcx, y = P[i + 1] - dv.tcy;
            screen[i] = (float)(dv.tcx + cq * x - sq * y);
            screen[i + 1] = (float)(dv.tcy + sq * x + cq * y);
        }
    }
    const Rect b = boundsOf(screen);
    const int ix = (int)std::floor(b.x * k + dv.ox), iy = (int)std::floor(b.y * k + dv.oy), W = (int)std::ceil((b.x + b.w) * k + dv.ox) - ix, H = (int)std::ceil((b.y + b.h) * k + dv.oy) - iy;
    if (W <= 0 || H <= 0 || (double)W * H > 16e6) return {};
    // (made once for its gradient, place and size: kept, a few hundred, the oldest dropped)
    static std::unordered_map<uint64_t, std::string> made;
    static std::mutex mu;
    const uint64_t key =
        hashMix(detail::hashJson(e), hashText(std::to_string(ix) + "," + std::to_string(iy) + "," + std::to_string(W) + "," + std::to_string(H) + "|" + std::to_string(bl.x * k + dv.ox) + "," +
                                              std::to_string(bl.y * k + dv.oy) + "," + std::to_string(bl.w * k) + "," + std::to_string(bl.h * k) + "|" + std::to_string(opacity) +
                                              (under ? "|" + std::to_string(under[0]) + "," + std::to_string(under[1]) + "," + std::to_string(under[2]) : std::string())));
    std::string url;
    {
        std::lock_guard lock(mu);
        if (const auto it = made.find(key); it != made.end()) url = it->second;
    }
    if (url.empty()) {
        const auto px = ooidget_ui::dither::pixels(e, bl.x * k + dv.ox, bl.y * k + dv.oy, bl.w * k, bl.h * k, ix, iy, W, H, opacity, sp, under);
        url = ooidget_ui::dither::pngDataUrl(px, W, H);
        std::lock_guard lock(mu);
        if (made.size() > 256) made.clear();
        made[key] = url;
    }
    return { url, { (float)((ix - dv.ox) / k), (float)((iy - dv.oy) / k), (float)(W / k), (float)(H / k) }, dv.turn != 0 ? screen : Pts() };
}

float svgSnapped(Pts& centre, float width, float zoom, const SvgDevice& dv, bool closed = true, const std::vector<uint32_t>& contours = {})
{
    const ooidget_ui::snap::Map m{ (double)zoom * dv.scale, dv.ox, dv.oy };
    const int dw = ooidget_ui::snap::deviceWidth(width, m);
    std::vector<double> xy(centre.begin(), centre.end());
    if (closed || contours.empty()) ooidget_ui::snap::points(xy, closed, dw, m);
    else {
        size_t start = 0;
        for (size_t i = 0; i <= contours.size(); ++i) {
            const size_t end = i < contours.size() ? contours[i] : xy.size();
            std::vector<double> part(xy.begin() + start, xy.begin() + end);
            ooidget_ui::snap::points(part, false, dw, m);
            std::copy(part.begin(), part.end(), xy.begin() + start);
            start = end;
        }
    }
    for (size_t k = 0; k < xy.size(); ++k) centre[k] = (float)xy[k];
    return (float)(dw / m.s);
}

namespace {
// what an effect paints with: its colour or gradient (paint) at its opacity (a); a shadow's or a glow's offset (none for a
// glow), its spread and its blur's sigma (sd)
struct EffectInk {
    std::string paint;
    float a, ox, oy, sp, sd;
};

// svgShapeEffects' stages: each effect of a shape in turn, written into r over its outline P and its box bl
struct ShapeEffectsWriter {
    const Pts& P;
    Rect bl;
    float zoom;
    const std::string& prefix;   // (its ids')
    const std::string& unturn;
    const SvgFieldImage& fieldImage;
    const std::vector<uint32_t>& contours;
    const SvgDevice& device;
    bool closed;
    std::string d, clip;   // (the outline's path data; its clip's id, the clip written when an effect used it)
    SvgEffects r;
    bool clipUsed = false;
    int k = 0, index = 0;   // (the next id's number; the effect's place in the list, from 1)
    ooidget_ui::dither::Under under;   // (the layer's own flat colour so far: what a dithered gradient goes over)

    static std::string f(double v) { return svgNum(v); }
    // (a blur's region: what it blurs and 3 sigma round it, past which it shows nothing - less for it to fill each time)
    void blurF(const std::string& id, float sd, const Rect& of)
    {
        const float m = 3 * sd + 1;
        r.defs += "<filter id=\"" + id + "\" x=\"" + f(of.x - m) + "\" y=\"" + f(of.y - m) + "\" width=\"" + f(of.w + 2 * m) + "\" height=\"" + f(of.h + 2 * m) +
                  "\" filterUnits=\"userSpaceOnUse\"><feGaussianBlur stdDeviation=\"" + f(sd) + "\"/></filter>";
    }
    // the opening of a group clipped to the outline (the clip then written): what follows it, and "</g>", appended to it
    std::string clipOpen()
    {
        clipUsed = true;
        return "<g clip-path=\"url(#" + clip + ")\">";
    }
    void effect(const json& e)
    {
        ++index;
        const std::string ty = e.value("type", std::string());
        if (ty == "fill" && e.contains("field")) {   // (its pixels made elsewhere, then an image in it, clipped)
            field(e);
            return;
        }
        const std::string id = prefix + "e" + std::to_string(k++);
        if ((ty == "blur" || ty == "adjust") && !r.out.empty() && r.out.find(kSvgUnturned) == std::string::npos) {   // (what the layer painted so far, filtered as one)
            layerFilter(e, ty, id);
            return;
        }
        if (ty == "fill" && e.contains("grain") && e["grain"].is_object()) {   // (its fill as any, then its noise over it, inside the outline)
            grain(e, id);
            return;
        }
        painted(e, ty, id);
    }
    void field(const json& e)
    {
        if (!fieldImage) return;
        const std::string name = fieldImage(e, index);
        if (name.empty()) return;
        clipUsed = true;
        ++k;
        r.out += "<g clip-path=\"url(#" + clip + ")\" opacity=\"" + f(e.value("opacity", 1.f) * alphaOf(e.value("color", json()))) + "\"><image x=\"" + f(bl.x) + "\" y=\"" + f(bl.y) + "\" width=\"" +
                 f(bl.w) + "\" height=\"" + f(bl.h) + "\" preserveAspectRatio=\"none\" href=\"" + name + "\"/></g>";
    }
    void layerFilter(const json& e, const std::string& ty, const std::string& id)
    {
        const Rect pb = boundsOf(P);
        const float sd = ty == "blur" ? std::max(0.f, e.value("radius", 0.f)) / 2 : 0.f, m = 3 * sd + 64;   // (all its effects can reach)
        std::string prims;
        if (ty == "blur") {
            if (sd < .25f) return;
            prims = "<feGaussianBlur stdDeviation=\"" + f(sd) + "\"/>";
        } else {
            const auto mx = ooidget_ui::layerfilter::adjust(e.value("brightness", 1.f), e.value("contrast", 1.f), e.value("saturate", 1.f), e.value("hueRotate", 0.f), e.value("invert", 0.f),
                                                            e.value("grayscale", 0.f));
            std::string values;
            for (size_t q = 0; q < mx.size(); ++q) values += (q ? " " : "") + f(mx[q]);
            prims = "<feColorMatrix type=\"matrix\" values=\"" + values + "\"/>";
        }
        r.defs += "<filter id=\"" + id + "x\" filterUnits=\"userSpaceOnUse\" color-interpolation-filters=\"sRGB\" x=\"" + f(pb.x - m) + "\" y=\"" + f(pb.y - m) + "\" width=\"" + f(pb.w + 2 * m) +
                  "\" height=\"" + f(pb.h + 2 * m) + "\">" + prims + "</filter>";
        r.out = "<g filter=\"url(#" + id + "x)\">" + r.out + "</g>";
        if (ty == "blur" && e.value("edge", std::string()) == "clamp") r.out = clipOpen() + r.out + "</g>";
    }
    void grain(const json& e, const std::string& id)
    {
        json base = e;
        base.erase("grain");
        if (base.contains("color") || base.contains("linear") || base.contains("radial") || base.contains("conic") || base.contains("field")) {
            const SvgEffects fill = svgShapeEffects({ base }, P, bl, zoom, id + "b", unturn, fieldImage, contours, device);
            r.defs += fill.defs;
            r.out += fill.out;
        }
        const json& g = e["grain"];
        const Rect pb = boundsOf(P);
        const float size = std::max(1e-3f, g.value("size", 1.f)), amount = std::clamp(g.value("amount", .05f), 0.f, 1.f);
        const bool mono = g.value("mono", true);
        // (its noise in the component's own units wherever this document starts - one written from a frame's corner is moved
        // back for it: the same grain on the page and in the window)
        const double ou = device.scale > 0 ? device.ox / (zoom * device.scale) : 0, ov = device.scale > 0 ? device.oy / (zoom * device.scale) : 0;
        r.defs += "<filter id=\"" + id + "n\" filterUnits=\"userSpaceOnUse\" color-interpolation-filters=\"sRGB\" x=\"" + f(pb.x + ou) + "\" y=\"" + f(pb.y + ov) + "\" width=\"" + f(pb.w) +
                  "\" height=\"" + f(pb.h) +
                  "\">"
                  "<feTurbulence type=\"fractalNoise\" baseFrequency=\"" +
                  f(1 / (2 * size)) + "\" numOctaves=\"2\" seed=\"" + std::to_string(g.value("seed", 0)) +
                  "\" stitchTiles=\"noStitch\"/>"
                  "<feColorMatrix type=\"matrix\" values=\"" +
                  std::string(mono ? "1 0 0 0 0 1 0 0 0 0 1 0 0 0 0" : "1 0 0 0 0 0 1 0 0 0 0 0 1 0 0") + " 0 0 0 0 1\"/></filter>";
        r.out += clipOpen() + "<g transform=\"translate(" + f(-ou) + " " + f(-ov) + ")\"><rect x=\"" + f(pb.x + ou) + "\" y=\"" + f(pb.y + ov) + "\" width=\"" + f(pb.w) + "\" height=\"" + f(pb.h) +
                 "\" filter=\"url(#" + id + "n)\" opacity=\"" + f(amount) + "\"/></g></g>";
    }
    static EffectInk inkOf(const json& e, const std::string& ty)
    {
        const bool glow = ty == "outerGlow" || ty == "innerGlow";
        const auto [rgb, alpha] = detail::colourAndAlphaOf(e.value("color", json()), 0);   // (none: black)
        const float a = e.value("opacity", 1.f) * alpha;
        const float ox = glow ? 0.f : e.value("x", 0.f), oy = glow ? 0.f : e.value("y", 0.f), sp = e.value("spread", 0.f), sd = e.value("blur", 0.f) / 2;
        return { hex(rgb), a, ox, oy, sp, sd };
    }
    // a fill, a gradient, a shadow, a glow or a stroke, in its ink
    void painted(const json& e, const std::string& ty, const std::string& id)
    {
        EffectInk ink = inkOf(e, ty);
        if (ty == "fill" && ditheredFill(e, ink.a, id)) return;
        if (ty == "fill" || ty == "stroke") gradient(e, id, ink.paint);
        if (ty == "fill" && e.contains("conic")) conic(e, ink.a);
        else if (ty == "fill") r.out += "<path d=\"" + d + "\" fill=\"" + ink.paint + "\" opacity=\"" + f(ink.a) + "\"/>";
        else if (ty == "dropShadow" || ty == "outerGlow") dropShadow(e, id, ink);
        else if (ty == "innerShadow" || ty == "innerGlow") innerShadow(id, ink);
        else if (ty == "stroke") stroke(e, ink);
    }
    // (dithered: its pixels, exactly on the device's, clipped - the window's same pixels; turned, turned back onto them);
    // false when it is not dithered
    bool ditheredFill(const json& e, float a, const std::string& id)
    {
        const SvgDithered dd = svgDithered(e, P, bl, zoom, a, device, under.get());
        if (dd.url.empty()) return false;
        const std::string image = "<image x=\"" + f(dd.at.x) + "\" y=\"" + f(dd.at.y) + "\" width=\"" + f(dd.at.w) + "\" height=\"" + f(dd.at.h) +
                                  "\" preserveAspectRatio=\"none\" style=\"image-rendering:pixelated\" href=\"" + dd.url + "\"/>";
        if (dd.screen.empty()) {
            r.out += clipOpen() + image + "</g>";
            return true;
        }
        // (turned: outside the turn, clipped by the outline as the screen has it - no turn and its inverse composed over it)
        const std::string sc = id + "s";
        r.defs += "<clipPath id=\"" + sc + "\"><path d=\"" + svgPathD(dd.screen) + "\"/></clipPath>";
        r.out += std::string(1, kSvgUnturned) + "<g clip-path=\"url(#" + sc + ")\">" + image + "</g>" + std::string(1, kSvgTurned);
        return true;
    }
    // (a gradient across the box: a linear's CSS angle, a radial's centre and radii) - its definition, and paint its url
    void gradient(const json& e, const std::string& id, std::string& paint)
    {
        if (e.contains("linear")) {
            const json g = ooidget_ui::gradient::expanded(e["linear"], false);
            const float an = g.value("angle", 180.f) * std::numbers::pi_v<float> / 180, dx = std::sin(an), dy = -std::cos(an);   // (repeated: as plain stops)
            const float len = std::abs(bl.w * dx) + std::abs(bl.h * dy), cx = bl.x + bl.w / 2, cy = bl.y + bl.h / 2;
            r.defs += "<linearGradient id=\"" + id + "g\" gradientUnits=\"userSpaceOnUse\"" + (unturn.empty() ? std::string() : " gradientTransform=\"" + unturn + "\"") + " x1=\"" +
                      f(cx - dx * len / 2) + "\" y1=\"" + f(cy - dy * len / 2) + "\" x2=\"" + f(cx + dx * len / 2) + "\" y2=\"" + f(cy + dy * len / 2) + "\">" +
                      stopsSvg(g.value("stops", json::array())) + "</linearGradient>";
            paint = "url(#" + id + "g)";
        } else if (e.contains("radial")) {
            const json g = ooidget_ui::gradient::expanded(e["radial"], true);
            const float rx = g.value("rx", .5f) * bl.w, ry = g.value("ry", .5f) * bl.h, cx = bl.x + g.value("cx", .5f) * bl.w, cy = bl.y + g.value("cy", .5f) * bl.h;
            r.defs += "<radialGradient id=\"" + id + "g\" gradientUnits=\"userSpaceOnUse\" cx=\"" + f(cx) + "\" cy=\"" + f(cy) + "\" r=\"" + f(rx) + "\" gradientTransform=\"" + unturn +
                      (unturn.empty() ? "" : " ") + "translate(" + f(cx) + " " + f(cy) + ") scale(1 " + f(ry / (rx != 0 ? rx : 1)) + ") translate(" + f(-cx) + " " + f(-cy) + ")\">" +
                      stopsSvg(g.value("stops", json::array())) + "</radialGradient>";
            paint = "url(#" + id + "g)";
        }
    }
    // (CSS conic-gradient itself, clipped to the shape)
    void conic(const json& e, float a)
    {
        const json& g = e["conic"];
        std::string css;
        for (const auto& t : g.value("stops", json::array()))
            if (t.is_array() && t.size() >= 2) {
                const auto [rgb, alpha] = detail::colourAndAlphaOf(t[1], 0);
                const float al = (t.size() > 2 ? t[2].get<float>() : 1.f) * alpha;
                css += (css.empty() ? "" : ",") + std::string("rgba(") + std::to_string((rgb >> 16) & 255) + "," + std::to_string((rgb >> 8) & 255) + "," + std::to_string(rgb & 255) + "," + f(al) +
                       ") " + f(t[0].get<float>() * 100) + "%";
            }
        clipUsed = true;
        r.out += "<g clip-path=\"url(#" + clip + ")\" opacity=\"" + f(a) + "\"><foreignObject data-scale=\"" + f(zoom) + "\" x=\"" + f(bl.x) + "\" y=\"" + f(bl.y) + "\" width=\"" + f(bl.w) +
                 "\" height=\"" + f(bl.h) + "\"><div xmlns=\"http://www.w3.org/1999/xhtml\" style=\"width:100%;height:100%;background:conic-gradient(from " + f(g.value("from", 0.f)) + "deg at " +
                 f(g.value("cx", .5f) * 100) + "% " + f(g.value("cy", .5f) * 100) + "%, " + css + ")\"></div></foreignObject></g>";
    }
    // (its outline grown by its spread, moved where the light throws it, blurred)
    void dropShadow(const json& e, const std::string& id, const EffectInk& ink)
    {
        const Pts grown = moved(offset(P, ink.sp), ink.ox, ink.oy);
        if (ink.sd >= .25f) blurF(id + "f", ink.sd, boundsOf(grown));
        const std::string shadow = "<path d=\"" + svgPathD(grown) + "\" fill=\"" + ink.paint + "\" opacity=\"" + f(ink.a) + "\"" + (ink.sd >= .25f ? " filter=\"url(#" + id + "f)\"" : "") + "/>";
        if (e.value("knockout", false)) {   // (knocked out: painted only outside the shape - clipped to all its blur reaches but the outline)
            const Rect gb = boundsOf(grown), all = boundsOf(P);
            const float m = 3 * ink.sd + 2;
            const float x0 = std::min(gb.x, all.x) - m, y0 = std::min(gb.y, all.y) - m, x1 = std::max(gb.x + gb.w, all.x + all.w) + m, y1 = std::max(gb.y + gb.h, all.y + all.h) + m;
            r.defs += "<clipPath id=\"" + id + "k\"><path clip-rule=\"evenodd\" d=\"M" + f(x0) + " " + f(y0) + "H" + f(x1) + "V" + f(y1) + "H" + f(x0) + "Z" + d + "\"/></clipPath>";
            r.out += "<g clip-path=\"url(#" + id + "k)\">" + shadow + "</g>";
        } else r.out += shadow;
    }
    // (inside it: all outside its hole - shrunk by the spread, moved - blurred, clipped to it)
    void innerShadow(const std::string& id, const EffectInk& ink)
    {
        const Rect bb = boundsOf(P);
        const float pad = 3 * ink.sd + std::abs(ink.ox) + std::abs(ink.oy) + 2;
        const Rect hf{ bb.x - pad, bb.y - pad, bb.w + 2 * pad, bb.h + 2 * pad };
        if (ink.sd >= .25f) blurF(id + "f", ink.sd, hf);
        const std::string holeD = "M" + f(hf.x) + " " + f(hf.y) + "H" + f(hf.x + hf.w) + "V" + f(hf.y + hf.h) + "H" + f(hf.x) + "Z" + svgPathD(moved(offset(P, -ink.sp), ink.ox, ink.oy));
        r.out +=
            clipOpen() + "<path d=\"" + holeD + "\" fill-rule=\"evenodd\" fill=\"" + ink.paint + "\" opacity=\"" + f(ink.a) + "\"" + (ink.sd >= .25f ? " filter=\"url(#" + id + "f)\"" : "") + "/></g>";
    }
    // (along the outline: inside it, centred on it, or outside it)
    void stroke(const json& e, const EffectInk& ink)
    {
        float sw = e.value("width", 1.f);
        const std::string pos = e.value("position", std::string("inside"));
        const float in = closed ? svgStrokeMid(pos, sw) - e.value("inset", 0.f) : 0.f;   // (its centre line: where position puts it, moved in by its inset)
        Pts centre = in != 0 ? offset(P, in) : P;
        if (device.hairline && device.scale > 0 && unturn.empty()) {   // (snapped: on the device's pixels, whole ones wide - its ring filled, as the window fills it)
            sw = svgSnapped(centre, sw, zoom, device, closed, contours);
            if (!closed) {
                r.out += "<path d=\"" + svgPathD(centre, contours, false) + "\" fill=\"none\" stroke=\"" + ink.paint + "\" stroke-width=\"" + f(sw) + "\" opacity=\"" + f(ink.a) +
                         "\" stroke-linejoin=\"miter\"/>";
                return;
            }
            const std::vector<double> c(centre.begin(), centre.end());
            const auto ring = [](const std::vector<double>& v) { return svgPathD(Pts(v.begin(), v.end())); };
            r.out += "<path d=\"" + ring(ooidget_ui::snap::mitred(c, sw / 2)) + ring(ooidget_ui::snap::mitred(c, -sw / 2)) + "\" fill-rule=\"evenodd\" fill=\"" + ink.paint + "\" opacity=\"" +
                     f(ink.a) + "\"/>";
        } else
            r.out += "<path d=\"" + (in != 0 ? svgPathD(centre) : d) + "\" fill=\"none\" stroke=\"" + ink.paint + "\" stroke-width=\"" + f(sw) + "\" opacity=\"" + f(ink.a) + "\" stroke-linejoin=\"" +
                     (closed ? "round" : "miter") + "\"/>";
    }
};
}

SvgEffects svgShapeEffects(const std::vector<json>& effects, const Pts& P, Rect bl, float zoom, const std::string& prefix, const std::string& unturn, const SvgFieldImage& fieldImage,
                           const std::vector<uint32_t>& contours, const SvgDevice& device, bool closed)
{
    ShapeEffectsWriter w{ P, bl, zoom, prefix, unturn, fieldImage, contours, device, closed, svgPathD(P, contours, closed), prefix + "c" };
    const json* prev = nullptr;   // (the effect before: its flat colour goes under the next)
    for (const auto& e : effects) {
        if (prev) w.under.after(*prev);
        prev = &e;
        w.effect(e);
    }
    if (w.clipUsed) w.r.defs += "<clipPath id=\"" + w.clip + "\"><path d=\"" + w.d + "\"/></clipPath>";
    return std::move(w.r);
}

std::string svgShapeGroup(float z, float turn, float cx, float cy, float alpha, const SvgEffects& e)
{
    if (turn != 0 && e.out.find(kSvgUnturned) != std::string::npos) {   // (a stretch outside its turn: the turn a group of its own, closed round it)
        const std::string rotate = "<g transform=\"rotate(" + svgNum(turn) + " " + svgNum(cx) + " " + svgNum(cy) + ")\">";
        std::string out;
        out.reserve(e.out.size() + 64);
        for (const char ch : e.out) out += ch == kSvgUnturned ? std::string("</g>") : ch == kSvgTurned ? rotate : std::string(1, ch);
        return "<g transform=\"scale(" + jsNum(z) + ")\"><g" + (alpha < 1 ? " opacity=\"" + svgNum(alpha) + "\"" : std::string()) + ">" +
               (e.defs.empty() ? std::string() : "<defs>" + e.defs + "</defs>") + rotate + out + "</g></g></g>";
    }
    return "<g transform=\"scale(" + jsNum(z) + ")" + (turn != 0 ? " rotate(" + svgNum(turn) + " " + svgNum(cx) + " " + svgNum(cy) + ")" : std::string()) + "\"><g" +
           (alpha < 1 ? " opacity=\"" + svgNum(alpha) + "\"" : std::string()) + ">" + (e.defs.empty() ? std::string() : "<defs>" + e.defs + "</defs>") + e.out + "</g></g>";
}

std::string svgBackdrop(const json& e, const Pts& screen, float zoom, const std::string& id, const std::string& scene, float pixelScale)
{
    if (scene.empty() || screen.size() < 6) return {};
    const auto sp = ooidget_ui::backdrop::of(e);
    const auto m = ooidget_ui::backdrop::matrix(sp);
    const auto f = [](double v) { return svgNum(v); };
    const std::string d = svgPathD(screen);
    const Rect bb = boundsOf(screen);
    const float sd = sp.blur / 2 * zoom, pad = 3 * sd + 1;
    std::string values;
    for (size_t k = 0; k < m.size(); ++k) values += (k ? " " : "") + f(m[k]);
    // (refraction: the runtime's displacement map over the outline's bounds, one sample a device pixel - an image in the filter)
    std::string refract;
    if (sp.refract > 0) {
        const double step = pixelScale > 0 ? 1.0 / pixelScale : 1.0, amount = sp.refract * zoom, scale = 2 * amount;
        const int W = std::max(1, (int)std::ceil(bb.w / step)), H = std::max(1, (int)std::ceil(bb.h / step));
        const auto map = ooidget_ui::backdrop::refractionMap(screen, bb.x, bb.y, step, W, H, amount, sp.refractWidth * zoom);
        refract = "<feImage x=\"" + f(bb.x) + "\" y=\"" + f(bb.y) + "\" width=\"" + f(W * step) + "\" height=\"" + f(H * step) + "\" preserveAspectRatio=\"none\" href=\"" +
                  ooidget_ui::dither::pngDataUrl(map, W, H) +
                  "\" result=\"m\"/>"
                  "<feDisplacementMap in=\"c\" in2=\"m\" scale=\"" +
                  f(scale) + "\" xChannelSelector=\"R\" yChannelSelector=\"G\"/>";
    }
    std::string out = "<clipPath id=\"" + id + "c\"><path d=\"" + d +
                      "\"/></clipPath>"
                      "<filter id=\"" +
                      id + "f\" filterUnits=\"userSpaceOnUse\" color-interpolation-filters=\"sRGB\" x=\"" + f(bb.x - pad) + "\" y=\"" + f(bb.y - pad) + "\" width=\"" + f(bb.w + 2 * pad) +
                      "\" height=\"" + f(bb.h + 2 * pad) + "\">" + (sd >= .25f ? "<feGaussianBlur stdDeviation=\"" + f(sd) + "\"/>" : std::string()) + "<feColorMatrix type=\"matrix\" values=\"" +
                      values + "\" result=\"c\"/>" + refract +
                      "</filter>"
                      "<g clip-path=\"url(#" +
                      id + "c)\"><g filter=\"url(#" + id + "f)\">" + scene + "</g>";
    if (!sp.tint.empty() && sp.tintOpacity > 0) {
        const auto [rgb, alpha] = detail::colourAndAlphaOf(json(sp.tint), 0);
        out += "<path d=\"" + d + "\" fill=\"" + hex(rgb) + "\" opacity=\"" + f(sp.tintOpacity * alpha) + "\"/>";
    }
    return out + "</g>";
}

std::string SvgWriter::shape(const ShapeOp& s, const std::string& id)
{
    const float z = s.zoom != 0 ? s.zoom : 1;
    Pts P = s.outline;
    for (float& v : P) v /= z;
    const Rect b{ s.box.x / z, s.box.y / z, s.box.w / z, s.box.h / z };
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    std::vector<json> es;
    es.reserve(s.effects.size());
    for (const auto& e : s.effects) es.push_back(svgEffectTurned(e, s.turn));
    const std::string unturn = s.turn != 0 ? "rotate(" + svgNum(-s.turn) + " " + svgNum(cx) + " " + svgNum(cy) + ")" : std::string();
    // (a field's picture at the page's density, two pixels a unit at most - the box's, in its units)
    const float density = std::min(2.f, pixelScale > 0 ? pixelScale : 1.f);
    const SvgFieldImage field =
        fieldImage ? SvgFieldImage([&](const json& e, int) { return fieldImage(e["field"], std::max(1, (int)std::lround(b.w * density)), std::max(1, (int)std::lround(b.h * density)), density); }) :
                     SvgFieldImage();
    std::string body = svgShapeGroup(z, s.turn, cx, cy, s.opacity, svgShapeEffects(es, P, b, z, id, unturn, field, s.contours, SvgDevice{ pixelScale, 0, 0, s.hairline, s.turn, cx, cy }, s.closed));
    for (const auto& e : s.effects)
        if (ooidget_ui::backdrop::is(e)) {   // (first, under the rest: the scene painted before it, filtered, in its outline)
            Pts screen = s.outline;
            if (s.turn != 0) {
                const float q = s.turn * std::numbers::pi_v<float> / 180, cq = std::cos(q), sq = std::sin(q), ox = cx * z, oy = cy * z;
                for (size_t i = 0; i + 1 < screen.size(); i += 2) {
                    const float x = s.outline[i] - ox, y = s.outline[i + 1] - oy;
                    screen[i] = ox + cq * x - sq * y;
                    screen[i + 1] = oy + sq * x + cq * y;
                }
            }
            const std::string glass = svgBackdrop(e, screen, z, id + "bd", backdrop, pixelScale);
            body = s.opacity < 1 ? "<g opacity=\"" + svgNum(s.opacity) + "\">" + glass + "</g>" + body : glass + body;
            break;
        }
    if (s.clipped)
        body = "<clipPath id=\"" + id + "p\"><rect x=\"" + svgNum(s.clip.x) + "\" y=\"" + svgNum(s.clip.y) + "\" width=\"" + svgNum(s.clip.w) + "\" height=\"" + svgNum(s.clip.h) +
               "\"/></clipPath><g clip-path=\"url(#" + id + "p)\">" + body + "</g>";
    return body;
}

namespace {
// a text layer's style as written: its font (its family as CSS, and as an attribute), weight, colour, alignment, and its
// opacity attribute ("" when it has none)
struct TextStyle {
    std::string font, css, family;
    int weight;
    std::string color, align, opa;
    bool italic = false;
};
TextStyle textStyleOf(const json& l, const TextOp& t)
{
    const bool bold = t.bold;
    TextStyle s;
    s.font = l.value("font", json()).is_string() ? l["font"].get<std::string>() : std::string();
    const int weightOf = l.contains("weight") && l["weight"].is_number() ? l["weight"].get<int>() : 0;
    s.weight = weightOf ? weightOf : bold ? detail::boldWeight : detail::normalWeight;
    s.italic = detail::flag(l, "italic");
    s.css = cssFamily(s.font);
    s.family = familyAttr(s.font);
    const std::string hex = detail::hexOf(l.value("color", json()));   // (as the core reads it, whatever colour it is written as)
    s.color = hex.empty() ? std::string(detail::defaultTextColour) : hex;
    s.align = attr(l.value("align", json()).is_string() ? l["align"].get<std::string>() : std::string("left"));
    s.opa = t.opacity < 1 ? " opacity=\"" + jsNum(t.opacity) + "\"" : std::string();
    return s;
}
// (a wrapped text's lines across its box, as CSS flex places them)
const char* flexAlign(TextOp::VAlign v) { return v == TextOp::VAlign::Top ? "flex-start" : v == TextOp::VAlign::Bottom ? "flex-end" : "center"; }
// a line's text as it fits its box's width bw: whole, or (too long for it) cut short with an ellipsis, as natively - as it
// is with no measure
std::string fittedText(SvgMeasure* measure, const std::wstring& text, const std::string& words, const std::string& fontCss, double bw)
{
    std::string shown = words;
    if (measure && !words.empty() && measure->width(fontCss, words) > bw + .5) {
        const std::wstring all(text);
        size_t n = all.size();
        for (; n > 0; --n) {
            shown = narrow(std::wstring_view(all).substr(0, n)) + "\xE2\x80\xA6";
            if (measure->width(fontCss, shown) <= bw) break;
        }
        if (n == 0) shown = "\xE2\x80\xA6";
    }
    return shown;
}
// a run's background boxes, appended to out
void runFills(std::string& out, const RunsOp& r, float z)
{
    for (const auto& f : r.fills)
        out += "<rect x=\"" + svgNum(f.r.x / z) + "\" y=\"" + svgNum(f.r.y / z) + "\" width=\"" + svgNum(f.r.w / z) + "\" height=\"" + svgNum(f.r.h / z) + "\"" +
               (f.radius != 0 ? " rx=\"" + svgNum(f.radius / z) + "\"" : std::string()) + " fill=\"" + hex(f.rgb) + "\"" + (f.alpha != 1 ? " opacity=\"" + svgNum(f.alpha) + "\"" : std::string()) +
               "/>";
}
// (a run's glyphs' attributes after their size: weight - its own, else bold's or normal's -, stretch and axes; made once a run)
std::string runAttributes(const json& st, bool bold)
{
    const auto w = st.find("weight");
    const int weight = w != st.end() && w->is_number() && w->get<int>() ? w->get<int>() : bold ? detail::boldWeight : detail::normalWeight;
    const std::string axes = axesStyle(st.value("axes", json()));
    const char* slant = detail::flag(st, "italic") ? "\" font-style=\"italic" : "";
    return std::string(slant) + "\" font-weight=\"" + std::to_string(weight) + "\" font-stretch=\"" + stretchOf(st.value("stretch", json())) + "\"" +
           (axes.empty() ? std::string() : " style=\"" + axes.substr(1) + "\"") + " fill=\"";
}
// a run's glyphs, each a text of its own in its run's style, appended to out - its family and attributes worked out once
// for each run and weight, not each glyph (a text area's thousands of glyphs)
void runGlyphs(std::string& out, const RunsOp& r, float z)
{
    const json none = json::object();
    std::vector<std::string> families(r.styles.size() + 1), attributes[2];
    for (auto& a : attributes) a.resize(r.styles.size() + 1);
    for (size_t i = 0; i < r.glyphs.size();) {   // (a surrogate pair: one glyph)
        const auto& g = r.glyphs[i];
        const size_t n = (((unsigned)g.ch & 0xfc00) == 0xd800 && i + 1 < r.glyphs.size()) ? 2 : 1;
        std::wstring ch;
        for (size_t k = 0; k < n; ++k) ch += r.glyphs[i + k].ch;
        i += n;
        const size_t run = std::min(g.run, r.styles.size());
        const json& st = run < r.styles.size() ? r.styles[run] : none;
        std::string& family = families[run];
        if (family.empty()) family = familyAttr(st.value("font", json()).is_string() ? st["font"].get<std::string>() : std::string());
        std::string& rest = attributes[g.bold][run];
        if (rest.empty()) rest = runAttributes(st, g.bold);
        out += "<text x=\"";
        out += svgNum(g.at.x / z);
        out += "\" y=\"";
        out += svgNum(g.baseline / z);
        out += "\" font-family=\"";
        out += family;
        out += "\" font-size=\"";
        out += svgNum(g.size / z);
        out += rest;
        out += hex(g.ink);
        out += "\">";
        out += esc(narrow(ch));
        out += "</text>";
    }
}
}

// (a text's baseline in its box, y and bh across, at size: its line box - the face's ascent and descent - centred, at the top or
// at the bottom; the baseline (ascent - descent) / 2 under the line box's centre. With no measure, Inter's)
double SvgWriter::lineBaseline(TextOp::VAlign valign, double y, double bh, double size, int weight, const std::string& css)
{
    constexpr double ascent = 1984. / 2048, descent = 494. / 2048;
    const std::string font = measure ? std::to_string(weight) + " 100px " + css : std::string();   // (asked of the page at 100px)
    const double below = measure ? measure->baseBelow(font) : (ascent - descent) / 2, box = (measure ? measure->lineBox(font) : ascent + descent) * size;
    const double centre = valign == TextOp::VAlign::Top ? y + box / 2 : valign == TextOp::VAlign::Bottom ? y + bh - box / 2 : y + bh / 2;
    return centre + below * size;
}

std::string SvgWriter::text(const TextOp& t, const json& l, float zoom)
{
    const float z = zoom != 0 ? zoom : 1;
    const double size = t.size / z, x = t.box.x / z, y = t.box.y / z, bw = t.box.w / z, bh = t.box.h / z;
    const TextStyle s = textStyleOf(l, t);
    const std::string words = narrow(t.text);
    if (t.wrap)
        return scaled(z, "<foreignObject x=\"" + svgNum(x) + "\" y=\"" + svgNum(y) + "\" width=\"" + svgNum(bw) + "\" height=\"" + svgNum(bh) + "\"" + s.opa +
                             "><div xmlns=\"http://www.w3.org/1999/xhtml\" style=\"height: 100%; display: flex; flex-direction: column; justify-content: " + flexAlign(t.valign) +
                             "; font: " + (s.italic ? "italic " : "") + std::to_string(s.weight) + " " + svgNum(size) + "px " + s.family + "; color: " + s.color +
                             "; line-height: 1.35; white-space: pre-line; text-align: " + s.align + "\">" + esc(words) + "</div></foreignObject>");
    const std::string fontCss = (s.italic ? "italic " : "") + std::to_string(s.weight) + " " + svgNum(size) + "px " + s.css;
    const std::string shown = fittedText(measure, t.text, words, fontCss, bw);
    const double tx = s.align == "center" ? x + bw / 2 : s.align == "right" ? x + bw : x;
    const char* anchor = s.align == "center" ? "middle" : s.align == "right" ? "end" : "start";
    const double cy = lineBaseline(t.valign, y, bh, size, s.weight, s.css);
    const std::string stretch = l.contains("stretch") && !l["stretch"].is_null() ? " font-stretch=\"" + stretchOf(l["stretch"]) + "\"" : std::string();
    const std::string common = std::string("text-anchor=\"") + anchor + "\" dominant-baseline=\"alphabetic\" style=\"font-optical-sizing:none" + axesStyle(l.value("axes", json())) +
                               "\" font-family=\"" + s.family + "\" font-size=\"" + svgNum(size) + "\" font-weight=\"" + std::to_string(s.weight) + "\"" + stretch +
                               (s.italic ? " font-style=\"italic\"" : "") + " fill=\"" + s.color + "\"" + s.opa;
    if (t.clip)
        return scaled(z, "<svg x=\"" + svgNum(x) + "\" y=\"" + svgNum(y) + "\" width=\"" + svgNum(std::max(0., bw)) + "\" height=\"" + svgNum(bh) + "\" overflow=\"hidden\"><text x=\"" +
                             svgNum(tx - x) + "\" y=\"" + svgNum(cy - y) + "\" " + common + ">" + esc(shown) + "</text></svg>");
    return scaled(z, "<text x=\"" + svgNum(tx) + "\" y=\"" + svgNum(cy) + "\" " + common + ">" + esc(shown) + "</text>");
}

std::string SvgWriter::runs(const RunsOp& r, float zoom)
{
    const float z = zoom != 0 ? zoom : 1;
    std::string out;
    runFills(out, r, z);
    runGlyphs(out, r, z);
    if (r.opacity < 1) out = "<g opacity=\"" + svgNum(r.opacity) + "\">" + out + "</g>";   // (its layer's: fills and glyphs as one)
    if (r.clip) {
        const auto& c = r.clipBox;
        const std::string box = svgNum(c.x / z) + " " + svgNum(c.y / z) + " " + svgNum(std::max(0.f, c.w) / z) + " " + svgNum(std::max(0.f, c.h) / z);
        out = "<svg x=\"" + svgNum(c.x / z) + "\" y=\"" + svgNum(c.y / z) + "\" width=\"" + svgNum(std::max(0.f, c.w) / z) + "\" height=\"" + svgNum(std::max(0.f, c.h) / z) + "\" viewBox=\"" + box +
              "\" overflow=\"hidden\">" + out + "</svg>";
    }
    return scaled(z, out);
}

namespace {
// a fragment's own markup in the box r it lands in: its ids its op's, its strokes snapped on the device's pixels (hairline),
// at r's x, y and r's size
std::string placedFragment(const SvgOp& v, const Rect& r, const std::string& id, float pixelScale)
{
    std::string doc = scopeIds(v.hairline && pixelScale > 0 && v.w > 0 ? ooidget_ui::snap::svg(v.doc, { r.w / v.w * (double)pixelScale, r.x * (double)pixelScale, r.y * (double)pixelScale }) : v.doc,
                               id);   // (snapped: its strokes on the device's pixels)
    if (doc.rfind("<svg ", 0) == 0) doc.insert(5, "x=\"" + svgNum(r.x) + "\" y=\"" + svgNum(r.y) + "\" ");
    const size_t wAt = doc.find(" width=\"");
    if (wAt == std::string::npos) return doc;
    // (its size: the box it lands in)
    const size_t wEnd = doc.find('"', wAt + 8), hAt = wEnd == std::string::npos ? wEnd : wEnd + 1;
    if (hAt != std::string::npos && doc.compare(hAt, 9, " height=\"") == 0) {
        const size_t hEnd = doc.find('"', hAt + 9);
        doc.replace(wAt, hEnd + 1 - wAt,
                    " width=\"" + svgNum(r.w) + "\" height=\"" + svgNum(r.h) + "\"" + (v.computed ? " overflow=\"visible\"" : "") +
                        (v.opacity != 1 ? " opacity=\"" + svgNum(v.opacity) + "\"" : std::string()));
    }
    return doc;
}
// a written-back span's style: its font, its fill, its variable face's axes
std::string spanAttrs(const SvgOp::Text& s)
{
    std::string axes;
    if (!s.axes.empty()) {
        axes = ";font-variation-settings:";
        bool first = true;
        for (const auto& [k, a] : s.axes) {
            axes += (first ? "'" : ",'") + k + "' " + jsNum(a);
            first = false;
        }
    }
    return "font-family=\"" + familyAttr(s.family) + "\" font-size=\"" + svgNum(s.size) + "\"" + (s.weight ? " font-weight=\"" + std::to_string(s.weight) + "\"" : std::string()) +
           (s.spacing != 0 ? " letter-spacing=\"" + svgNum(s.spacing) + "\"" : std::string()) + " fill=\"" + hex(s.fill) + "\"" +
           (s.alpha != 1 ? " fill-opacity=\"" + svgNum(s.alpha) + "\"" : std::string()) + " style=\"font-optical-sizing:none" + axes + "\"";
}
// the text taken out of a fragment, written back: a joined span going on from the one before
std::string fragmentTexts(const std::vector<SvgOp::Text>& texts)
{
    std::string out;
    for (size_t i = 0; i < texts.size();) {
        const auto& t = texts[i];
        size_t end = i + 1;
        while (end < texts.size() && texts[end].joined) ++end;
        std::string inner = esc(t.content);
        for (size_t k = i + 1; k < end; ++k) inner += "<tspan dx=\"" + svgNum(texts[k].x) + "\" dy=\"" + svgNum(texts[k].y) + "\" " + spanAttrs(texts[k]) + ">" + esc(texts[k].content) + "</tspan>";
        out += "<text x=\"" + svgNum(t.x) + "\" y=\"" + svgNum(t.y) + "\"" + (t.anchor.empty() ? std::string() : " text-anchor=\"" + t.anchor + "\"") +
               (t.baseline.empty() ? std::string() : " dominant-baseline=\"" + t.baseline + "\"") + " " + spanAttrs(t) + ">" + inner + "</text>";
        i = end;
    }
    return out;
}
}

std::string SvgWriter::svg(const SvgOp& v, const Rect& r, const std::string& id)
{
    std::string doc;
    if (!v.doc.empty()) doc = placedFragment(v, r, id, pixelScale);
    if (v.texts.empty()) return doc;
    return doc + "<g transform=\"translate(" + svgNum(r.x) + " " + svgNum(r.y) + ") scale(" + jsNum(v.zoom) + ")\">" + fragmentTexts(v.texts) + "</g>";
}

std::string SvgWriter::assetUrl(const std::string& name) const
{
    if (assets)
        if (const auto it = assets->find(name); it != assets->end() && it->is_string()) return it->get<std::string>();
    return assetBase + name;
}

std::string SvgWriter::image(const ImageOp& i, const Rect& r, const std::string& id)
{
    if (i.name.empty()) return {};
    if (!i.outline.empty()) {   // (rounded: clipped to its outline, the same points the window fills)
        ImageOp square = i;
        square.outline.clear();
        return "<clipPath id=\"" + id + "i\"><path d=\"" + svgPathD(i.outline) + "\"/></clipPath><g clip-path=\"url(#" + id + "i)\">" + image(square, r, id) + "</g>";
    }
    const std::string a = i.opacity != 1 ? " opacity=\"" + svgNum(i.opacity) + "\"" : std::string(), href = attr(assetUrl(i.name));
    const std::string place = "x=\"" + svgNum(r.x) + "\" y=\"" + svgNum(r.y) + "\" width=\"" + svgNum(r.w) + "\" height=\"" + svgNum(r.h) + "\" ";
    const std::string fit = i.fit == "contain" ? "xMidYMid meet" : i.fit == "cover" ? "xMidYMid slice" : "none";   // (CSS object-fit, as SVG has it)
    if (i.frames > 1)   // (its frame's proportions the page's to give, once it has cut the frame out: render-svg.mjs)
        return "<svg " + place + "viewBox=\"0 " + std::to_string(i.frame) + " 1 1\" preserveAspectRatio=\"" + fit + "\"" + a + "><image width=\"1\" height=\"" + std::to_string(i.frames) +
               "\" preserveAspectRatio=\"none\" href=\"" + href + "\" data-src=\"" + href + "\" data-frame=\"" + std::to_string(i.frame) + "\" data-frames=\"" + std::to_string(i.frames) +
               "\"/></svg>";   // (data-: the page cuts the frame out, so its smoothing never reaches a neighbour)
    return "<image " + place + "preserveAspectRatio=\"" + fit + "\"" + a + " href=\"" + href + "\"/>";
}

namespace {
// A painter's recorded calls written as SVG elements: each call ["name", args...], its arguments read as QuickJS left them
// (a number, a string, or null where the painter passed none). Grouped as the painter API is: shapes, gradients, text
// and images, and the groups (transforms, opacity, clips) opened and closed in nested order.
class PaintCallWriter {
public:
    PaintCallWriter(const std::string& id, const SvgWriter& writer) : id_(id), writer_(writer) {}

    void write(const json& call)
    {
        if (!call.is_array() || call.empty() || !call[0].is_string()) return;
        const Args a{ call };
        const std::string& name = call[0].get_ref<const std::string&>();
        if (!shape(name, a) && !gradient(name, a) && !content(name, a)) group(name, a);
    }
    std::string finish()
    {
        while (!open_.empty()) {
            open_.pop_back();
            out_ += "</g>";
        }
        return std::move(out_);
    }

private:
    // a call's arguments: the i-th after its name, null past the end
    struct Args {
        const json& call;
        const json& operator()(size_t i) const
        {
            static const json none;
            return i + 1 < call.size() ? call[i + 1] : none;
        }
        std::string text(size_t i, const char* fallback) const { return (*this)(i).is_null() ? std::string(fallback) : jsText((*this)(i)); }
        json rect(size_t i) const
        {
            json r = (*this)(i);
            if (!r.is_array() || r.size() < 4) r = json::array({ 0, 0, 0, 0 });
            return r;
        }
    };
    static std::string col(const json& v) { return v.is_number() ? hex((uint32_t)v.get<double>()) : v.is_string() ? v.get<std::string>() : std::string("#000"); }
    static std::string num(const json& v) { return jsNum(v.is_number() && std::isfinite(v.get<double>()) ? v.get<double>() : 0.); }
    static std::string op(const json& a) { return a.is_number() && a.get<double>() != 1 ? " opacity=\"" + jsText(a) + "\"" : std::string(); }
    static std::string rectAttrs(const json& r) { return "x=\"" + jsText(r[0]) + "\" y=\"" + jsText(r[1]) + "\" width=\"" + jsText(r[2]) + "\" height=\"" + jsText(r[3]) + "\""; }
    static std::string radius(const json& v) { return !v.is_null() && !(v.is_number() && v.get<double>() == 0) ? " rx=\"" + jsText(v) + "\"" : std::string(); }
    static std::string stops(const json& st)
    {
        std::string o;
        if (st.is_array())
            for (const auto& t : st)
                if (t.is_array() && t.size() >= 2) o += "<stop offset=\"" + num(t[0]) + "\" stop-color=\"" + col(t[1]) + "\" stop-opacity=\"" + (t.size() > 2 ? num(t[2]) : std::string("1")) + "\"/>";
        return o;
    }
    static std::string points(const json& p)
    {
        std::string o;
        if (p.is_array())
            for (const auto& v : p) {
                if (!o.empty()) o += ' ';
                o += num(v);
            }
        return o;
    }
    std::string nextId() { return id_ + "d" + std::to_string(serial_++); }
    void push(const std::string& element, char kind)
    {
        out_ += element;
        open_.push_back(kind);
    }
    // the innermost open group of a kind closed, with every group opened inside it
    void close(char kind)
    {
        for (size_t k = open_.size(); k-- > 0;)
            if (open_[k] == kind) {
                while (open_.size() > k) {
                    open_.pop_back();
                    out_ += "</g>";
                }
                return;
            }
    }

    bool shape(const std::string& name, const Args& A)
    {
        if (name == "fill") out_ += "<rect " + rectAttrs(A.rect(0)) + radius(A(3)) + " fill=\"" + col(A(1)) + "\"" + op(A(2)) + "/>";
        else if (name == "outline") outline(A);
        else if (name == "line")
            out_ += "<line x1=\"" + jsText(A(0)) + "\" y1=\"" + jsText(A(1)) + "\" x2=\"" + jsText(A(2)) + "\" y2=\"" + jsText(A(3)) + "\" stroke=\"" + col(A(4)) + "\" stroke-width=\"" +
                    A.text(5, "1") + "\"" + op(A(6)) + "/>";
        else if (name == "polyline")
            out_ += "<polyline points=\"" + points(A(0)) + "\" fill=\"none\" stroke=\"" + col(A(1)) + "\" stroke-width=\"" + A.text(2, "1") + "\"" +
                    (A(4).is_boolean() && A(4).get<bool>() ? " stroke-linecap=\"round\" stroke-linejoin=\"round\"" : "") + op(A(3)) + "/>";
        else if (name == "polygon") out_ += "<polygon points=\"" + points(A(0)) + "\" fill=\"" + col(A(1)) + "\"" + op(A(2)) + "/>";
        else if (name == "circle") out_ += "<circle cx=\"" + jsText(A(0)) + "\" cy=\"" + jsText(A(1)) + "\" r=\"" + jsText(A(2)) + "\" fill=\"" + col(A(3)) + "\"" + op(A(4)) + "/>";
        else if (name == "ellipse")
            out_ += "<ellipse cx=\"" + jsText(A(0)) + "\" cy=\"" + jsText(A(1)) + "\" rx=\"" + jsText(A(2)) + "\" ry=\"" + jsText(A(3)) + "\" fill=\"" + col(A(4)) + "\"" + op(A(5)) + "/>";
        else if (name == "ellipseOutline")
            out_ += "<ellipse cx=\"" + jsText(A(0)) + "\" cy=\"" + jsText(A(1)) + "\" rx=\"" + jsText(A(2)) + "\" ry=\"" + jsText(A(3)) + "\" fill=\"none\" stroke=\"" + col(A(4)) +
                    "\" stroke-width=\"" + A.text(5, "1") + "\"" + op(A(6)) + "/>";
        else if (name == "arc") arc(A);
        else return false;
        return true;
    }
    // a box's outline on the pixel grid: its edges at whole pixels, an odd width's at their centres
    void outline(const Args& A)
    {
        const json r = A.rect(0);
        const double th = A(2).is_number() ? A(2).get<double>() : 1;
        const double px = std::max(1., std::round(th)), half = std::fmod(px, 2) != 0 ? .5 : 0;
        const auto sn = [&](double v) { return std::floor(v + .5) + half; };
        const double x0 = sn(jsNumber(r[0])), y0 = sn(jsNumber(r[1])), x1 = sn(jsNumber(r[0]) + jsNumber(r[2])), y1 = sn(jsNumber(r[1]) + jsNumber(r[3]));
        out_ += "<rect x=\"" + jsNum(x0) + "\" y=\"" + jsNum(y0) + "\" width=\"" + jsNum(x1 - x0) + "\" height=\"" + jsNum(y1 - y0) + "\"" + radius(A(3)) + " fill=\"none\" stroke=\"" + col(A(1)) +
                "\" stroke-width=\"" + jsNum(px) + "\"" + op(A(4)) + "/>";
    }
    // an arc from one angle to another (degrees clockwise from 12 o'clock), as SVG arcs of at most 179 degrees each
    void arc(const Args& A)
    {
        const double x = jsNumber(A(0)), y = jsNumber(A(1)), r = jsNumber(A(2));
        double from = jsNumber(A(3)), to = jsNumber(A(4));
        if (!(r > 0) || from == to) return;
        if (to < from) std::swap(from, to);
        const auto pt = [&](double deg) {
            const double q = deg * std::numbers::pi / 180;
            return jsNum(x + r * std::sin(q)) + " " + jsNum(y - r * std::cos(q));
        };
        const std::string R = jsNum(r);
        std::string d = "M" + pt(from);
        double at = from;
        while (to - at > 179) {
            at += 179;
            d += "A" + R + " " + R + " 0 0 1 " + pt(at);
        }
        out_ += "<path d=\"" + d + "A" + R + " " + R + " 0 0 1 " + pt(to) + "\" fill=\"none\" stroke=\"" + col(A(5)) + "\" stroke-width=\"" + A.text(6, "1") + "\"" +
                (A(8).is_boolean() && A(8).get<bool>() ? " stroke-linecap=\"round\"" : "") + op(A(7)) + "/>";
    }

    bool gradient(const std::string& name, const Args& A)
    {
        if (name == "linearFill") {
            const std::string k = nextId();
            out_ += "<defs><linearGradient id=\"" + k + "\" gradientUnits=\"userSpaceOnUse\" x1=\"" + jsText(A(1)) + "\" y1=\"" + jsText(A(2)) + "\" x2=\"" + jsText(A(3)) + "\" y2=\"" + jsText(A(4)) +
                    "\">" + stops(A(5)) + "</linearGradient></defs><rect " + rectAttrs(A.rect(0)) + radius(A(6)) + " fill=\"url(#" + k + ")\"/>";
        } else if (name == "radial") radial(A);
        else return false;
        return true;
    }
    // an elliptical radial gradient: a circle's, scaled to the ellipse about its centre (its focus scaled with it)
    void radial(const Args& A)
    {
        const double cx = jsNumber(A(0)), cy = jsNumber(A(1)), rx = jsNumber(A(2)), ry = jsNumber(A(3));
        if (!(rx > 0 && ry > 0)) return;
        const double fx = A(4).is_number() ? A(4).get<double>() : cx, fy = A(5).is_number() ? A(5).get<double>() : cy;
        const std::string k = nextId();
        out_ += "<defs><radialGradient id=\"" + k + "\" gradientUnits=\"userSpaceOnUse\" cx=\"" + jsNum(cx) + "\" cy=\"" + jsNum(cy) + "\" r=\"" + jsNum(rx) + "\" fx=\"" + jsNum(fx) + "\" fy=\"" +
                jsNum(cy + (fy - cy) * rx / ry) + "\" gradientTransform=\"translate(" + jsNum(cx) + " " + jsNum(cy) + ") scale(1 " + jsNum(ry / rx) + ") translate(" + jsNum(-cx) + " " + jsNum(-cy) +
                ")\">" + stops(A(6)) + "</radialGradient></defs><ellipse cx=\"" + jsNum(cx) + "\" cy=\"" + jsNum(cy) + "\" rx=\"" + jsNum(rx) + "\" ry=\"" + jsNum(ry) + "\" fill=\"url(#" + k +
                ")\"/>";
    }

    bool content(const std::string& name, const Args& A)
    {
        if (name == "text") text(A);
        else if (name == "image") image(A);
        else return false;
        return true;
    }
    // a line of text in its box: centred vertically, and across too when asked
    void text(const Args& A)
    {
        const json r = A.rect(0);
        const bool centred = A(5).is_boolean() && A(5).get<bool>(), bold = A(4).is_boolean() && A(4).get<bool>();
        out_ += "<text x=\"" + jsNum(centred ? jsNumber(r[0]) + jsNumber(r[2]) / 2 : jsNumber(r[0])) + "\" y=\"" + jsNum(jsNumber(r[1]) + jsNumber(r[3]) / 2) + "\" dominant-baseline=\"central\"" +
                (centred ? " text-anchor=\"middle\"" : "") + " font-family=\"Inter, system-ui, sans-serif\" font-size=\"" + A.text(2, "12") + "\"" + (bold ? " font-weight=\"600\"" : "") + " fill=\"" +
                (A(3).is_null() ? std::string("#fff") : col(A(3))) + "\">" + esc(jsText(A(1))) + "</text>";
    }
    // an image in its box; a strip of frames stacked top to bottom: the one asked for, through a one-frame viewport
    void image(const Args& A)
    {
        const std::string href = attr(writer_.assetUrl(jsText(A(1))));
        const json r = A.rect(0);
        const double frames = A(3).is_number() ? A(3).get<double>() : 1;
        if (frames > 1) {
            const double k = std::min(frames - 1, std::max(0., std::floor(jsNumber(A(2)) + .5)));
            out_ += "<svg " + rectAttrs(r) + " viewBox=\"0 " + jsNum(k) + " 1 1\" preserveAspectRatio=\"none\"><image width=\"1\" height=\"" + jsNum(frames) +
                    "\" preserveAspectRatio=\"none\" href=\"" + href + "\"/></svg>";
        } else out_ += "<image " + rectAttrs(r) + " preserveAspectRatio=\"none\" href=\"" + href + "\"/>";
    }

    // the groups: a transform ('v'), an opacity ('o') or a clip ('c') opened, and closed by the pop of its kind
    bool group(const std::string& name, const Args& A)
    {
        if (name == "pushView") {
            const bool two = !A(3).is_null();   // ((z, x, y) or (zx, zy, x, y))
            const json& zx = A(0);
            const json& zy = two ? A(1) : A(0);
            const json& ox = two ? A(2) : A(1);
            const json& oy = two ? A(3) : A(2);
            push("<g transform=\"translate(" + num(ox) + " " + num(oy) + ") scale(" + num(zx) + " " + num(zy) + ")\">", 'v');
        } else if (name == "pushAffine") push("<g transform=\"matrix(" + num(A(0)) + " " + num(A(1)) + " " + num(A(2)) + " " + num(A(3)) + " " + num(A(4)) + " " + num(A(5)) + ")\">", 'v');
        else if (name == "popTransform") close('v');
        else if (name == "pushOpacity") push("<g opacity=\"" + num(A(0)) + "\">", 'o');
        else if (name == "popOpacity") close('o');
        else if (name == "clip" || name == "clipRounded") {
            const std::string k = nextId();
            push("<defs><clipPath id=\"" + k + "\"><rect " + rectAttrs(A.rect(0)) + (name == "clipRounded" ? " rx=\"" + A.text(1, "0") + "\"" : std::string()) +
                     "/></clipPath></defs><g clip-path=\"url(#" + k + ")\">",
                 'c');
        } else if (name == "unclip") close('c');
        else return false;
        return true;
    }

    const std::string& id_;
    const SvgWriter& writer_;
    std::string out_;
    int serial_ = 0;
    std::vector<char> open_;   // (the groups open, innermost last)
};
}

// a painter's calls, as QuickJS recorded them, as elements
std::string svgPaintCalls(const json& calls, const std::string& id, const SvgWriter& writer)
{
    if (!calls.is_array()) return {};
    PaintCallWriter w(id, writer);
    for (const auto& call : calls) w.write(call);
    return w.finish();
}

std::string svgNodeStyle(const DrawNode& n)
{
    std::string s;
    if (n.isolated) s += "isolation:isolate";
    if (n.blend) s += std::string(s.empty() ? "" : ";") + "mix-blend-mode:" + ooidget_ui::blend::nameOf((ooidget_ui::blend::Mode)n.blend);
    return s;
}

std::string SvgWriter::opMarkup(const DrawOp& op, const DrawNode& n, const std::string& id, std::vector<Host>& hosts)
{
    std::string body = opBody(op, n, id, hosts);
    if (!op.blend || body.empty()) return body;
    return "<g style=\"mix-blend-mode:" + std::string(ooidget_ui::blend::nameOf((ooidget_ui::blend::Mode)op.blend)) + "\">" + body + "</g>";
}

std::string SvgWriter::opBody(const DrawOp& op, const DrawNode& n, const std::string& id, std::vector<Host>& hosts)
{
    if (const auto* s = std::get_if<ShapeOp>(&op.as)) return shape(*s, id);
    if (const auto* t = std::get_if<TextOp>(&op.as)) return text(*t, op.layer, n.zoom);
    if (const auto* r = std::get_if<RunsOp>(&op.as)) return runs(*r, n.zoom);
    if (const auto* i = std::get_if<ImageOp>(&op.as)) return image(*i, op.rect, id);
    if (const auto* v = std::get_if<SvgOp>(&op.as)) return svg(*v, op.rect, id);
    if (const auto* g = std::get_if<GroupOp>(&op.as)) return g->node ? nodeMarkup(*g->node, id + "g", hosts) : std::string();
    const auto* h = std::get_if<HostOp>(&op.as);
    if (!h) return {};
    return host(*h, op, n, id, hosts);
}

namespace {
// (the placeholder naming a slot the page does not draw: SlotPlaceholder.h, as the native host draws it - its pattern tiled
// from the screen's origin)
std::string slotPlaceholderSvg(const HostOp& h, const json& layer, const Rect& r, const std::string& id)
{
    namespace sp = slotPlaceholder;
    const float z = h.zoom, p = sp::pitch * z;
    const std::string P = svgNum(p), pid = id + "h";
    return "<defs><pattern id=\"" + pid + "\" width=\"" + P + "\" height=\"" + P + "\" patternUnits=\"userSpaceOnUse\"><path d=\"M" + svgNum(-p / 4) + " " + svgNum(p / 4) + "L" + svgNum(p / 4) + " " +
           svgNum(-p / 4) + "M0 " + P + "L" + P + " 0M" + svgNum(p * 3 / 4) + " " + svgNum(p * 5 / 4) + "L" + svgNum(p * 5 / 4) + " " + svgNum(p * 3 / 4) + "\" stroke=\"" + sp::hatchCss +
           "\" stroke-width=\"" + svgNum(z) + "\" stroke-opacity=\"" + svgNum(sp::hatchOpacity) + "\"/></pattern></defs><path d=\"" + svgPathD(sp::outline(layer, r, z)) + "\" fill=\"url(#" + pid +
           ")\"/>" + "<text x=\"" + svgNum(r.x + r.w / 2) + "\" y=\"" + svgNum(r.y + r.h / 2) +
           "\" text-anchor=\"middle\" dominant-baseline=\"central\" font-family=\"Inter, system-ui, sans-serif\" font-size=\"" + svgNum(sp::labelSize * z) + "\" fill=\"" + sp::labelCss +
           "\">slot: " + esc(h.name) + "</text>";
}
}

std::string SvgWriter::host(const HostOp& h, const DrawOp& op, const DrawNode& n, const std::string& id, std::vector<Host>& hosts)
{
    const Rect& r = op.rect;
    if (h.kind == "paint") {
        const std::string inner = svgPaintCalls(painterCalls ? painterCalls(h, op, n) : json::array(), id, *this);
        return inner.empty() ? inner : "<g transform=\"translate(" + svgNum(r.x) + " " + svgNum(r.y) + ")" + (h.zoom != 1 ? " scale(" + jsNum(h.zoom) + ")" : std::string()) + "\">" + inner + "</g>";
    }
    const bool hooked = h.kind == "slot" ? hooks.slot : h.kind == "primitive" ? hooks.primitive : hooks.use;
    if (!hooked) return h.kind == "slot" ? slotPlaceholderSvg(h, op.layer, r, id) : std::string();
    const std::string state = hostState ? hostState(h).dump(-1, ' ', false, json::error_handler_t::replace) : std::string("{}"), layer = op.layer.dump(-1, ' ', false, json::error_handler_t::replace);
    const int k = (int)hosts.size();
    hosts.push_back({ k, h.kind, h.name, r, layer, state });
    return "<g oo-host=\"" + std::to_string(k) + "\" oo-of=\"" + std::to_string(hashMix(hashText(layer), hashText(state))) + "\"></g>";   // (its fingerprint: its markup changes with what it is given)
}

std::string SvgWriter::nodeMarkup(const DrawNode& n, const std::string& id, std::vector<Host>& hosts)
{
    std::string out;
    const auto segs = [&](const DrawSegments& list, const char* tag) {
        for (const auto& s : list)
            if (s.ops) {
                int i = 0;
                for (const auto& op : *s.ops) out += opMarkup(op, n, id + tag + std::to_string(s.first) + "o" + std::to_string(i++), hosts);
            }
    };
    if (n.body) segs(*n.body, "b");
    segs(n.text, "t");
    std::string kids;
    int k = 0;
    for (const auto& kid : n.kids) kids += nodeMarkup(kid, id + "k" + std::to_string(k++), hosts);
    out += kids;
    // (its own layers as much as its children)
    if (n.clip && !out.empty())
        out = "<clipPath id=\"" + id + "clip\"><rect x=\"" + svgNum(n.rect.x) + "\" y=\"" + svgNum(n.rect.y) + "\" width=\"" + svgNum(n.rect.w) + "\" height=\"" + svgNum(n.rect.h) +
              "\"/></clipPath><g clip-path=\"url(#" + id + "clip)\">" + out + "</g>";
    if (const std::string style = svgNodeStyle(n); !style.empty()) out = "<g style=\"" + style + "\">" + out + "</g>";
    return n.opacity < 1 ? "<g opacity=\"" + svgNum(n.opacity) + "\">" + out + "</g>" : out;
}

// --- what changed in markup ------------------------------------------------------------------------------------------
namespace {
struct Attr { std::string_view name, value; };
struct Tok {
    enum Kind { Open, Close, Text } kind;
    std::string_view name;
    std::vector<Attr> attrs;
};
// one attribute of an open tag, name="value" or name='value', at p into t's: where it ends; npos when it is not one
size_t attribute(std::string_view s, size_t p, Tok& t)
{
    const size_t a = p;
    while (p < s.size() && !std::strchr("= \t\r\n/>", s[p])) ++p;
    const std::string_view name = s.substr(a, p - a);
    if (name.empty() || p >= s.size() || s[p] != '=' || p + 1 >= s.size() || (s[p + 1] != '"' && s[p + 1] != '\'')) return s.npos;
    const size_t e = s.find(s[p + 1], p + 2);
    if (e == s.npos) return s.npos;
    t.attrs.push_back({ name, s.substr(p + 2, e - p - 2) });
    return e + 1;
}
// an open tag at i (its "<"), its attributes read, into out - a self-closed one closed too: where it ends; npos when it is
// not plainly read
size_t openTag(std::string_view s, size_t i, std::vector<Tok>& out)
{
    size_t p = i + 1;
    while (p < s.size() && !std::strchr(" \t\r\n/>", s[p])) ++p;
    Tok t{ Tok::Open, s.substr(i + 1, p - i - 1), {} };
    if (t.name == "style" || t.name == "script") return s.npos;
    for (;;) {
        while (p < s.size() && std::strchr(" \t\r\n", s[p])) ++p;
        if (p >= s.size()) return s.npos;
        if (s[p] == '>') {
            out.push_back(std::move(t));
            return p + 1;
        }
        if (s[p] == '/') {
            if (p + 1 >= s.size() || s[p + 1] != '>') return s.npos;
            out.push_back(std::move(t));
            out.push_back({ Tok::Close, out.back().name, {} });
            return p + 2;
        }
        p = attribute(s, p, t);
        if (p == s.npos) return s.npos;
    }
}
// our own markup, or a component's fragment: anything it does not plainly read means the whole is sent
bool tokens(std::string_view s, std::vector<Tok>& out)
{
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '<') {
            const size_t e = s.find('<', i);
            const size_t end = e == s.npos ? s.size() : e;
            out.push_back({ Tok::Text, s.substr(i, end - i), {} });
            i = end;
            continue;
        }
        if (i + 1 >= s.size() || s[i + 1] == '!' || s[i + 1] == '?') return false;
        if (s[i + 1] == '/') {
            const size_t e = s.find('>', i);
            if (e == s.npos) return false;
            out.push_back({ Tok::Close, s.substr(i + 2, e - i - 2), {} });
            i = e + 1;
            continue;
        }
        i = openTag(s, i, out);
        if (i == s.npos) return false;
    }
    return true;
}

// a record's kind and its first fields: the element el, and the k-th element under it
void recordHead(std::string& out, char kind, const std::string& el, int k)
{
    out += kind;
    out += kField;
    out += el;
    out += kField;
    out += std::to_string(k);
    out += kField;
}
// the t record for a changed text (a[i], now y) of the element-th element under el; false when it is not a text of its own,
// the whole of its element's content, or has an entity in it (the browser's to read)
bool textRecord(const std::vector<Tok>& a, size_t i, const Tok& y, const std::string& el, int element, std::string& out)
{
    if (a[i].name == y.name) return true;
    if (i == 0 || a[i - 1].kind != Tok::Open || i + 1 >= a.size() || a[i + 1].kind != Tok::Close || y.name.find('&') != y.name.npos) return false;
    recordHead(out, 't', el, element);
    out += y.name;
    out += kRecord;
    return true;
}
// an e record: an attribute of the element-th element under el set to value, or removed (no value)
void attrRecord(std::string& out, const std::string& el, int element, std::string_view name, const std::string_view* value)
{
    recordHead(out, 'e', el, element);
    out += name;
    if (value) {
        out += kField;
        out += *value;
    }
    out += kRecord;
}
// the e records for an element's attributes, before (x) to after (y): each changed or added one set, then each gone one
// removed; false when one with an entity in it changed (the browser's to read)
bool attrRecords(const Tok& x, const Tok& y, const std::string& el, int element, std::string& out)
{
    for (const auto& at : y.attrs) {
        if (at.value.find('&') != at.value.npos) {
            if (std::none_of(x.attrs.begin(), x.attrs.end(), [&](const Attr& o) { return o.name == at.name && o.value == at.value; })) return false;
            continue;
        }
        const auto was = std::find_if(x.attrs.begin(), x.attrs.end(), [&](const Attr& o) { return o.name == at.name; });
        if (was == x.attrs.end() || was->value != at.value) attrRecord(out, el, element, at.name, &at.value);
    }
    for (const auto& o : x.attrs)
        if (std::none_of(y.attrs.begin(), y.attrs.end(), [&](const Attr& at) { return at.name == o.name; })) attrRecord(out, el, element, o.name, nullptr);
    return true;
}
}

bool svgMarkupDiff(const std::string& before, const std::string& after, int id, std::string& records)
{
    if (before.find("oo-host=") != std::string::npos || after.find("oo-host=") != std::string::npos) return false;   // (a host's own: drawn anew)
    std::vector<Tok> a, b;
    a.reserve(64);
    b.reserve(64);
    if (!tokens(before, a) || !tokens(after, b) || a.size() != b.size()) return false;
    std::string out;
    int element = -1;
    const std::string el = std::to_string(id);
    for (size_t i = 0; i < a.size(); ++i) {
        const Tok& x = a[i];
        const Tok& y = b[i];
        if (x.kind != y.kind) return false;
        if (x.kind == Tok::Close) continue;
        if (x.kind == Tok::Text) {
            if (!textRecord(a, i, y, el, element, out)) return false;
            continue;
        }
        ++element;
        if (x.name != y.name || !attrRecords(x, y, el, element, out)) return false;
    }
    if (out.size() >= after.size()) return false;   // (no smaller than the whole)
    records += out;
    return true;
}

// --- the elements, frame to frame -------------------------------------------------------------------------------------
void SvgDiff::put(const std::vector<std::string_view>& fields)
{
    bool first = true;
    for (const auto& f : fields) {
        if (!first) out_ += kField;
        out_ += f;
        first = false;
    }
    out_ += kRecord;
    ++work.records;
}
int SvgDiff::make(const char* tag)
{
    const int el = ++next_;
    const std::string id = std::to_string(el);
    if (tag) put({ "c", id, tag });
    else put({ "c", id });
    ++work.made;
    ++work.live;
    return el;
}
void SvgDiff::forget(int el)
{
    const std::string id = std::to_string(el);
    put({ "d", id });
    named_.erase(el);
    ++work.removed;
    --work.live;
}
void SvgDiff::forget(NodeEl& n)
{
    forget(n.el);
    if (n.kidsEl) forget(n.kidsEl);
    if (n.clipEl) forget(n.clipEl);
    for (auto& [k, s] : n.body) forget(s.el);
    for (auto& [k, s] : n.text) forget(s.el);
    for (auto& [k, c] : n.kids) forget(c);
}
void SvgDiff::setAttr(int el, const char* name, const std::string& value)
{
    const std::string id = std::to_string(el);
    if (value.empty()) put({ "a", id, name });
    else put({ "a", id, name, value });
}
void SvgDiff::reset()
{
    roots_.clear();
    rootOrder_.clear();
    named_.clear();
    w_ = h_ = -1;
    next_ = 0;
    fresh_ = true;
    work.live = 0;
}

namespace {
std::string joined(const std::vector<int>& ids)
{
    std::string o;
    for (const int k : ids) {
        if (!o.empty()) o += ',';
        o += std::to_string(k);
    }
    return o;
}
}

void SvgDiff::segments(std::map<size_t, Seg>& map, const DrawSegments& list, const DrawNode& n, SvgWriter& writer, std::vector<int>& order)
{
    std::map<size_t, Seg> next;
    for (const auto& s : list) {
        auto found = map.find(s.first);
        Seg seg;
        if (found != map.end()) {
            seg = std::move(found->second);
            map.erase(found);
        } else seg.el = make();
        order.push_back(seg.el);
        if (!(s.keep && seg.kept && seg.hash == s.hash && seg.x == n.rect.x && seg.y == n.rect.y)) writeSegment(seg, s, n, writer);   // (kept where it was: DrawList.h)
        painted_.push_back(seg.el);
        next.emplace(s.first, std::move(seg));
    }
    for (auto& [k, s] : map) forget(s.el);
    map = std::move(next);
}

void SvgDiff::writeSegment(Seg& seg, const DrawSegment& s, const DrawNode& n, SvgWriter& writer)
{
    std::vector<SvgWriter::Host> hosts;
    std::string html = segmentHtml(seg.el, s, n, writer, hosts);
    if (html != seg.html || !seg.kept) {
        if (!seg.kept || !svgMarkupDiff(seg.html, html, seg.el, out_)) putMarkup(seg.el, html, hosts);
        seg.html = std::move(html);
    }
    seg.kept = true;
    seg.hash = s.hash;
    seg.x = n.rect.x;
    seg.y = n.rect.y;
}

std::string SvgDiff::segmentHtml(int el, const DrawSegment& s, const DrawNode& n, SvgWriter& writer, std::vector<SvgWriter::Host>& hosts)
{
    std::string html;
    int i = 0;
    const std::string id = prefix_ + std::to_string(el) + "o";
    if (s.ops)
        for (const auto& op : *s.ops) {
            // (a backdrop's scene: the elements painted before this one, and this segment's ops so far, copied)
            const auto* sh = std::get_if<ShapeOp>(&op.as);
            const bool glass = sh && std::any_of(sh->effects.begin(), sh->effects.end(), [](const json& e) { return ooidget_ui::backdrop::is(e); });
            writer.backdrop = glass ? sceneOf(painted_) + html : std::string();
            html += writer.opMarkup(op, n, id + std::to_string(i++), hosts);
        }
    writer.backdrop.clear();
    return html;
}

void SvgDiff::putMarkup(int seg, const std::string& html, const std::vector<SvgWriter::Host>& hosts)
{
    const std::string el = std::to_string(seg);
    put({ "m", el, html });
    for (const auto& h : hosts) {
        const std::string k = std::to_string(h.k), r = "[" + svgNum(h.r.x) + "," + svgNum(h.r.y) + "," + svgNum(h.r.w) + "," + svgNum(h.r.h) + "]";
        put({ "h", el, k, h.kind, h.name, r, h.layer, h.state });
    }
}

std::string SvgDiff::sceneOf(const std::vector<int>& els)
{
    std::string out;
    for (const int el : els) {
        if (!named_[el]) {
            setAttr(el, "id", prefix_ + "u" + std::to_string(el));
            named_[el] = true;
        }
        out += "<use href=\"#" + prefix_ + "u" + std::to_string(el) + "\"/>";
    }
    return out;
}

void SvgDiff::node(NodeEl& e, const DrawNode& n, SvgWriter& writer)
{
    std::vector<int> order;
    if (n.clip) nodeClip(e, n, order);
    nodeBody(e, n, writer, order);
    segments(e.text, n.text, n, writer, order);
    nodeAttrs(e, n);
    nodeKids(e, n, writer, order);
    if (order != e.order) {
        const std::string el = std::to_string(e.el), ids = joined(order);
        put({ "o", el, ids });
        e.order = std::move(order);
    }
}

void SvgDiff::nodeBody(NodeEl& e, const DrawNode& n, SvgWriter& writer, std::vector<int>& order)
{
    const bool same = n.keep && e.bodyKept && e.bodyHash == n.hash && e.bodyX == n.rect.x && e.bodyY == n.rect.y;   // (its markup's places are absolute: kept only where it was - DrawList.h)
    if (same) {
        for (const auto& [k, s] : e.body) {
            order.push_back(s.el);
            painted_.push_back(s.el);
        }
    } else {
        static const DrawSegments none;
        segments(e.body, n.body ? *n.body : none, n, writer, order);
    }
    e.bodyKept = true;
    e.bodyHash = n.hash;
    e.bodyX = n.rect.x;
    e.bodyY = n.rect.y;
}

void SvgDiff::nodeAttrs(NodeEl& e, const DrawNode& n)
{
    // Keep complete cached markup, callbacks and semantic DOM. Only paint submission is hidden.
    const std::string opacity = occlusion_.hidden.count(&n) ? "0" : n.opacity < 1 ? svgNum(n.opacity) : std::string();
    if (opacity != e.opacity) {
        setAttr(e.el, "opacity", opacity);
        e.opacity = opacity;
    }
    if (std::string style = svgNodeStyle(n); style != e.style) {
        setAttr(e.el, "style", style);
        e.style = std::move(style);
    }
    // (clipped: its layers and its children, as the draw list's group says)
    if (n.clip != e.clipped) {
        setAttr(e.el, "clip-path", n.clip ? "url(#" + prefix_ + std::to_string(e.clipEl) + ")" : std::string());
        e.clipped = n.clip;
    }
}

void SvgDiff::nodeKids(NodeEl& e, const DrawNode& n, SvgWriter& writer, std::vector<int>& order)
{
    if (!n.kids.empty() && !e.kidsEl) e.kidsEl = make();
    if (!e.kidsEl) return;
    place(e.kidsEl, e.kidOrder, n.kids, e.kids, writer);
    order.push_back(e.kidsEl);
}

void SvgDiff::nodeClip(NodeEl& e, const DrawNode& n, std::vector<int>& order)
{
    if (!e.clipEl) {
        e.clipEl = make("clipPath");
        setAttr(e.clipEl, "id", prefix_ + std::to_string(e.clipEl));
    }
    order.push_back(e.clipEl);
    const std::string html = "<rect x=\"" + svgNum(n.rect.x) + "\" y=\"" + svgNum(n.rect.y) + "\" width=\"" + svgNum(n.rect.w) + "\" height=\"" + svgNum(n.rect.h) + "\"/>";
    if (html != e.clipHtml) {
        const std::string el = std::to_string(e.clipEl);
        put({ "m", el, html });
        e.clipHtml = html;
    }
}

void SvgDiff::place(int parent, std::vector<int>& was, const std::vector<DrawNode>& nodes, std::unordered_map<std::string, NodeEl>& kept, SvgWriter& writer)
{
    std::vector<int> order;
    order.reserve(nodes.size());
    std::unordered_map<std::string, NodeEl> next;
    next.reserve(nodes.size());
    for (const auto& n : nodes) {
        NodeEl e;
        const auto found = kept.find(n.path);
        if (found != kept.end()) {
            e = std::move(found->second);
            kept.erase(found);
        } else e.el = make();
        const size_t before = painted_.size();
        node(e, n, writer);
        painted_.resize(before);
        painted_.push_back(e.el);   // (all it painted: its element, for what comes after it)
        order.push_back(e.el);
        next.emplace(n.path, std::move(e));
    }
    for (auto& [k, gone] : kept) forget(gone);
    kept = std::move(next);
    if (order != was) {
        const std::string el = std::to_string(parent), ids = joined(order);
        put({ "o", el, ids });
        was = std::move(order);
    }
}

std::string SvgDiff::update(const Frame& frame, double w, double h, SvgWriter& writer, float paintScale)
{
    const float density = writer.pixelScale * paintScale;
    if (writer.occlusion && std::isfinite(density) && density > 0) occlusion_.build(frame, 2 / density);
    else occlusion_.hidden.clear();
    out_.clear();
    if (fresh_) {
        put({ "x" });
        fresh_ = false;
    }
    if (w != w_ || h != h_) {
        const std::string a = svgNum(w), b = svgNum(h);
        put({ "s", a, b });
        w_ = w;
        h_ = h;
    }
    painted_.clear();
    place(0, rootOrder_, frame.roots, roots_, writer);
    return std::move(out_);
}

}
