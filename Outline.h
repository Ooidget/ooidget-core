#pragma once
// An outline's geometry: a layer's shape as points (a path, a polygon, an ellipse, a rounded rectangle), its
// operations (offset, bulge, corners cut) and its bounds.
// Shared by the core and every renderer of its draw list (the native canvas's host, the page's SVG), so that each reads
// these as the others do.
#include "Corners.h"
#include "Rect.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace ooidget::render {
using json = nlohmann::json;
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
}
