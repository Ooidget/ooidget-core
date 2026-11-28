#pragma once
// A repeated gradient (effects.md, Gradients: repeat) as plain stops: its period laid as many times as the shape reaches,
// so no renderer is asked for SVG's spreadMethod (not every one has it) and every one draws the same. One expansion for
// the page's markup and the window's canvas.
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace ooidget_ui::gradient {

using json = nlohmann::json;

// stops written once a period, laid `periods` times over 0..1 (each [offset, colour] or [offset, colour, alpha])
inline json repeated(const json& stops, int periods)
{
    json out = json::array();
    if (!stops.is_array()) return out;
    for (int p = 0; p < periods; ++p)
        for (const auto& t : stops) {
            if (!t.is_array() || t.size() < 2 || !t[0].is_number()) continue;
            json s = t;
            s[0] = (p + t[0].get<double>()) / periods;
            out.push_back(std::move(s));
        }
    return out;
}

// how many periods a repeated gradient needs to cover its shape: a linear's whole length is its box's, so `repeat`; a
// radial's reaches past its radii to the box's farthest corner (reach: that distance over the radii, >= 1)
inline int periodsFor(int repeat, double reach = 1) { return std::max(1, (int)std::ceil(std::max(1, repeat) * std::max(1.0, reach) - 1e-9)); }

// a radial's reach: its box's farthest corner from its centre, in units of its radii (cx, cy, rx, ry as fractions of the box)
inline double radialReach(double cx, double cy, double rx, double ry)
{
    double most = 1;
    for (const double x : { 0.0, 1.0 })
        for (const double y : { 0.0, 1.0 }) most = std::max(most, std::hypot(rx > 0 ? (x - cx) / rx : 0, ry > 0 ? (y - cy) / ry : 0));
    return most;
}

// a gradient member (linear or radial) with its repeat expanded: its stops laid over all it covers, a radial's radii grown
// to cover them, repeat gone. Unrepeated, as it was
inline json expanded(const json& g, bool radial)
{
    const int rep = std::max(1, g.value("repeat", 1));
    if (rep < 2 || !g.contains("stops") || !g["stops"].is_array()) return g;
    json o = g;
    o.erase("repeat");
    if (!radial) {
        o["stops"] = repeated(g["stops"], rep);
        return o;
    }
    const double cx = g.value("cx", .5), cy = g.value("cy", .5), rx = g.value("rx", .5), ry = g.value("ry", .5);
    const int n = periodsFor(rep, radialReach(cx, cy, rx, ry));
    o["stops"] = repeated(g["stops"], n);
    o["rx"] = rx * n / rep;
    o["ry"] = ry * n / rep;   // (each period still rx / repeat wide)
    return o;
}

}
