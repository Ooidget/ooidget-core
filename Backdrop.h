#pragma once
// Backdrop (effects.md, Backdrop and glass): what is painted under a layer, inside its outline, blurred, saturated,
// brightened and tinted - the page's SVG filter on a redrawn copy of the scene, the window's same steps on its own pixels.
// One reading of the effect, one colour matrix (Filter Effects 1's saturate and a linear brightness, sRGB-encoded) for both.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "BackdropFilter.h"

namespace ooidget_ui::backdrop {

using json = nlohmann::json;

struct Spec {
    float blur = 0, saturate = 1, brightness = 1;   // (blur: twice the standard deviation, units)
    std::string tint;
    float tintOpacity = 0;   // (tint: a colour, "" none)
    float refract = 0, refractWidth = 0;   // (refraction: amount and width, units; 0 none)
};

inline bool is(const json& e) { return e.is_object() && e.value("type", std::string()) == "backdrop"; }

inline Spec of(const json& e)
{
    Spec s;
    const auto num = [&](const char* k, float d) {
        const auto it = e.find(k);
        return it != e.end() && it->is_number() ? it->get<float>() : d;
    };
    s.blur = std::clamp(num("blur", 0), 0.f, 256.f);
    s.saturate = std::max(0.f, num("saturate", 1));
    s.brightness = std::max(0.f, num("brightness", 1));
    if (const auto t = e.find("tint"); t != e.end() && t->is_object()) {
        if (const auto c = t->find("color"); c != t->end() && c->is_string()) s.tint = c->get<std::string>();
        s.tintOpacity = std::clamp(t->value("opacity", 1.f), 0.f, 1.f);
    }
    if (const auto r = e.find("refraction"); r != e.end() && r->is_object()) {
        s.refract = std::clamp(r->value("amount", 0.f), 0.f, 128.f);
        s.refractWidth = std::clamp(r->value("width", 0.f), 0.f, 512.f);
        if (s.refractWidth <= 0) s.refract = 0;
    }
    return s;
}

// the colour matrix, 4 x 5 row-major on straight RGBA 0..1: saturate (Filter Effects 1, feColorMatrix type="saturate"), then
// brightness (a linear slope on R, G and B)
inline std::array<float, 20> matrix(const Spec& s)
{
    const float v = s.saturate, b = s.brightness;
    const float m[3][3] = { { .213f + .787f * v, .715f - .715f * v, .072f - .072f * v },
                            { .213f - .213f * v, .715f + .285f * v, .072f - .072f * v },
                            { .213f - .213f * v, .715f - .715f * v, .072f + .928f * v } };
    std::array<float, 20> o{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) o[r * 5 + c] = m[r][c] * b;
    o[18] = 1;
    return o;
}

}
