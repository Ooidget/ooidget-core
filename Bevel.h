#pragma once
// Bevel and emboss (effects.md, Bevel and emboss): a bevel is two shadows of the outline offset along a light that does
// not turn - inner shadows inside it, drop shadows knocked out of it outside - so the page and the window draw it as they
// draw shadows. One expansion, before either draws.
#include <algorithm>
#include <cmath>
#include <string>
#include <nlohmann/json.hpp>
#include <numbers>

namespace ooidget_ui::bevel {

using json = nlohmann::json;

// one light (highlight or shadow): the effect's member k's colour and opacity over the defaults, the opacity times depth
inline json lightOf(const json& e, const char* k, const char* colour, double opacity, double depth)
{
    const json l = e.value(k, json::object());
    return json{ { "color", l.is_object() && l.contains("color") ? l["color"] : json(colour) },
                 { "opacity", std::min(1.0, (l.is_object() && l.contains("opacity") && l["opacity"].is_number() ? l["opacity"].get<double>() : opacity) * depth) } };
}

// the light every pair of shadows shares: its altitude and angle (radians) and the blur soften adds
struct Light { double altitude, angle, soften; };

// one pair of shadows of size sz - the highlight h and the shadow s, inner or outer (knocked out) - appended to out
inline void shadowPair(const Light& g, bool inner, double sz, const json& h, const json& s, json& out)
{
    const double d = sz * std::cos(g.altitude), lx = d * std::sin(g.angle), ly = -d * std::cos(g.angle), blur = sz + g.soften;
    // (inner: the lit edge faces the light, its shadow thrown away from it; outer: the ground on the light's side lit)
    const double k = inner ? -1 : 1;
    for (const auto& [l, sgn] : { std::pair<const json&, double>{ h, k }, { s, -k } }) {
        json sh = { { "type", inner ? "innerShadow" : "dropShadow" }, { "x", sgn * lx }, { "y", sgn * ly }, { "blur", blur }, { "spread", 0 }, { "color", l["color"] }, { "opacity", l["opacity"] } };
        if (!inner) sh["knockout"] = true;
        out.push_back(std::move(sh));
    }
}

// the effect's shadows, in painting order, appended to out
inline void expand(const json& e, json& out)
{
    const auto num = [&](const char* k, double d) {
        const auto it = e.find(k);
        return it != e.end() && it->is_number() ? it->get<double>() : d;
    };
    const double pi = std::numbers::pi, size = std::max(0.0, num("size", 4)), soften = std::max(0.0, num("soften", 0));
    const double depth = std::clamp(num("depth", 1), 0.0, 10.0), angle = num("angle", 120) * pi / 180, altitude = std::clamp(num("altitude", 30), 0.0, 90.0) * pi / 180;
    const std::string style = e.value("style", std::string("inner"));
    json hi = lightOf(e, "highlight", "#ffffff", .35, depth), lo = lightOf(e, "shadow", "#000000", .45, depth);
    if (e.value("direction", std::string("up")) == "down") std::swap(hi, lo);
    const Light g{ altitude, angle, soften };
    const auto pair = [&](bool inner, double sz, const json& h, const json& s) { shadowPair(g, inner, sz, h, s, out); };
    if (style == "outer") pair(false, size, hi, lo);
    else if (style == "emboss") {
        pair(true, size / 2, hi, lo);
        pair(false, size / 2, hi, lo);
    } else if (style == "pillow") {
        pair(true, size, hi, lo);
        pair(false, size, lo, hi);
    } else pair(true, size, hi, lo);
}

}
