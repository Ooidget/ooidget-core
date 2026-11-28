#pragma once
// Blend modes (layers.md, Blending): the 16 <blend-mode> keywords of Compositing and Blending Level 1 and plus-lighter (Level
// 2), by their formulas, on sRGB-encoded colour: what a browser's mix-blend-mode does, so a native renderer that blends with
// these gives the page's pixels. One pixel: un-premultiplied, blended and composited in float, rounded once.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace ooidget_ui::blend {

enum class Mode { Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight, Difference, Exclusion, Hue, Saturation, Color, Luminosity, PlusLighter };

// a blend member's value: its mode, normal for anything else (an unknown keyword, an expression's odd result)
inline Mode modeOf(std::string_view s)
{
    static constexpr std::pair<std::string_view, Mode> names[] = { { "multiply", Mode::Multiply },       { "screen", Mode::Screen },        { "overlay", Mode::Overlay },
                                                                   { "darken", Mode::Darken },           { "lighten", Mode::Lighten },      { "color-dodge", Mode::ColorDodge },
                                                                   { "color-burn", Mode::ColorBurn },    { "hard-light", Mode::HardLight }, { "soft-light", Mode::SoftLight },
                                                                   { "difference", Mode::Difference },   { "exclusion", Mode::Exclusion },  { "hue", Mode::Hue },
                                                                   { "saturation", Mode::Saturation },   { "color", Mode::Color },          { "luminosity", Mode::Luminosity },
                                                                   { "plus-lighter", Mode::PlusLighter } };
    for (const auto& [n, m] : names)
        if (n == s) return m;
    return Mode::Normal;
}
inline const char* nameOf(Mode m)
{
    static constexpr const char* names[] = { "normal",     "multiply",   "screen",    "overlay", "darken",     "lighten", "color-dodge", "color-burn",  "hard-light",
                                             "soft-light", "difference", "exclusion", "hue",     "saturation", "color",   "luminosity",  "plus-lighter" };
    return names[(int)m];
}

// the separable modes with edge cases, each B(Cb, Cs) by its formula
inline double colorDodge(double b, double s) { return b == 0 ? 0 : s >= 1 ? 1 : std::min(1.0, b / (1 - s)); }
inline double colorBurn(double b, double s) { return b >= 1 ? 1 : s <= 0 ? 0 : 1 - std::min(1.0, (1 - b) / s); }
inline double softLight(double b, double s)
{
    if (s <= .5) return b - (1 - 2 * s) * b * (1 - b);
    const double d = b <= .25 ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
    return b + (2 * s - 1) * (d - b);
}

// the separable B(Cb, Cs)
inline double separable(Mode m, double b, double s)
{
    switch (m) {
    case Mode::Multiply: return b * s;
    case Mode::Screen: return b + s - b * s;
    case Mode::Overlay: return separable(Mode::HardLight, s, b);
    case Mode::Darken: return std::min(b, s);
    case Mode::Lighten: return std::max(b, s);
    case Mode::ColorDodge: return colorDodge(b, s);
    case Mode::ColorBurn: return colorBurn(b, s);
    case Mode::HardLight: return s <= .5 ? b * 2 * s : separable(Mode::Screen, b, 2 * s - 1);
    case Mode::SoftLight: return softLight(b, s);
    case Mode::Difference: return std::abs(b - s);
    case Mode::Exclusion: return b + s - 2 * b * s;
    default: return s;
    }
}

// the non-separable ones' Lum, ClipColor, SetLum, Sat, SetSat
struct Rgb { double r, g, b; };
inline double lum(const Rgb& c) { return .3 * c.r + .59 * c.g + .11 * c.b; }
inline Rgb clipColor(Rgb c)
{
    const double l = lum(c), n = std::min({ c.r, c.g, c.b }), x = std::max({ c.r, c.g, c.b });
    if (n < 0) { c = { l + (c.r - l) * l / (l - n), l + (c.g - l) * l / (l - n), l + (c.b - l) * l / (l - n) }; }
    if (x > 1) { c = { l + (c.r - l) * (1 - l) / (x - l), l + (c.g - l) * (1 - l) / (x - l), l + (c.b - l) * (1 - l) / (x - l) }; }
    return c;
}
inline Rgb setLum(const Rgb& c, double l)
{
    const double d = l - lum(c);
    return clipColor({ c.r + d, c.g + d, c.b + d });
}
inline double sat(const Rgb& c) { return std::max({ c.r, c.g, c.b }) - std::min({ c.r, c.g, c.b }); }
inline Rgb setSat(Rgb c, double s)
{
    double* v[3] = { &c.r, &c.g, &c.b };
    std::sort(v, v + 3, [](const double* a, const double* b) { return *a < *b; });
    double& mn = *v[0];
    double& md = *v[1];
    double& mx = *v[2];
    if (mx > mn) {
        md = (md - mn) * s / (mx - mn);
        mx = s;
    } else md = mx = 0;
    mn = 0;
    return c;
}
inline Rgb nonSeparable(Mode m, const Rgb& b, const Rgb& s)
{
    switch (m) {
    case Mode::Hue: return setLum(setSat(s, sat(b)), lum(b));
    case Mode::Saturation: return setLum(setSat(b, sat(s)), lum(b));
    case Mode::Color: return setLum(s, lum(b));
    default: return setLum(b, lum(s));   // (luminosity)
    }
}

// One pixel: the source (premultiplied RGBA, 0..255) over the backdrop with the mode; the premultiplied result, rounded once.
inline void pixel(Mode m, const uint8_t src[4], const uint8_t dst[4], uint8_t out[4])
{
    const double as = src[3] / 255.0, ab = dst[3] / 255.0;
    if (m == Mode::PlusLighter) {
        for (int k = 0; k < 4; ++k) out[k] = (uint8_t)std::min(255, src[k] + dst[k]);
        return;
    }
    const auto un = [](const uint8_t* p, double a, int k) { return a > 0 ? std::min(1.0, p[k] / 255.0 / a) : 0.0; };
    const Rgb cs{ un(src, as, 0), un(src, as, 1), un(src, as, 2) }, cb{ un(dst, ab, 0), un(dst, ab, 1), un(dst, ab, 2) };
    Rgb bl = cs;
    if (m == Mode::Hue || m == Mode::Saturation || m == Mode::Color || m == Mode::Luminosity) bl = nonSeparable(m, cb, cs);
    else if (m != Mode::Normal) bl = { separable(m, cb.r, cs.r), separable(m, cb.g, cs.g), separable(m, cb.b, cs.b) };
    const double s[3] = { cs.r, cs.g, cs.b }, b[3] = { cb.r, cb.g, cb.b }, x[3] = { bl.r, bl.g, bl.b };
    for (int k = 0; k < 3; ++k) {
        const double mixed = (1 - ab) * s[k] + ab * x[k];   // (Cs' : where the backdrop is transparent, the source as it is)
        const double co = as * mixed + ab * b[k] * (1 - as);
        out[k] = (uint8_t)std::clamp(std::floor(co * 255 + .5), 0.0, 255.0);
    }
    out[3] = (uint8_t)std::clamp(std::floor((as + ab * (1 - as)) * 255 + .5), 0.0, 255.0);
}

}
