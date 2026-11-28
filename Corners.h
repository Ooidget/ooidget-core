#pragma once
// A rect's corners (layers.md, Shape: radius and corner): round (a quarter circle), smooth (a quarter superellipse of
// exponent 2 + 3 × smoothing over the radius grown by smoothing × radius), chamfer (a straight cut) or notch (a quarter
// circle cut inward about the corner) - each corner its own radius. The outline as points, clockwise from the top right
// corner's start, as every shape's: the page writes it as a path, the window fills it, the same geometry.
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace ooidget_ui::corners {

enum class Kind { Round, Smooth, Chamfer, Notch };
inline Kind kindOf(const std::string& s) { return s == "smooth" ? Kind::Smooth : s == "chamfer" ? Kind::Chamfer : s == "notch" ? Kind::Notch : Kind::Round; }
// a layer's corner kind: its "corner", round when it gives none or one of no kind
inline Kind kindOf(const nlohmann::json& layer)
{
    const auto c = layer.find("corner");
    return c != layer.end() && c->is_string() ? kindOf(c->get<std::string>()) : Kind::Round;
}
inline const char* nameOf(Kind k) { return k == Kind::Smooth ? "smooth" : k == Kind::Chamfer ? "chamfer" : k == Kind::Notch ? "notch" : "round"; }
// a layer's smoothing for smooth corners, layers.md's 0..1: 0.6 when it gives none
inline constexpr float defaultSmoothing = 0.6f;
inline float smoothingOf(const nlohmann::json& layer)
{
    const auto s = layer.find("smoothing");
    return s != layer.end() && s->is_number() ? std::clamp(s->get<float>(), 0.f, 1.f) : defaultSmoothing;
}

// radius: a number, or [top-left, top-right, bottom-right, bottom-left] as CSS's border-radius gives them
inline std::array<float, 4> radiiOf(const nlohmann::json& r)
{
    if (r.is_number()) {
        const float v = r.get<float>();
        return { v, v, v, v };
    }
    std::array<float, 4> o{ 0, 0, 0, 0 };
    if (r.is_array() && !r.empty())
        for (size_t i = 0; i < 4; ++i) {
            const auto& v = r[std::min(i, r.size() - 1)];
            o[i] = v.is_number() ? v.get<float>() : 0.f;
        }
    return o;
}

// the outline of a w x h rect, its radii [tl, tr, br, bl]
template <class Point> inline void forOutlinePoints(float w, float h, std::array<float, 4> r, Kind kind, float smoothing, Point point)
{
    const float pi2 = 1.57079632679f, s = std::clamp(smoothing, 0.f, 1.f), lim = std::min(w, h) / 2;
    for (auto& v : r) v = std::clamp(v, 0.f, lim);
    // (each corner in turn: top right, bottom right, bottom left, top left - its corner point, and the directions along
    // its two sides away from it: where the outline comes from, and where it goes)
    const float X[4] = { w, w, 0, 0 }, Y[4] = { 0, h, h, 0 };
    const float inX[4] = { -1, 0, 1, 0 }, inY[4] = { 0, -1, 0, 1 }, outX[4] = { 0, -1, 0, 1 }, outY[4] = { 1, 0, -1, 0 };
    const int order[4] = { 1, 2, 3, 0 };   // (radii's index of each: tr, br, bl, tl)
    constexpr int seg = 16;
    for (int k = 0; k < 4; ++k) {
        const float rk = r[order[k]];
        if (rk <= 0) {
            point(X[k], Y[k]);
            continue;
        }
        const auto at = [&](float a, float b) { point(X[k] + inX[k] * a + outX[k] * b, Y[k] + inY[k] * a + outY[k] * b); };   // (a along the side it comes from, b along the side it goes to)
        switch (kind) {
        case Kind::Chamfer:
            at(rk, 0);
            at(0, rk);
            break;
        case Kind::Notch:
            for (int i = 0; i <= seg; ++i) {
                const float t = pi2 * i / seg;
                at(rk * std::cos(t), rk * std::sin(t));
            }
            break;
        case Kind::Smooth: {
            const float e = std::min(lim, rk * (1 + s)), n = 2 + 3 * s;   // (a quarter superellipse about (e, e) from the corner)
            for (int i = 0; i <= seg; ++i) {
                // (at a quarter turn a float's cos is -4e-8, not 0: kept off the negative, whose fractional power is NaN)
                const float t = pi2 * i / seg, c = std::max(0.f, std::cos(t)), sn = std::max(0.f, std::sin(t));
                const float u = std::pow(c, 2 / n), v = std::pow(sn, 2 / n);
                at(e - e * v, e - e * u);
            }
            break;
        }
        default:
            for (int i = 0; i <= seg; ++i) {
                const float t = pi2 * i / seg;
                at(rk - rk * std::sin(t), rk - rk * std::cos(t));
            }
        }
    }
}

inline std::vector<float> outline(float w, float h, std::array<float, 4> r, Kind kind, float smoothing)
{
    std::vector<float> p;
    forOutlinePoints(w, h, r, kind, smoothing, [&](float x, float y) {
        p.push_back(x);
        p.push_back(y);
    });
    return p;
}

}
