#pragma once
// Hairline snap (layers.md, snap): a layer's strokes on the device's pixels - each stroke's width a whole number of device
// pixels (at least one), each straight horizontal or vertical stretch of its centre line moved by less than half a pixel onto
// a pixel's centre (an odd width) or edge (an even one). Geometry in, geometry out: the page writes it as SVG and the window
// draws it, the same coverage on both. Units map to device pixels as device = unit * s + o, the same in x and y.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace ooidget_ui::snap {

struct Map { double s = 1, ox = 0, oy = 0; };

// a stroke's width in device pixels, whole, at least one
inline int deviceWidth(double width, const Map& m) { return std::max(1, (int)std::lround(width * m.s)); }
// a coordinate of a straight stretch moved onto the pixel grid for a stroke dw device pixels wide (in units)
inline double line(double v, double o, int dw, const Map& m)
{
    const double d = v * m.s + o, to = dw % 2 ? std::floor(d) + .5 : std::floor(d + .5);
    return (to - o) / m.s;
}

// A polyline's points (x, y pairs; closed: the last joins the first): each point of a horizontal stretch takes its y snapped,
// each of a vertical one its x - a point between two of them both
inline void points(std::vector<double>& xy, bool closed, int dw, const Map& m)
{
    const size_t n = xy.size() / 2;
    if (n < 2) return;
    std::vector<char> sx(n, 0), sy(n, 0);
    const double eps = 1e-6;
    for (size_t i = 0; i + (closed ? 0 : 1) < n; ++i) {
        const size_t j = (i + 1) % n;
        if (std::abs(xy[2 * i] - xy[2 * j]) < eps) sx[i] = sx[j] = 1;
        if (std::abs(xy[2 * i + 1] - xy[2 * j + 1]) < eps) sy[i] = sy[j] = 1;
    }
    for (size_t i = 0; i < n; ++i) {
        if (sx[i]) xy[2 * i] = line(xy[2 * i], m.ox, dw, m);
        if (sy[i]) xy[2 * i + 1] = line(xy[2 * i + 1], m.oy, dw, m);
    }
}

// A closed outline (x, y pairs) offset by d (outward when positive), each corner mitred - a right-angled one stays square -
// or bevelled past a mitre of 4: a snapped stroke drawn as the ring between its centre line offset by + and - half its width,
// filled, so that no renderer's joins or thin-stroke rules come into it
inline std::vector<double> mitred(const std::vector<double>& xy, double d)
{
    std::vector<double> p;
    const size_t n0 = xy.size() / 2;
    for (size_t i = 0; i < n0; ++i) {   // (repeated points out: an edge of no length has no direction)
        const size_t j = (i + n0 - 1) % n0;
        if (p.empty() || std::hypot(xy[2 * i] - xy[2 * j], xy[2 * i + 1] - xy[2 * j + 1]) > 1e-9) {
            p.push_back(xy[2 * i]);
            p.push_back(xy[2 * i + 1]);
        }
    }
    const size_t n = p.size() / 2;
    if (n < 3) return p;
    double area = 0;
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        area += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
    }
    const double side = area >= 0 ? 1 : -1;   // (which side is out: the edges' left normals, or their right)
    const auto normal = [&](size_t i) {
        const size_t j = (i + 1) % n;
        const double ex = p[2 * j] - p[2 * i], ey = p[2 * j + 1] - p[2 * i + 1], l = std::hypot(ex, ey);
        return std::pair{ side * ey / l, -side * ex / l };
    };
    std::vector<double> out;
    out.reserve(p.size() + 8);
    for (size_t i = 0; i < n; ++i) {
        const auto [ax, ay] = normal((i + n - 1) % n);
        const auto [bx, by] = normal(i);
        const double dot = ax * bx + ay * by, x = p[2 * i], y = p[2 * i + 1];
        if (1 + dot > 2.0 / 16) {
            const double k = d / (1 + dot);
            out.push_back(x + k * (ax + bx));
            out.push_back(y + k * (ay + by));
        }   // (the mitre: within 4)
        else {
            out.push_back(x + d * ax);
            out.push_back(y + d * ay);
            out.push_back(x + d * bx);
            out.push_back(y + d * by);
        }   // (a sharp turn: bevelled)
    }
    return out;
}

namespace detail {
inline std::string num(double v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.4f", v);
    std::string s = b;
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}
struct Attr { std::string name, value; };
struct Tag {
    std::string name;
    std::vector<Attr> attrs;
    bool selfClosing = false;
};
inline const std::string* get(const Tag& t, const char* n)
{
    for (const auto& a : t.attrs)
        if (a.name == n) return &a.value;
    return nullptr;
}
inline void set(Tag& t, const char* n, const std::string& v)
{
    for (auto& a : t.attrs)
        if (a.name == n) {
            a.value = v;
            return;
        }
    t.attrs.push_back({ n, v });
}
inline std::string write(const Tag& t)
{
    std::string o = "<" + t.name;
    for (const auto& a : t.attrs) o += " " + a.name + "=\"" + a.value + "\"";
    return o + (t.selfClosing ? "/>" : ">");
}
// one attribute of a start tag at p (name="value", either quote): added to t and p moved past it; false when it is not one
inline bool attribute(const std::string& s, size_t& p, Tag& t)
{
    const size_t a = p;
    while (p < s.size() && !std::strchr("= \t\r\n/>", s[p])) ++p;
    if (p >= s.size() || s[p] != '=' || p + 1 >= s.size() || (s[p + 1] != '"' && s[p + 1] != '\'')) return false;
    const size_t e = s.find(s[p + 1], p + 2);
    if (e == std::string::npos) return false;
    t.attrs.push_back({ s.substr(a, p - a), s.substr(p + 2, e - p - 2) });
    p = e + 1;
    return true;
}
// a start tag's name and attributes ("" name: not one this reads - kept as written)
inline bool parse(const std::string& s, Tag& t)
{
    size_t p = 1;
    while (p < s.size() && !std::strchr(" \t\r\n/>", s[p])) ++p;
    t.name = s.substr(1, p - 1);
    for (;;) {
        while (p < s.size() && std::strchr(" \t\r\n", s[p])) ++p;
        if (p >= s.size()) return false;
        if (s[p] == '>') return true;
        if (s[p] == '/') {
            t.selfClosing = true;
            return true;
        }
        if (!attribute(s, p, t)) return false;
    }
}
inline std::vector<double> numbers(const std::string& s)
{
    std::vector<double> out;
    const char* p = s.c_str();
    char* e = nullptr;
    while (*p) {
        if (std::strchr(" ,\t\r\n", *p)) {
            ++p;
            continue;
        }
        const double v = std::strtod(p, &e);
        if (e == p) break;
        out.push_back(v);
        p = e;
    }
    return out;
}

// A path segment made absolute: M L C Q A Z, each with its end last
struct Segment {
    char c;
    std::vector<double> v;
};
// a path's d as it is read: the position in it, its separators skipped and its numbers taken
struct PathReader {
    const char* p;
    void skip()
    {
        while (*p && std::strchr(" ,\t\r\n", *p)) ++p;
    }
    bool more()   // (a number next)
    {
        skip();
        return *p && (std::isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.');
    }
    bool take(int k, std::vector<double>& v)   // (k numbers onto v; false when there are fewer)
    {
        for (int i = 0; i < k; ++i) {
            if (!more()) return false;
            char* e;
            v.push_back(std::strtod(p, &e));
            p = e;
        }
        return true;
    }
};
// how many numbers a command (upper case) takes; -1 for one this does not read
inline int arity(char C) { return C == 'M' || C == 'L' || C == 'T' ? 2 : C == 'H' || C == 'V' ? 1 : C == 'C' ? 6 : C == 'S' || C == 'Q' ? 4 : C == 'A' ? 7 : -1; }
// the command a segment is written as (T and S: as what they draw, near enough for a snap - their reflected control
// point taken as the end)
inline char drawnAs(char C) { return C == 'H' || C == 'V' || C == 'T' ? 'L' : C == 'S' ? 'C' : C; }
// a command's numbers v made absolute from the current point (cx, cy): H and V as the point they reach
inline void absolute(char C, bool rel, double cx, double cy, std::vector<double>& v)
{
    if (C == 'H') {
        v = { rel ? cx + v[0] : v[0], cy };
    } else if (C == 'V') {
        v = { cx, rel ? cy + v[0] : v[0] };
    } else if (C == 'A') {
        if (rel) {
            v[5] += cx;
            v[6] += cy;
        }
    } else if (rel)
        for (size_t i = 0; i < v.size(); i += 2) {
            v[i] += cx;
            v[i + 1] += cy;
        }
}
// a path's d as absolute segments; false when it holds what this does not read
inline bool segmentsOf(const std::string& d, std::vector<Segment>& segs)
{
    PathReader r{ d.c_str() };
    double cx = 0, cy = 0, sx = 0, sy = 0;
    char cmd = 0;
    while (*r.p) {
        r.skip();
        if (!*r.p) break;
        if (std::isalpha((unsigned char)*r.p)) cmd = *r.p++;
        else if (!cmd) return false;
        const bool rel = std::islower((unsigned char)cmd) != 0;
        const char C = (char)std::toupper((unsigned char)cmd);
        std::vector<double> v;
        if (C == 'Z') {
            segs.push_back({ 'Z', { sx, sy } });
            cx = sx;
            cy = sy;
            continue;
        }
        const int k = arity(C);
        if (k < 0 || !r.take(k, v)) return false;
        absolute(C, rel, cx, cy, v);
        if (C == 'S') v.insert(v.begin(), { cx, cy });
        segs.push_back({ drawnAs(C), v });
        cx = v[v.size() - 2];
        cy = v.back();
        if (C == 'M') {
            sx = cx;
            sy = cy;
            cmd = rel ? 'l' : 'L';
        }
    }
    return true;
}
// (the points: each segment's end; a straight segment's start is the end before it) which of them snap in x, and in y
inline void straightEnds(const std::vector<Segment>& segs, std::vector<char>& snapX, std::vector<char>& snapY)
{
    for (size_t i = 1; i < segs.size(); ++i) {
        if (segs[i].c != 'L' && segs[i].c != 'Z') continue;
        const auto& a = segs[i - 1].v;
        const auto& b = segs[i].v;
        const double ax = a[a.size() - 2], ay = a.back(), bx = b[b.size() - 2], by = b.back();
        if (std::abs(ax - bx) < 1e-6) snapX[i - 1] = snapX[i] = 1;
        if (std::abs(ay - by) < 1e-6) snapY[i - 1] = snapY[i] = 1;
    }
}
// each segment's end snapped where it is marked, a curve's control points moved with the end next to them
inline void snapEnds(std::vector<Segment>& segs, const std::vector<char>& snapX, const std::vector<char>& snapY, int dw, const Map& m)
{
    for (size_t i = 0; i < segs.size(); ++i) {
        auto& v = segs[i].v;
        const double ex = v[v.size() - 2], ey = v.back();
        const double nx = snapX[i] ? line(ex, m.ox, dw, m) : ex, ny = snapY[i] ? line(ey, m.oy, dw, m) : ey;
        if (segs[i].c == 'C' || segs[i].c == 'Q') {
            v[v.size() - 4] += nx - ex;
            v[v.size() - 3] += ny - ey;
        }   // (the control point next to the end: with it)
        if (segs[i].c == 'C' && i > 0) {   // (the first, next to the start: with the start)
            const auto& a = segs[i - 1].v;
            const double px = a[a.size() - 2], py = a.back();
            v[0] += (snapX[i - 1] ? line(px, m.ox, dw, m) : px) - px;
            v[1] += (snapY[i - 1] ? line(py, m.oy, dw, m) : py) - py;
        }
        v[v.size() - 2] = nx;
        v.back() = ny;
    }
}
// segments written as a path's d
inline std::string written(const std::vector<Segment>& segs)
{
    std::string o;
    for (const auto& s : segs) {
        if (s.c == 'Z') {
            o += "Z";
            continue;
        }
        o += s.c;
        for (size_t i = 0; i < s.v.size(); ++i) o += (i ? " " : "") + num(s.v[i]);
    }
    return o;
}
// a path's d with its straight horizontal and vertical stretches snapped: its commands made absolute; a curve's control points
// moved with the end they leave from or arrive at
inline std::string path(const std::string& d, int dw, const Map& m)
{
    std::vector<Segment> segs;
    if (!segmentsOf(d, segs)) return d;
    const size_t n = segs.size();
    std::vector<char> snapX(n, 0), snapY(n, 0);
    straightEnds(segs, snapX, snapY);
    snapEnds(segs, snapX, snapY, dw, m);
    return written(segs);
}

// What a stroked element passes to those inside it
struct Inherit {
    bool stroked = false;
    double width = 1, written = 1;
    bool transformed = false;
};   // (written: the width the output gives it)
// an attribute's number, 0 when it is not given
inline double numberAttr(const Tag& t, const char* n) { return std::atof(get(t, n) ? get(t, n)->c_str() : "0"); }
// a rect's edges snapped
inline void snapRect(Tag& t, int dw, const Map& m)
{
    const double x = numberAttr(t, "x"), y = numberAttr(t, "y");
    const double w = numberAttr(t, "width"), h = numberAttr(t, "height");
    const double x0 = line(x, m.ox, dw, m), x1 = line(x + w, m.ox, dw, m), y0 = line(y, m.oy, dw, m), y1 = line(y + h, m.oy, dw, m);
    set(t, "x", num(x0));
    set(t, "y", num(y0));
    set(t, "width", num(x1 - x0));
    set(t, "height", num(y1 - y0));
}
// a line's ends snapped, when it is straight across or down
inline void snapLine(Tag& t, int dw, const Map& m)
{
    double v[4];
    int k = 0;
    for (const char* a : { "x1", "y1", "x2", "y2" }) v[k++] = get(t, a) ? std::atof(get(t, a)->c_str()) : 0;
    if (std::abs(v[0] - v[2]) < 1e-6) { v[0] = v[2] = line(v[0], m.ox, dw, m); }
    if (std::abs(v[1] - v[3]) < 1e-6) { v[1] = v[3] = line(v[1], m.oy, dw, m); }
    k = 0;
    for (const char* a : { "x1", "y1", "x2", "y2" }) set(t, a, num(v[k++]));
}
// a polyline's or polygon's points snapped
inline void snapPoints(Tag& t, int dw, const Map& m)
{
    std::vector<double> xy = numbers(*get(t, "points"));
    points(xy, t.name == "polygon", dw, m);
    std::string s;
    for (size_t k = 0; k + 1 < xy.size(); k += 2) s += (k ? " " : "") + num(xy[k]) + "," + num(xy[k + 1]);
    set(t, "points", s);
}
// a stroked shape's geometry snapped for a stroke dw device pixels wide
inline void snapShape(Tag& t, int dw, const Map& m)
{
    if (t.name == "rect") snapRect(t, dw, m);
    else if (t.name == "line") snapLine(t, dw, m);
    else if ((t.name == "polyline" || t.name == "polygon") && get(t, "points")) snapPoints(t, dw, m);
    else if (t.name == "path" && get(t, "d")) set(t, "d", path(*get(t, "d"), dw, m));
}
// an element's stroke, from what it inherits and its own attributes, its width made whole device pixels and its shape
// snapped when it is stroked and under no transform: what it passes on
inline Inherit styled(Tag& t, Inherit here, const Map& m)
{
    if (const auto* s = get(t, "stroke")) here.stroked = *s != "none";
    if (const auto* w = get(t, "stroke-width")) here.width = here.written = std::atof(w->c_str());
    if (get(t, "transform")) here.transformed = true;
    if (!here.transformed && get(t, "stroke-width")) {
        here.written = deviceWidth(here.width, m) / m.s;
        set(t, "stroke-width", num(here.written));
    }   // (a width given here: whole pixels, for what it strokes and what inherits it)
    if (here.stroked && !here.transformed) {
        const int dw = deviceWidth(here.width, m);
        if (t.name != "g" && t.name != "svg" && std::abs(dw / m.s - here.written) > 1e-9) {
            here.written = dw / m.s;
            set(t, "stroke-width", num(here.written));
        }
        snapShape(t, dw, m);
    }
    return here;
}
}

// An SVG fragment's stroked shapes snapped: each element that is stroked (its own stroke or one it inherits) and under no
// transform - a rect's edges, a line's, a polyline's or polygon's points, a path's straight stretches - and every
// stroke-width made whole device pixels. What it cannot read is left as written.
inline std::string svg(const std::string& markup, const Map& m)
{
    using namespace detail;
    std::vector<Inherit> stack{ {} };
    std::string out;
    out.reserve(markup.size() + 64);
    for (size_t i = 0; i < markup.size();) {
        if (markup[i] != '<') {
            const size_t e = markup.find('<', i);
            out.append(markup, i, e == std::string::npos ? std::string::npos : e - i);
            if (e == std::string::npos) break;
            i = e;
            continue;
        }
        const size_t e = markup.find('>', i);
        if (e == std::string::npos) {
            out.append(markup, i, std::string::npos);
            break;
        }
        const std::string raw = markup.substr(i, e + 1 - i);
        i = e + 1;
        if (raw.size() > 1 && raw[1] == '/') {
            if (stack.size() > 1) stack.pop_back();
            out += raw;
            continue;
        }
        Tag t;
        if (raw.size() < 2 || raw[1] == '!' || raw[1] == '?' || !parse(raw, t)) {
            out += raw;
            continue;
        }
        const Inherit here = styled(t, stack.back(), m);
        out += write(t);
        if (!t.selfClosing) stack.push_back(here);
    }
    return out;
}

}
