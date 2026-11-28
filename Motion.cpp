#include "Motion.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <array>
#include <optional>
#include <regex>
#include <sstream>
#include <vector>

namespace ooidget_ui::motion {
namespace {
std::string trim(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\n\r"), b = s.find_last_not_of(" \t\n\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// a linear() point as written: its value, and where it falls when it says (0..1)
using LinearStop = std::pair<double, std::optional<double>>;
// one comma-separated part of linear(): a value and none, one or more percentages - a point for each - appended to pts;
// false when it is not a number (an empty part adds none)
bool parseLinearPart(const std::string& part, std::vector<LinearStop>& pts)
{
    std::stringstream ws(part);
    std::vector<std::string> w;
    std::string x;
    while (ws >> x) w.push_back(x);
    if (w.empty()) return true;
    char* e = nullptr;
    const double v = std::strtod(w[0].c_str(), &e);
    if (e == w[0].c_str() || !std::isfinite(v)) return false;
    if (w.size() == 1) pts.push_back({ v, std::nullopt });
    else
        for (size_t k = 1; k < w.size(); ++k) {
            const double a = std::strtod(w[k].c_str(), &e) / 100;
            if (!std::isfinite(a)) return false;
            pts.push_back({ v, a });
        }
    return true;
}
// where each of at least two points falls: the first at 0, the last at 1, none before the one before it, missing ones spread
// evenly between their neighbours
void placeLinearStops(std::vector<LinearStop>& pts)
{
    if (!pts.front().second) pts.front().second = 0;
    if (!pts.back().second) pts.back().second = 1;
    double top = *pts.front().second;
    for (size_t i = 1; i < pts.size(); ++i)
        if (pts[i].second) {
            pts[i].second = std::max(*pts[i].second, top);
            top = *pts[i].second;
        }
    for (size_t i = 1; i < pts.size(); ++i) {
        if (pts[i].second) continue;
        size_t j = i;
        while (!pts[j].second) ++j;
        const double a = *pts[i - 1].second, b = *pts[j].second;
        for (size_t k = i; k < j; ++k) pts[k].second = a + ((b - a) * (double)(k - i + 1)) / (double)(j - i + 1);
    }
}
// linear(): a curve through points [CSS-EASING-2] - each a value and where it falls (percentages; missing ones spread evenly
// between their neighbours, the first at 0 %, the last at 100 %, none before the one before it); straight between them
std::optional<std::vector<std::pair<double, double>>> linearPoints(const std::string& t)
{
    if (t.rfind("linear(", 0) != 0 || t.back() != ')') return std::nullopt;
    const std::string inner = t.substr(7, t.size() - 8);
    std::vector<LinearStop> pts;
    std::stringstream parts(inner);
    std::string part;
    while (std::getline(parts, part, ','))
        if (!parseLinearPart(part, pts)) return std::nullopt;
    if (pts.size() < 2) return std::nullopt;
    placeLinearStops(pts);
    std::vector<std::pair<double, double>> out;
    for (const auto& [v, a] : pts) out.push_back({ v, *a });
    return out;
}
// linear()'s curve through its points: straight between them, flat before the first and after the last
std::function<double(double)> linearCurve(const std::vector<std::pair<double, double>>& points)
{
    return [ps = points](double u) {
        if (u <= ps[0].second) return ps[0].first;
        for (size_t i = 1; i < ps.size(); ++i)
            if (u <= ps[i].second) {
                const auto& a = ps[i - 1];
                const auto& b = ps[i];
                return b.second > a.second ? a.first + ((b.first - a.first) * (u - a.second)) / (b.second - a.second) : b.first;
            }
        return ps.back().first;
    };
}
// cubic-bezier()'s curve with the control points p (x1, y1, x2, y2)
std::function<double(double)> cubicCurve(const std::array<double, 4>& p)
{
    const double x1 = p[0], y1 = p[1], x2 = p[2], y2 = p[3];
    // (a cubic Bezier from (0, 0) to (1, 1): its x for a parameter solved by bisection, then its y)
    auto bez = [](double a, double b, double s) { return 3 * a * s * (1 - s) * (1 - s) + 3 * b * s * s * (1 - s) + s * s * s; };
    return [=](double u) {
        if (u <= 0) return 0.0;
        if (u >= 1) return 1.0;
        double lo = 0, hi = 1, s = u;
        for (int i = 0; i < 40; ++i) {
            s = (lo + hi) / 2;
            if (bez(x1, x2, s) < u) lo = s;
            else hi = s;
        }
        return bez(y1, y2, s);
    };
}
}

std::function<double(double)> easing(const std::string& text)
{
    const std::string t = trim(text.empty() ? std::string("ease") : text);
    std::array<double, 4> p{ .25, .1, .25, 1 };
    bool linear = false;
    if (t == "linear") linear = true;
    else if (t == "ease") p = { .25, .1, .25, 1 };
    else if (t == "ease-in") p = { .42, 0, 1, 1 };
    else if (t == "ease-out") p = { 0, 0, .58, 1 };
    else if (t == "ease-in-out") p = { .42, 0, .58, 1 };
    else if (const auto pts = linearPoints(t)) return linearCurve(*pts);
    else {
        static const std::regex cb(R"(^cubic-bezier\(\s*([-\d.e]+)\s*,\s*([-\d.e]+)\s*,\s*([-\d.e]+)\s*,\s*([-\d.e]+)\s*\)$)");
        std::smatch m;
        if (std::regex_match(t, m, cb)) p = { std::stod(m[1]), std::stod(m[2]), std::stod(m[3]), std::stod(m[4]) };
    }
    if (linear) return [](double u) { return u; };
    return cubicCurve(p);
}

double presenceStep(Presence& p, bool on, double now, bool& moving)
{
    const double target = on ? 1 : 0;
    if (!p.started) {
        p = { target, target, now, on, true };
        moving = false;
        return target;
    }
    if (p.on != on) {
        p.on = on;
        p.from = p.show;
        p.t0 = now;
    }
    if (p.show != target) {
        const double u = std::min(1.0, (now - p.t0) / 220);
        p.show = on ? std::min(1.0, p.from + u) : std::max(0.0, p.from - u);
    }
    const double s = p.show;
    moving = s != target;
    return s < 1 ? (s < .5 ? 4 * s * s * s : 1 - std::pow(-2 * s + 2, 3) / 2) : 1;
}

bool moveTo(State& m, const Spec& motion, double target, double now)
{
    if (!m.started) {
        m = { target, 0, target, target, now, now, true };
        return false;
    }
    if (target != m.to) m.rising = target > m.value;   // (a new target: the way it goes is the way it lies from where the motion is now)
    const Spec& spec = m.rising ? (motion.on ? *motion.on : motion) : (motion.off ? *motion.off : motion);
    if (spec.jump) {
        m.value = m.from = m.to = target;
        m.velocity = 0;
        m.t0 = m.at = now;
        return false;
    }
    if (spec.spring) {
        m.to = target;
        // (fixed 1 ms steps, semi-implicit Euler: the same steps on every runtime, so the same values)
        for (double t = m.at; t + 1 <= now; t += 1) {
            const double a = -spec.stiffness * (m.value - m.to) - spec.damping * m.velocity;
            m.velocity += a / 1000;
            m.value += m.velocity / 1000;
            m.at = t + 1;
        }
        const bool settled = std::abs(m.value - m.to) < 1e-4 && std::abs(m.velocity) < 1e-3;
        if (settled) {
            m.value = m.to;
            m.velocity = 0;
        }
        return !settled;
    }
    if (target != m.to) {
        m.from = m.value;
        m.to = target;
        m.t0 = now;
    }   // (a new target: from where it is now)
    const double u = std::min(1.0, (now - m.t0) / std::max(1.0, spec.duration));
    m.value = m.from + (m.to - m.from) * easing(spec.easing)(u);
    m.at = now;
    return u < 1;
}

namespace {
// a number member, or the default when it is absent or not a number (a duration whose token did not resolve is a string, or absent)
double numberOf(const nlohmann::json& j, const char* key, double fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : fallback;
}
// the members of j over s: a spring if it names one; eased, not a spring, if it names a duration or an easing and no spring
void read(Spec& s, const nlohmann::json& j)
{
    if (!j.is_object()) return;
    s.jump = j.contains("jump") && j["jump"].is_boolean() ? j["jump"].get<bool>() : s.jump;
    const auto spring = j.find("spring");
    if (spring != j.end() && spring->is_object()) {
        s.spring = true;
        s.stiffness = numberOf(*spring, "stiffness", 170);
        s.damping = numberOf(*spring, "damping", 26);
    } else if (j.contains("duration") || j.contains("easing")) s.spring = false;
    s.duration = numberOf(j, "duration", s.duration);
    if (j.contains("easing") && j["easing"].is_string()) s.easing = j["easing"].get<std::string>();
}
}

Spec specOf(const nlohmann::json& j)
{
    Spec s;
    read(s, j);
    if (!j.is_object()) return s;
    for (const auto& [name, way] : { std::pair{ "on", &Spec::on }, std::pair{ "off", &Spec::off } }) {
        const auto it = j.find(name);
        if (it == j.end() || !it->is_object()) continue;
        Spec w = s;
        w.on = w.off = nullptr;
        read(w, *it);
        s.*way = std::make_shared<const Spec>(std::move(w));
    }
    return s;
}

nlohmann::json tokensWithBuiltins(const nlohmann::json& tokens)
{
    nlohmann::json all = { { "motion.duration.fast", 50 }, { "motion.duration.regular", 80 }, { "motion.duration.slow", 240 } };
    if (tokens.is_object())
        for (const auto& [k, v] : tokens.items()) all[k] = v;
    return all;
}

}
