#pragma once
// A dithered gradient (effects.md, Dither): its exact value at each device pixel, the published blue-noise tile's
// triangular noise added before it is rounded to 8 bits - one code for the window and, through wasm, the page, so their
// pixels are the same. The tile is anchored to the root's device pixels, not to the layer: a layer moved shows the
// same noise under it, never crawling.
#include "DitherTile.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <numbers>

namespace ooidget_ui::dither {
using json = nlohmann::json;

struct Spec {
    float amplitude = 1;
    int seed = 0;
};

inline uint32_t hexRgb(const std::string& s, float& alpha);

// What a layer's effects have painted so far inside its outline, while that is one opaque colour (its first fills): what a
// dithered gradient after them is composited over before it is dithered. after(e) once each effect is painted
struct Under {
    bool known = false;
    float c[3] = { 0, 0, 0 };
    const float* get() const { return known ? c : nullptr; }
    // a flat fill's hex colour (a fill of one colour: no gradient, field or grain), or null for any other effect
    static const std::string* flatColour(const json& e)
    {
        const auto ty = e.find("type"), co = e.find("color");
        const bool flat = ty != e.end() && *ty == "fill" && co != e.end() && co->is_string() && !e.contains("linear") && !e.contains("radial") && !e.contains("conic") && !e.contains("field") &&
                          !e.contains("grain");
        if (!flat) return nullptr;
        const std::string& s = co->get_ref<const std::string&>();
        return s.empty() || s[0] != '#' ? nullptr : &s;
    }
    void after(const json& e)
    {
        const std::string* s = flatColour(e);
        if (!s) {
            known = false;
            return;
        }
        float ca = 1;
        const uint32_t rgb = hexRgb(*s, ca);
        const float a = std::clamp(ca * e.value("opacity", 1.f), 0.f, 1.f);
        if (a < 1 && !known) return;   // (translucent over what is not known: still not known)
        for (int k = 0; k < 3; ++k) {
            const float v = ((rgb >> (16 - 8 * k)) & 255) / 255.f;
            c[k] = known ? c[k] * (1 - a) + v * a : v;
        }
        known = true;
    }
};

// a gradient's dither member: true, or { amplitude, seed }; false when it has none (or false, or amplitude 0)
inline bool of(const json& gradient, Spec& out)
{
    const auto d = gradient.find("dither");
    if (d == gradient.end()) return false;
    if (d->is_boolean()) {
        out = {};
        return d->get<bool>();
    }
    if (!d->is_object()) return false;
    out.amplitude = (*d).value("amplitude", 1.f);
    out.seed = (*d).value("seed", 0);
    return out.amplitude > 0 && std::isfinite(out.amplitude);
}
// a fill whose pixels the runtime computes (effects.md): a dithered linear or radial gradient, and every conic one (dithered
// or not - amplitude 0 rounds it plainly) - its gradient's member name, or null when it is drawn as SVG draws it
inline const char* computed(const json& effect, Spec& out)
{
    const char* g = effect.contains("conic") ? "conic" : effect.contains("linear") ? "linear" : effect.contains("radial") ? "radial" : nullptr;
    if (!g || !effect[g].is_object()) return nullptr;
    if (of(effect[g], out)) return g;
    if (g[0] != 'c') return nullptr;
    out = {};
    out.amplitude = 0;
    return g;
}

// the tile's noise at (x, y), any integers: -1..1, triangular
inline float uniform(int x, int y)   // (0..1)
{
    const int u = ((x % kTile) + kTile) % kTile, v = ((y % kTile) + kTile) % kTile;
    return (kTileBytes[v * kTile + u] + .5f) / 256;
}
inline float noise(int x, int y)   // (-1..1, triangular)
{
    const float p = uniform(x, y);
    return p < .5f ? std::sqrt(2 * p) - 1 : 1 - std::sqrt(2 - 2 * p);
}
// each channel's offset into the tile (R, G, B, A), so they do not move together
inline constexpr int kOffset[4][2] = { { 0, 0 }, { 21, 37 }, { 43, 11 }, { 32, 53 } };

struct Stop {
    float at;
    float c[4];
};   // (premultiplied sRGB, 0..1)
inline uint32_t hexRgb(const std::string& s, float& alpha)
{
    alpha = 1;
    if (s.size() < 4 || s[0] != '#') return 0;
    const auto h = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; };
    const size_t n = s.size() - 1;
    int v[4] = { 0, 0, 0, 255 };
    if (n == 3 || n == 4)
        for (size_t k = 0; k < n; ++k) v[k] = h(s[1 + k]) * 17;
    else if (n == 6 || n == 8)
        for (size_t k = 0; k < n / 2; ++k) v[k] = h(s[1 + 2 * k]) * 16 + h(s[2 + 2 * k]);
    alpha = v[3] / 255.f;
    return (uint32_t)(v[0] << 16 | v[1] << 8 | v[2]);
}
inline std::vector<Stop> stopsOf(const json& stops, float opacity)
{
    std::vector<Stop> out;
    for (const auto& t : stops) {
        if (!t.is_array() || t.size() < 2 || !t[0].is_number() || !t[1].is_string()) continue;
        float ca = 1;
        const uint32_t rgb = hexRgb(t[1].get<std::string>(), ca);
        const float a = std::clamp(ca * (t.size() > 2 && t[2].is_number() ? t[2].get<float>() : 1.f) * opacity, 0.f, 1.f);
        out.push_back({ t[0].get<float>(), { ((rgb >> 16) & 255) / 255.f * a, ((rgb >> 8) & 255) / 255.f * a, (rgb & 255) / 255.f * a, a } });
    }
    std::stable_sort(out.begin(), out.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
    return out;
}
inline void sample(const std::vector<Stop>& st, double t, double out[4])
{
    if (st.empty()) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    if (t <= st.front().at) {
        for (int k = 0; k < 4; ++k) out[k] = st.front().c[k];
        return;
    }
    if (t >= st.back().at) {
        for (int k = 0; k < 4; ++k) out[k] = st.back().c[k];
        return;
    }
    size_t i = 1;
    while (st[i].at < t) ++i;
    const Stop &a = st[i - 1], &b = st[i];
    const double f = b.at > a.at ? (t - a.at) / (b.at - a.at) : 1;
    for (int k = 0; k < 4; ++k) out[k] = a.c[k] + (b.c[k] - a.c[k]) * f;
}

// pixels' gradient in the root's device pixels: what places a pixel's centre along it
struct Geometry {
    bool conic, linear;   // (neither: radial)
    double from;   // (a conic's: degrees, 0 up, clockwise, as CSS's conic-gradient)
    int rep;
    double dx, dy, len, x0, y0;   // (a linear's direction, length and start)
    double cx, cy, rx, ry;   // (a radial's or a conic's centre, a radial's radii)
    // the gradient's parameter at the point (qx, qy): a conic's turn, a linear's run along it, a radial's radius; repeated
    double at(double qx, double qy) const
    {
        double t = conic  ? std::atan2(qx - cx, -(qy - cy)) * 180 / std::numbers::pi - from :
                   linear ? (len > 0 ? ((qx - x0) * dx + (qy - y0) * dy) / len : 0) :
                            std::hypot(rx > 0 ? (qx - cx) / rx : 0, ry > 0 ? (qy - cy) / ry : 0);
        if (conic) {
            t /= 360;
            t -= std::floor(t);
        }   // (the turn's fraction from its start, clockwise)
        if (rep > 1) {
            t *= rep;
            t -= std::floor(t);
        }   // (spreadMethod repeat)
        return t;
    }
};
// one pixel's places in the tile: the root's device pixel (x, y), the seed's shift (sx, sy)
struct TilePoint {
    int x, y, sx, sy;
    std::pair<int, int> at(int k) const { return std::pair{ x + kOffset[k][0] + sx, y + kOffset[k][1] + sy }; }   // (channel k's)
};
inline int clampByte(double v) { return (int)std::clamp(std::floor(v), 0.0, 255.0); }
// one pixel o of the premultiplied value v over the layer's own opaque colour under: the composited value itself dithered -
// an opaque image
inline void overOpaque(uint8_t* o, const double v[4], const float* under, float amplitude, const TilePoint& p)
{
    for (int k = 0; k < 3; ++k) {
        const auto [u, w] = p.at(k);
        o[k] = (uint8_t)clampByte((v[k] + under[k] * (1 - v[3])) * 255 + amplitude * noise(u, w) + .5);
    }
    o[3] = 255;
}
// one pixel o of the premultiplied value v over what it cannot see: its alpha dithered, then each premultiplied channel from
// that alpha, rounded by the tile's uniform threshold - never above it, its mean exact - and written straight, which the
// decoder premultiplies back exactly
inline void overUnknown(uint8_t* o, const double v[4], float amplitude, const TilePoint& p)
{
    const auto [au, aw] = p.at(3);
    const int A = clampByte(v[3] * 255 + amplitude * noise(au, aw) + .5);
    for (int k = 0; k < 3; ++k) {
        const auto [u, w] = p.at(k);
        const double s = v[3] > 0 ? v[k] / v[3] : 0;
        const int P = std::min(A, clampByte(s * A + .5 + amplitude * (uniform(u, w) - .5)));
        o[k] = (uint8_t)(A ? (P * 255 + A / 2) / A : 0);
    }
    o[3] = (uint8_t)A;
}

// The fill's pixels: W x H device pixels whose top left is the root's device pixel (ix, iy); the shape's box (its gradient's
// frame) in the root's device pixels. A linear or radial gradient, as SvgWrite writes it (a linear's CSS angle across the box,
// a radial's centre and radii in the box's fractions; repeat), times opacity. Straight RGBA bytes, rows top to bottom, as an image file holds them.
// under: the layer's own opaque colour painted before it (sRGB, 0..1, its outline the same), or null when what it covers is
// not the layer's to know
inline std::vector<uint8_t> pixels(const json& effect, double bx, double by, double bw, double bh, int ix, int iy, int W, int H, float opacity, const Spec& sp, const float* under = nullptr)
{
    std::vector<uint8_t> px((size_t)std::max(0, W) * std::max(0, H) * 4);
    const bool conic = effect.contains("conic"), linear = !conic && effect.contains("linear");
    const json& g = conic ? effect["conic"] : linear ? effect["linear"] : effect["radial"];
    const double from = g.value("from", 0.0);   // (a conic's: see Geometry)
    // The from lookup above preserves value()'s non-object rejection. Both
    // branches below are const lvalues: no deep copy of the stop JSON.
    const auto stopAt = g.find("stops");
    static const json emptyStops = json::array();
    const auto st = stopsOf(stopAt == g.end() ? emptyStops : *stopAt, opacity);
    const int rep = std::max(1, g.value("repeat", 1));
    const double an = g.value("angle", 180.0) * std::numbers::pi / 180, dx = std::sin(an), dy = -std::cos(an);
    const double len = std::abs(bw * dx) + std::abs(bh * dy), x0 = bx + bw / 2 - dx * len / 2, y0 = by + bh / 2 - dy * len / 2;
    const double cx = bx + g.value("cx", .5) * bw, cy = by + g.value("cy", .5) * bh, rx = g.value("rx", .5) * bw, ry = g.value("ry", .5) * bh;
    const int sx = ((sp.seed * 13) % kTile + kTile) % kTile, sy = ((sp.seed * 29) % kTile + kTile) % kTile;
    const Geometry geo{ conic, linear, from, rep, dx, dy, len, x0, y0, cx, cy, rx, ry };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double qx = ix + x + .5, qy = iy + y + .5;   // (the pixel's centre)
            double v[4];
            sample(st, geo.at(qx, qy), v);   // (premultiplied, interpolated so)
            uint8_t* o = &px[((size_t)y * W + x) * 4];
            const TilePoint p{ ix + x, iy + y, sx, sy };
            if (under) overOpaque(o, v, under, sp.amplitude, p);
            else overUnknown(o, v, sp.amplitude, p);
        }
    return px;
}
// straight RGBA bytes to premultiplied BGRA words as a renderer premultiplies a decoded image (round(c * a / 255)): the
// window's pixels the page's, the same file decoded
inline std::vector<uint32_t> premultipliedBgra(const std::vector<uint8_t>& px)
{
    std::vector<uint32_t> out(px.size() / 4);
    for (size_t i = 0; i < out.size(); ++i) {
        const uint32_t a = px[i * 4 + 3];
        const auto m = [&](int k) {
            const uint32_t t = px[i * 4 + k] * a + 128;
            return (t + (t >> 8)) >> 8;
        };
        out[i] = a << 24 | m(0) << 16 | m(1) << 8 | m(2);
    }
    return out;
}

// png's zlib stream of raw: stored deflate blocks (at least one, the last marked) and the Adler-32 of raw
inline std::string storedZlib(const std::string& raw)
{
    std::string z = "\x78\x01";
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < raw.size() || i == 0;) {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        const bool last = i + n >= raw.size();
        z += (char)(last ? 1 : 0);
        z += (char)(n & 255);
        z += (char)(n >> 8);
        z += (char)(~n & 255);
        z += (char)((~n >> 8) & 255);
        z.append(raw, i, n);
        i += n;
        if (last) break;
    }
    for (const unsigned char c : raw) {
        s1 = (s1 + c) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    const uint32_t ad = s2 << 16 | s1;
    for (int k = 3; k >= 0; --k) z += (char)((ad >> (8 * k)) & 255);
    return z;
}
// one PNG chunk appended to png: its length, type and data, and their CRC-32
inline void pngChunk(std::string& png, const char* type, const std::string& data)
{
    static const auto crcTable = [] {
        std::vector<uint32_t> t(256);
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    for (int k = 3; k >= 0; --k) png += (char)((data.size() >> (8 * k)) & 255);
    const std::string body = std::string(type, 4) + data;
    uint32_t c = 0xffffffffu;
    for (const unsigned char b : body) c = crcTable[(c ^ b) & 255] ^ (c >> 8);
    png += body;
    c ^= 0xffffffffu;
    for (int k = 3; k >= 0; --k) png += (char)((c >> (8 * k)) & 255);
}
// straight RGBA bytes to a PNG file's bytes (stored, not compressed - its deflate blocks raw)
inline std::string png(const std::vector<uint8_t>& rgba, int W, int H)
{
    std::string raw;
    raw.reserve((size_t)H * (W * 4 + 1));
    for (int y = 0; y < H; ++y) {
        raw += '\0';
        raw.append(reinterpret_cast<const char*>(&rgba[(size_t)y * W * 4]), (size_t)W * 4);
    }
    const std::string z = storedZlib(raw);
    std::string png = "\x89PNG\r\n\x1a\n";
    const auto chunk = [&](const char* type, const std::string& data) { pngChunk(png, type, data); };
    std::string ih;
    for (const int v : { W, H })
        for (int k = 3; k >= 0; --k) ih += (char)((v >> (8 * k)) & 255);
    ih += "\x08\x06";
    ih += std::string(3, '\0');
    chunk("IHDR", ih);
    chunk("IDAT", z);
    chunk("IEND", {});
    return png;
}
// the same as a data: URL
inline std::string pngDataUrl(const std::vector<uint8_t>& rgba, int W, int H)
{
    const std::string png = dither::png(rgba, W, H);
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "data:image/png;base64,";
    out.reserve(out.size() + png.size() * 4 / 3 + 4);
    for (size_t i = 0; i < png.size(); i += 3) {
        const uint32_t v = (uint8_t)png[i] << 16 | (i + 1 < png.size() ? (uint8_t)png[i + 1] << 8 : 0) | (i + 2 < png.size() ? (uint8_t)png[i + 2] : 0);
        out += b64[(v >> 18) & 63];
        out += b64[(v >> 12) & 63];
        out += i + 1 < png.size() ? b64[(v >> 6) & 63] : '=';
        out += i + 2 < png.size() ? b64[v & 63] : '=';
    }
    return out;
}
}
