// SVG conversion to standard Ooidget shapes and structure-preserving authoring operations.
// Unsupported drawing semantics are errors, never a partially imported picture.
#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace ooidget_ui::authoring {
namespace svg_detail {
using json = nlohmann::json;
constexpr double pi = 3.14159265358979323846;
inline std::string number(double x)
{
    if (!std::isfinite(x)) throw std::runtime_error("Non-finite SVG number");
    std::ostringstream s;
    s << std::setprecision(12) << (x == 0 ? 0 : x);
    return s.str();
}
inline void space(const std::string& s, size_t& p)
{
    while (p < s.size() && (std::isspace((unsigned char)s[p]) || s[p] == ',')) ++p;
}
inline double readNumber(const std::string& s, size_t& p)
{
    space(s, p);
    char* end = nullptr;
    const char* start = s.c_str() + p;
    const double v = std::strtod(start, &end);
    if (end == start || !std::isfinite(v)) throw std::runtime_error("Invalid SVG number");
    p += end - start;
    return v;
}
inline double scalar(const std::string& s)
{
    size_t p = 0;
    const double n = readNumber(s, p);
    space(s, p);
    if (p != s.size()) throw std::runtime_error("SVG units other than unitless user units are unsupported");
    return n;
}
inline std::vector<double> numbers(const std::string& s)
{
    size_t p = 0;
    std::vector<double> out;
    space(s, p);
    while (p < s.size()) {
        out.push_back(readNumber(s, p));
        space(s, p);
    }
    return out;
}
// (a path command's n arguments at p)
inline std::vector<double> readNumbers(const std::string& s, size_t& p, int n)
{
    std::vector<double> out;
    for (int i = 0; i < n; ++i) out.push_back(readNumber(s, p));
    return out;
}
inline std::string trim(std::string s)
{
    const auto a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
inline std::string escape(const std::string& s)
{
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}
inline std::string unescape(std::string s)
{
    const std::pair<const char*, const char*> entities[] = { { "&quot;", "\"" }, { "&apos;", "'" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&amp;", "&" } };
    std::string out;
    for (size_t p = 0; p < s.size();) {
        if (s[p] != '&') {
            out += s[p++];
            continue;
        }
        bool found = false;
        for (const auto& e : entities)
            if (s.compare(p, std::char_traits<char>::length(e.first), e.first) == 0) {
                out += e.second;
                p += std::char_traits<char>::length(e.first);
                found = true;
                break;
            }
        if (!found) throw std::runtime_error("Unsupported XML entity");
    }
    return out;
}
// (XML whitespace only; SVG number lists also separate with commas, see space)
inline void skipXmlSpace(const std::string& s, size_t& p)
{
    while (p < s.size() && std::isspace((unsigned char)s[p])) ++p;
}
// (steps over an XML comment at p; false when there is none)
inline bool skipComment(const std::string& s, size_t& p)
{
    if (s.compare(p, 4, "<!--") != 0) return false;
    const auto end = s.find("-->", p + 4);
    if (end == std::string::npos) throw std::runtime_error("Unterminated SVG comment");
    p = end + 3;
    return true;
}
// (steps over a declaration or processing instruction starting with opener at p; false when there is none)
inline bool skipDeclaration(const std::string& s, size_t& p, const std::string& opener)
{
    if (s.compare(p, opener.size(), opener) != 0) return false;
    const auto end = s.find("?>", p + opener.size());
    if (end == std::string::npos) throw std::runtime_error("Unterminated XML declaration");
    p = end + 2;
    return true;
}
using Attrs = std::map<std::string, std::string>;
struct Tag {
    std::string name;
    Attrs attrs;
    bool closing = false, empty = false;
    std::map<std::string, std::pair<size_t, size_t>> spans;
};
inline std::string word(const std::string& s, size_t& p)
{
    const size_t start = p;
    while (p < s.size() && (std::isalnum((unsigned char)s[p]) || s[p] == '-' || s[p] == ':' || s[p] == '_')) ++p;
    if (start == p) throw std::runtime_error("Invalid XML name");
    return s.substr(start, p - start);
}
// (one quoted attribute at p, recorded with the span of its raw value)
inline void attribute(const std::string& s, size_t& p, Tag& t)
{
    const std::string key = word(s, p);
    skipXmlSpace(s, p);
    if (p >= s.size() || s[p++] != '=') throw std::runtime_error("Expected SVG attribute value");
    skipXmlSpace(s, p);
    if (p >= s.size() || (s[p] != '\'' && s[p] != '"')) throw std::runtime_error("SVG attributes must be quoted");
    const char quote = s[p++];
    const size_t start = p;
    while (p < s.size() && s[p] != quote) ++p;
    if (p == s.size()) throw std::runtime_error("Unterminated SVG attribute");
    if (!t.attrs.emplace(key, unescape(s.substr(start, p - start))).second) throw std::runtime_error("Duplicate SVG attribute");
    t.spans[key] = { start, p };
    ++p;
}
inline Tag tag(const std::string& s, size_t& p)
{
    if (s[p++] != '<') throw std::runtime_error("Expected SVG tag");
    Tag t;
    if (p < s.size() && s[p] == '/') {
        t.closing = true;
        ++p;
    }
    t.name = word(s, p);
    while (true) {
        skipXmlSpace(s, p);
        if (p >= s.size()) throw std::runtime_error("Unterminated SVG tag");
        if (s[p] == '>') {
            ++p;
            return t;
        }
        if (s[p] == '/' && p + 1 < s.size() && s[p + 1] == '>') {
            p += 2;
            t.empty = true;
            return t;
        }
        if (t.closing) throw std::runtime_error("Attributes on closing tag");
        attribute(s, p, t);
    }
}
struct Transform { double scale = 1, x = 0, y = 0; };
// (one transform function and its arguments composed onto t)
inline void applyTransform(Transform& t, const std::string& kind, const std::vector<double>& a)
{
    if (kind == "translate" && (a.size() == 1 || a.size() == 2)) {
        t.x += t.scale * a[0];
        t.y += t.scale * (a.size() == 2 ? a[1] : 0);
    } else if (kind == "scale" && (a.size() == 1 || a.size() == 2) && a[0] > 0 && (a.size() == 1 || a[0] == a[1])) t.scale *= a[0];
    else throw std::runtime_error("Only translate and positive uniform scale transforms are supported");
}
inline Transform transform(Transform t, const std::string& source)
{
    size_t p = 0;
    while (true) {
        space(source, p);
        if (p == source.size()) return t;
        const std::string kind = word(source, p);
        space(source, p);
        if (p >= source.size() || source[p++] != '(') throw std::runtime_error("Invalid SVG transform");
        const size_t start = p, end = source.find(')', p);
        if (end == std::string::npos) throw std::runtime_error("Unterminated SVG transform");
        const auto a = numbers(source.substr(start, end - start));
        p = end + 1;
        applyTransform(t, kind, a);
    }
}
struct Paint {
    std::string fill = "#000000", stroke = "none", colour = "#000000", join = "miter", cap = "butt";
    double width = 1, fillAlpha = 1, strokeAlpha = 1;
    bool currentInk = true;
};
inline double alpha(const std::string& v)
{
    const double n = scalar(v);
    if (n < 0 || n > 1) throw std::runtime_error("SVG opacity must be in 0..1");
    return n;
}
inline std::string colour(std::string s, const Paint& p)
{
    if (s == "currentColor") s = p.colour;
    if (s.find("url(") != std::string::npos || s == "inherit" || s == "context-fill" || s == "context-stroke") throw std::runtime_error("Referenced or contextual SVG paint is unsupported");
    if (s.empty()) throw std::runtime_error("Empty SVG paint");
    return s;
}
inline json effects(const Paint& p, double scale, bool strokedClosed = true)
{
    json out = json::array();
    if (p.fill != "none") {
        out.push_back({ { "type", "fill" }, { "color", colour(p.fill, p) }, { "opacity", p.fillAlpha } });
        if (p.fill == "currentColor" && p.currentInk) out.back()["colorExpr"] = "s.ink";
    }
    if (p.stroke != "none" && p.width > 0) {
        if (!strokedClosed) throw std::runtime_error("Open SVG strokes require outline conversion");
        if (p.join != "round") throw std::runtime_error("SVG strokes must use round joins to match Ooidget stroke semantics");
        out.push_back({ { "type", "stroke" }, { "color", colour(p.stroke, p) }, { "opacity", p.strokeAlpha }, { "width", p.width * scale }, { "position", "center" } });
        if (p.stroke == "currentColor" && p.currentInk) out.back()["colorExpr"] = "s.ink";
    }
    return out;
}
inline void styles(Attrs& a)
{
    const auto it = a.find("style");
    if (it == a.end()) return;
    const std::string s = it->second;
    a.erase(it);
    size_t p = 0;
    while (p < s.size()) {
        const size_t end = s.find(';', p);
        const std::string field = trim(s.substr(p, end == std::string::npos ? end : end - p));
        if (!field.empty()) {
            const size_t colon = field.find(':');
            if (colon == std::string::npos) throw std::runtime_error("Invalid SVG style");
            a[trim(field.substr(0, colon))] = trim(field.substr(colon + 1));
        }
        if (end == std::string::npos) break;
        p = end + 1;
    }
}
inline double get(const Attrs& a, const char* key, double fallback = 0)
{
    const auto it = a.find(key);
    return it == a.end() ? fallback : scalar(it->second);
}
inline std::string get(const Attrs& a, const char* key, const std::string& fallback)
{
    const auto it = a.find(key);
    return it == a.end() ? fallback : it->second;
}
// (the number of arguments an SVG path command takes, 0 for an unsupported one)
inline int pathArity(char upper)
{ return upper == 'H' || upper == 'V' ? 1 : upper == 'M' || upper == 'L' || upper == 'T' ? 2 : upper == 'S' || upper == 'Q' ? 4 : upper == 'C' ? 6 : upper == 'A' ? 7 : 0; }
// (rewrites SVG path data as absolute M/L/Q/C/Z through a transform; arcs become cubics)
struct PathNormalizer {
    const std::string& source;
    Transform t;
    bool& closed;   // (cleared by any contour left open)
    size_t p = 0;
    char cmd = 0, previous = 0;   // (the command repeating implicitly, and the last one written)
    double x = 0, y = 0, startX = 0, startY = 0, controlX = 0, controlY = 0;   // (the pen, its contour's start, the last control point)
    bool any = false, open = false;
    std::string out;
    std::string point(double px, double py) const { return number(t.x + px * t.scale) + " " + number(t.y + py * t.scale); }
    // (a smooth command's first control: the previous one reflected through the pen, else the pen itself)
    std::string reflection(bool smooth) const { return point(smooth ? 2 * x - controlX : x, smooth ? 2 * y - controlY : y); }
    void close()
    {
        out += "Z ";
        x = startX;
        y = startY;
        open = false;
        cmd = 0;
        previous = 'Z';
    }
    // (a move starts a contour, ending an open one, and turns its further pairs into lines)
    void move(const std::vector<double>& a, bool rel)
    {
        if (open) closed = false;
        x = a[0] + (rel ? x : 0);
        y = a[1] + (rel ? y : 0);
        startX = x;
        startY = y;
        out += "M" + point(x, y) + " ";
        cmd = rel ? 'l' : 'L';
        open = true;
        any = true;
    }
    void axisLine(char upper, const std::vector<double>& a, bool rel)
    {
        if (upper == 'H') x = a[0] + (rel ? x : 0);
        else y = a[0] + (rel ? y : 0);
        out += "L" + point(x, y) + " ";
    }
    // (the elliptical arc from the pen to (endX, endY) as one cubic per quarter turn at most)
    void arcCubics(const std::vector<double>& a, double endX, double endY)
    {
        const double phi = a[2] * pi / 180, cp = std::cos(phi), sp = std::sin(phi), dx = (x - endX) / 2, dy = (y - endY) / 2, xp = cp * dx + sp * dy, yp = -sp * dx + cp * dy;
        double rx = a[0], ry = a[1], lambda = xp * xp / (rx * rx) + yp * yp / (ry * ry);
        if (lambda > 1) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const double denominator = rx * rx * yp * yp + ry * ry * xp * xp, numerator = std::max(0.0, rx * rx * ry * ry - denominator),
                     factor = (a[3] == a[4] ? -1 : 1) * std::sqrt(numerator / denominator), cxp = factor * rx * yp / ry, cyp = -factor * ry * xp / rx, cx = cp * cxp - sp * cyp + (x + endX) / 2,
                     cy = sp * cxp + cp * cyp + (y + endY) / 2;
        const double theta = std::atan2((yp - cyp) / ry, (xp - cxp) / rx);
        double delta = std::atan2((-yp - cyp) / ry, (-xp - cxp) / rx) - theta;
        if (!a[4] && delta > 0) delta -= 2 * pi;
        if (a[4] && delta < 0) delta += 2 * pi;
        const int pieces = std::max(1, (int)std::ceil(std::abs(delta) / (pi / 2)));
        const auto xy = [&](double angle) {
            return std::pair<double, double>{ cx + cp * rx * std::cos(angle) - sp * ry * std::sin(angle), cy + sp * rx * std::cos(angle) + cp * ry * std::sin(angle) };
        };
        const auto tangent = [&](double angle) { return std::pair<double, double>{ -cp * rx * std::sin(angle) - sp * ry * std::cos(angle), -sp * rx * std::sin(angle) + cp * ry * std::cos(angle) }; };
        for (int i = 0; i < pieces; ++i) {
            const double lo = theta + delta * i / pieces, hi = theta + delta * (i + 1) / pieces, k = 4.0 / 3 * std::tan((hi - lo) / 4);
            const auto p0 = xy(lo), p1 = xy(hi), d0 = tangent(lo), d1 = tangent(hi);
            out += "C" + point(p0.first + k * d0.first, p0.second + k * d0.second) + " " + point(p1.first - k * d1.first, p1.second - k * d1.second) + " " + point(p1.first, p1.second) + " ";
        }
    }
    // (a zero radius draws a line, a zero-length arc nothing)
    void arc(const std::vector<double>& a, bool rel)
    {
        if (a[0] < 0 || a[1] < 0 || (a[3] != 0 && a[3] != 1) || (a[4] != 0 && a[4] != 1)) throw std::runtime_error("Invalid SVG arc");
        const double endX = a[5] + (rel ? x : 0), endY = a[6] + (rel ? y : 0);
        if (a[0] == 0 || a[1] == 0) out += "L" + point(endX, endY) + " ";
        else if (x != endX || y != endY) arcCubics(a, endX, endY);
        x = endX;
        y = endY;
    }
    // (the control point a following smooth command reflects; the pen has not moved yet)
    void rememberControl(char upper, const std::vector<double>& a, bool rel, int count, bool smoothQuadratic)
    {
        if (upper == 'C' || upper == 'S' || upper == 'Q') {
            controlX = a[count - 4] + (rel ? x : 0);
            controlY = a[count - 3] + (rel ? y : 0);
        } else if (upper == 'T') {
            controlX = smoothQuadratic ? 2 * x - controlX : x;
            controlY = smoothQuadratic ? 2 * y - controlY : y;
        }
    }
    // (L, T, S, Q and C; a smooth S or T writes its implicit first control explicitly)
    void curve(char upper, const std::vector<double>& a, bool rel, int count)
    {
        const bool smoothCubic = previous == 'C' || previous == 'S', smoothQuadratic = previous == 'Q' || previous == 'T';
        if (upper == 'S') out += "C" + reflection(smoothCubic) + " ";
        else if (upper == 'T') out += "Q" + reflection(smoothQuadratic) + " ";
        else out += upper;
        for (int i = 0; i < count; i += 2) out += point(a[i] + (rel ? x : 0), a[i + 1] + (rel ? y : 0)) + " ";
        rememberControl(upper, a, rel, count, smoothQuadratic);
        x = a[count - 2] + (rel ? x : 0);
        y = a[count - 1] + (rel ? y : 0);
    }
    // One command's segment at p, its letter already read into cmd.
    void segment()
    {
        const bool rel = std::islower((unsigned char)cmd);
        const char upper = (char)std::toupper((unsigned char)cmd);
        if (upper == 'Z') {
            close();
            return;
        }
        const int count = pathArity(upper);
        if (!count) throw std::runtime_error("Unsupported SVG path command");
        if (!any && upper != 'M') throw std::runtime_error("SVG path must begin with move");
        const auto a = readNumbers(source, p, count);
        if (upper == 'M') move(a, rel);
        else if (upper == 'H' || upper == 'V') axisLine(upper, a, rel);
        else if (upper == 'A') arc(a, rel);
        else curve(upper, a, rel, count);
        previous = upper;
    }
};
inline std::string path(const std::string& source, Transform t, bool& closed)
{
    PathNormalizer n{ source, t, closed };
    closed = true;
    while (true) {
        space(source, n.p);
        if (n.p == source.size()) break;
        if (std::isalpha((unsigned char)source[n.p])) n.cmd = source[n.p++];
        else if (!n.cmd) throw std::runtime_error("SVG path needs a command");
        n.segment();
    }
    if (!n.any) throw std::runtime_error("Empty SVG path");
    if (n.open) closed = false;
    return trim(n.out);
}
struct Point { double x = 0, y = 0; };
// (the number of arguments of a normalized path command other than Z, 0 for anything else)
inline int normalizedArity(char cmd) { return cmd == 'M' || cmd == 'L' ? 2 : cmd == 'C' ? 6 : cmd == 'Q' ? 4 : 0; }
// (the point at t of the cubic (C) or quadratic (Q) from `from` with arguments a)
inline Point curvePoint(char cmd, Point from, const std::vector<double>& a, double t)
{
    const double u = 1 - t;
    if (cmd == 'C') return { u * u * u * from.x + 3 * u * u * t * a[0] + 3 * u * t * t * a[2] + t * t * t * a[4], u * u * u * from.y + 3 * u * u * t * a[1] + 3 * u * t * t * a[3] + t * t * t * a[5] };
    return { u * u * from.x + 2 * u * t * a[0] + t * t * a[2], u * u * from.y + 2 * u * t * a[1] + t * t * a[3] };
}
// (open normalized contours as polylines, each curve sampled at 32 points)
inline std::vector<std::vector<Point>> strokePolylines(const std::string& normalized)
{
    std::vector<std::vector<Point>> paths;
    Point current;
    size_t p = 0;
    char cmd = 0;
    while (true) {
        space(normalized, p);
        if (p == normalized.size()) break;
        if (std::isalpha((unsigned char)normalized[p])) cmd = normalized[p++];
        const int n = normalizedArity(cmd);
        if (!n) throw std::runtime_error("Mixed closed and open stroke subpaths are unsupported");
        const auto a = readNumbers(normalized, p, n);
        if (cmd == 'M') {
            paths.push_back({ { a[0], a[1] } });
            current = { a[0], a[1] };
        } else if (cmd == 'L') {
            paths.back().push_back({ a[0], a[1] });
            current = { a[0], a[1] };
        } else {
            const Point from = current;
            for (int k = 1; k <= 32; ++k) paths.back().push_back(curvePoint(cmd, from, a, k / 32.0));
            current = { a[n - 2], a[n - 1] };
        }
    }
    return paths;
}
// (the unit direction of each polyline edge)
inline std::vector<Point> unitTangents(const std::vector<Point>& pts)
{
    std::vector<Point> tangents;
    for (size_t i = 1; i < pts.size(); ++i) {
        const double len = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
        tangents.push_back({ (pts[i].x - pts[i - 1].x) / len, (pts[i].y - pts[i - 1].y) / len });
    }
    return tangents;
}
// (the outer side of a turn: an arc of the stroke's radius between the two edge normals)
inline void roundJoin(std::vector<Point>& q, Point at, Point n0, Point n1, double cross, double half)
{
    double a = std::atan2(n0.y, n0.x), delta = std::atan2(n1.y, n1.x) - a;
    if (cross < 0 && delta > 0) delta -= 2 * pi;
    if (cross > 0 && delta < 0) delta += 2 * pi;
    const int steps = std::max(1, (int)std::ceil(std::abs(delta) * 8));
    for (int k = 0; k <= steps; ++k) {
        const double angle = a + delta * k / steps;
        q.push_back({ at.x + half * std::cos(angle), at.y + half * std::sin(angle) });
    }
}
// (the inner side of a turn: where the two offset edges meet)
inline void innerJoin(std::vector<Point>& q, Point at, Point n0, Point n1, double half)
{
    const double dot = 1 + n0.x * n1.x + n0.y * n1.y;
    if (dot < 1e-8) throw std::runtime_error("Reversing SVG stroke segment is unsupported");
    q.push_back({ at.x + half * (n0.x + n1.x) / dot, at.y + half * (n0.y + n1.y) / dot });
}
// (the polyline offset by half the width to its left (sign 1) or right (sign -1), with round outer joins)
inline std::vector<Point> strokeSide(const std::vector<Point>& pts, const std::vector<Point>& tangents, double half, double sign)
{
    std::vector<Point> q;
    for (size_t i = 0; i < pts.size(); ++i) {
        const Point t0 = tangents[i ? i - 1 : 0], t1 = tangents[std::min(i, tangents.size() - 1)], n0 = { -t0.y * sign, t0.x * sign }, n1 = { -t1.y * sign, t1.x * sign };
        const double cross = t0.x * t1.y - t0.y * t1.x;
        if (i == 0 || i + 1 == pts.size() || std::abs(cross) < 1e-8) {
            q.push_back({ pts[i].x + half * n1.x, pts[i].y + half * n1.y });
            continue;
        }
        if (cross * sign < 0) roundJoin(q, pts[i], n0, n1, cross, half);
        else innerJoin(q, pts[i], n0, n1, half);
    }
    return q;
}
// (a half turn of the stroke's radius about center, clockwise from the angle start)
inline void roundCap(std::vector<Point>& contour, Point center, double start, double half)
{
    for (int k = 1; k <= 24; ++k) {
        const double angle = start - pi * k / 24;
        contour.push_back({ center.x + half * std::cos(angle), center.y + half * std::sin(angle) });
    }
}
// One polyline's stroke as a closed outline: its left side, the end cap, its right side reversed and the start cap.
inline std::string strokeContour(std::vector<Point> pts, double half, const std::string& cap)
{
    pts.erase(std::unique(pts.begin(), pts.end(), [](Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y) < 1e-9; }), pts.end());
    if (pts.size() < 2) throw std::runtime_error("SVG stroke has no length");
    const auto tangents = unitTangents(pts);
    if (cap == "square") {
        pts.front().x -= half * tangents.front().x;
        pts.front().y -= half * tangents.front().y;
        pts.back().x += half * tangents.back().x;
        pts.back().y += half * tangents.back().y;
    }
    auto left = strokeSide(pts, tangents, half, 1), right = strokeSide(pts, tangents, half, -1);
    std::vector<Point> contour = left;
    if (cap == "round") roundCap(contour, pts.back(), std::atan2(tangents.back().x, -tangents.back().y), half);
    for (auto i = right.rbegin(); i != right.rend(); ++i) contour.push_back(*i);
    if (cap == "round") roundCap(contour, pts.front(), std::atan2(-tangents.front().x, tangents.front().y), half);
    std::string out;
    for (size_t i = 0; i < contour.size(); ++i) out += std::string(i ? "L" : "M") + number(contour[i].x) + " " + number(contour[i].y) + " ";
    return out + "Z ";
}
inline std::string strokeOutline(const std::string& normalized, double width, const std::string& cap, const std::string& join)
{
    if (width <= 0) return "";
    if (join != "round" || (cap != "round" && cap != "butt" && cap != "square")) throw std::runtime_error("Open SVG stroke outline conversion supports round joins and butt/round/square caps");
    const auto paths = strokePolylines(normalized);
    const double half = width / 2;
    std::string out;
    for (const auto& pts : paths) out += strokeContour(pts, half, cap);
    return trim(out);
}
// (the box enclosing the points added)
struct Bounds {
    double loX = 1e100, loY = 1e100, hiX = -1e100, hiY = -1e100;
    void add(Point q)
    {
        loX = std::min(loX, q.x);
        loY = std::min(loY, q.y);
        hiX = std::max(hiX, q.x);
        hiY = std::max(hiY, q.y);
    }
};
inline std::vector<double> pathBounds(const std::string& d)
{
    size_t p = 0;
    char cmd = 0;
    Point current, start;
    Bounds bounds;
    while (true) {
        space(d, p);
        if (p == d.size()) break;
        if (std::isalpha((unsigned char)d[p])) cmd = d[p++];
        if (cmd == 'Z') {
            current = start;
            cmd = 0;
            continue;
        }
        const int n = normalizedArity(cmd);
        if (!n) throw std::runtime_error("Unsupported normalized path");
        const auto a = readNumbers(d, p, n);
        if (cmd == 'M' || cmd == 'L') {
            current = { a[0], a[1] };
            if (cmd == 'M') start = current;
            bounds.add(current);
        } else {
            const Point from = current;
            for (int k = 1; k <= 32; ++k) bounds.add(curvePoint(cmd, from, a, k / 32.0));
            current = { a[n - 2], a[n - 1] };
        }
    }
    if (bounds.loX > bounds.hiX) throw std::runtime_error("Empty path bounds");
    return { bounds.loX, bounds.loY, bounds.hiX - bounds.loX, bounds.hiY - bounds.loY };
}
struct Linear {
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    json stops = json::array();
};
// (every attribute in allowed; the message names the first one that is not)
inline void requireAllowed(const Attrs& attrs, const std::set<std::string>& allowed, const char* message)
{
    for (const auto& a : attrs)
        if (!allowed.count(a.first)) throw std::runtime_error(message + a.first);
}
// (the <defs> contents being read: the linear gradient open, if any, and the gradients completed)
struct DefsReader {
    std::map<std::string, Linear>& gradients;
    std::string id;
    Linear linear;
    bool inGradient = false;
    // (a closing tag completes the open gradient; true when it ends the definitions)
    bool close(const Tag& e)
    {
        if (e.name == "defs" && !inGradient) return true;
        if (e.name == "linearGradient" && inGradient) {
            if (linear.stops.size() < 2) throw std::runtime_error("Linear gradient needs two stops");
            if (!gradients.emplace(id, linear).second) throw std::runtime_error("Duplicate SVG gradient id");
            inGradient = false;
            return false;
        }
        throw std::runtime_error("Unbalanced SVG definitions");
    }
    void gradient(const Tag& e)
    {
        static const std::set<std::string> allowed{ "id", "gradientUnits", "x1", "y1", "x2", "y2", "spreadMethod" };
        requireAllowed(e.attrs, allowed, "Unsupported linearGradient attribute: ");
        id = get(e.attrs, "id", std::string());
        if (id.empty() || get(e.attrs, "gradientUnits", std::string()) != "userSpaceOnUse" || get(e.attrs, "spreadMethod", std::string("pad")) != "pad" || e.empty)
            throw std::runtime_error("Only explicit userSpaceOnUse pad linear gradients are supported");
        linear = { get(e.attrs, "x1"), get(e.attrs, "y1"), get(e.attrs, "x2"), get(e.attrs, "y2"), json::array() };
        inGradient = true;
    }
    // (a stop of the open gradient, at a unitless or percentage offset no earlier than the previous stop)
    void stop(const Tag& e)
    {
        static const std::set<std::string> allowed{ "offset", "stop-color", "stop-opacity" };
        requireAllowed(e.attrs, allowed, "Unsupported gradient stop attribute: ");
        std::string offset = get(e.attrs, "offset", std::string("0"));
        double at;
        if (!offset.empty() && offset.back() == '%') at = scalar(offset.substr(0, offset.size() - 1)) / 100;
        else at = scalar(offset);
        if (at < 0 || at > 1 || (!linear.stops.empty() && at < linear.stops.back()[0].get<double>())) throw std::runtime_error("SVG gradient offsets must be ordered in 0..1");
        Paint paint;
        const std::string ink = colour(get(e.attrs, "stop-color", std::string("#000000")), paint);
        linear.stops.push_back({ at, ink, alpha(get(e.attrs, "stop-opacity", std::string("1"))) });
        if (linear.stops.size() > 4096) throw std::runtime_error("Too many SVG gradient stops");
    }
};
inline void readDefs(const std::string& source, size_t& pos, std::map<std::string, Linear>& gradients)
{
    DefsReader defs{ gradients };
    while (pos < source.size()) {
        skipXmlSpace(source, pos);
        if (skipComment(source, pos)) continue;
        if (pos >= source.size() || source[pos] != '<') throw std::runtime_error("Invalid SVG definitions");
        Tag e = tag(source, pos);
        styles(e.attrs);
        if (e.closing) {
            if (defs.close(e)) return;
            continue;
        }
        if (e.name == "linearGradient" && !defs.inGradient) defs.gradient(e);
        else if (e.name == "stop" && defs.inGradient && e.empty) defs.stop(e);
        else throw std::runtime_error("Unsupported SVG definition: " + e.name);
    }
    throw std::runtime_error("Unterminated SVG definitions");
}
inline json linearForBox(const Linear& g, const std::vector<double>& b, Transform t)
{
    const double x1 = t.x + t.scale * g.x1, y1 = t.y + t.scale * g.y1, x2 = t.x + t.scale * g.x2, y2 = t.y + t.scale * g.y2, dx = x2 - x1, dy = y2 - y1, len = std::hypot(dx, dy);
    if (len < 1e-9) throw std::runtime_error("Degenerate SVG linear gradient");
    const double ux = dx / len, uy = dy / len, want = std::abs(b[2] * ux) + std::abs(b[3] * uy), cx = b[0] + b[2] / 2, cy = b[1] + b[3] / 2;
    if (std::abs(len - want) > 1e-4 || std::abs((x1 + x2) / 2 - cx) > 1e-4 || std::abs((y1 + y2) / 2 - cy) > 1e-4)
        throw std::runtime_error("SVG gradient endpoints do not match an Ooidget box gradient");
    return { { "angle", std::atan2(ux, -uy) * 180 / pi }, { "stops", g.stops } };
}
inline json failure(const std::string& why) { return { { "error", why }, { "issues", json::array({ why }) } }; }
// (a nested <svg> viewport: its viewBox fitted, centred, into its width and height)
inline void fitViewBox(const Attrs& attrs, Transform& t)
{
    const auto vb = numbers(attrs.at("viewBox"));
    if (vb.size() != 4 || vb[2] <= 0 || vb[3] <= 0) throw std::runtime_error("Invalid SVG viewBox");
    const double W = get(attrs, "width", vb[2]), H = get(attrs, "height", vb[3]), k = std::min(W / vb[2], H / vb[3]);
    t.x += t.scale * ((W - vb[2] * k) / 2 - vb[0] * k);
    t.y += t.scale * ((H - vb[3] * k) / 2 - vb[1] * k);
    t.scale *= k;
}
// (a closing tag ends the innermost open element, recording where its closing tag starts and ends)
inline void closeElement(json& nodes, std::vector<size_t>& stack, const std::string& name, size_t begin, size_t end)
{
    if (stack.empty() || nodes[stack.back()]["kind"] != name) throw std::runtime_error("Unbalanced SVG elements");
    auto& n = nodes[stack.back()];
    n["close"] = begin;
    n["end"] = end;
    stack.pop_back();
}

// SVG import (importSvg): one Ooidget layer per drawing element, groups flattened into their transforms and paint.
// (an open element: its name and the transform and paint its children inherit)
struct ImportScope {
    std::string name;
    Transform t;
    Paint p;
};
// (the attributes an element may carry besides the common paint ones)
inline std::set<std::string> geometryAttributes(const std::string& name, bool root)
{
    return root                                    ? std::set<std::string>{ "xmlns", "version", "width", "height", "viewBox", "preserveAspectRatio" } :
           name == "rect"                          ? std::set<std::string>{ "x", "y", "width", "height", "rx", "ry" } :
           name == "circle"                        ? std::set<std::string>{ "cx", "cy", "r" } :
           name == "ellipse"                       ? std::set<std::string>{ "cx", "cy", "rx", "ry" } :
           name == "path"                          ? std::set<std::string>{ "d" } :
           name == "polygon" || name == "polyline" ? std::set<std::string>{ "points" } :
           name == "line"                          ? std::set<std::string>{ "x1", "y1", "x2", "y2" } :
                                                     std::set<std::string>{};
}
// (rejects an unsupported element, attribute, aspect ratio or fill rule)
inline void requireImportable(const Tag& e, bool root, bool group)
{
    static const std::set<std::string> common{ "id",      "fill",         "stroke",         "color",     "stroke-width", "stroke-linejoin", "stroke-linecap",
                                               "opacity", "fill-opacity", "stroke-opacity", "fill-rule", "transform" };
    const std::set<std::string> geometry = geometryAttributes(e.name, root);
    if (!group && geometry.empty()) throw std::runtime_error("Unsupported SVG element: " + e.name);
    for (const auto& a : e.attrs)
        if (!common.count(a.first) && !geometry.count(a.first)) throw std::runtime_error("Unsupported SVG attribute: " + a.first);
    if (get(e.attrs, "preserveAspectRatio", std::string("xMidYMid meet")) != "xMidYMid meet") throw std::runtime_error("Only default SVG preserveAspectRatio is supported");
    if (get(e.attrs, "fill-rule", std::string("nonzero")) != "nonzero") throw std::runtime_error("Only nonzero SVG fill-rule is supported");
}
// (an element's own presentation attributes over its inherited paint)
inline void inheritPaint(const Attrs& a, Paint& paint)
{
    paint.fill = get(a, "fill", paint.fill);
    paint.stroke = get(a, "stroke", paint.stroke);
    paint.colour = get(a, "color", paint.colour);
    if (a.count("color")) paint.currentInk = false;
    paint.join = get(a, "stroke-linejoin", paint.join);
    paint.cap = get(a, "stroke-linecap", paint.cap);
    paint.width = get(a, "stroke-width", paint.width);
    if (paint.width < 0) throw std::runtime_error("Negative SVG stroke width");
    if (a.count("fill-opacity")) paint.fillAlpha = alpha(a.at("fill-opacity"));
    if (a.count("stroke-opacity")) paint.strokeAlpha = alpha(a.at("stroke-opacity"));
}
// (a stroke expanded to its outline is filled with the stroke's paint)
inline void strokeToFill(Paint& paint)
{
    paint.fill = paint.stroke;
    paint.fillAlpha = paint.strokeAlpha;
    paint.stroke = "none";
}
// (polygon and polyline points as path data; a polygon closes)
inline std::string pointsPath(const Tag& e)
{
    std::string d;
    const auto pts = numbers(get(e.attrs, "points", std::string()));
    if (pts.size() < 4 || pts.size() % 2) throw std::runtime_error("Invalid SVG point list");
    for (size_t i = 0; i < pts.size(); i += 2) d += std::string(i ? "L" : "M") + number(pts[i]) + " " + number(pts[i + 1]);
    if (e.name == "polygon") d += "Z";
    return d;
}
// (where each contour of normalized path data starts)
inline std::vector<size_t> contourStarts(const std::string& d)
{
    std::vector<size_t> starts;
    for (size_t i = 0; i < d.size(); ++i)
        if (d[i] == 'M') starts.push_back(i);
    return starts;
}
inline std::string contourAt(const std::string& d, const std::vector<size_t>& starts, size_t i) { return d.substr(starts[i], (i + 1 < starts.size() ? starts[i + 1] : d.size()) - starts[i]); }
// (a path layer moved into its own bounds, which become its box)
inline void fitPathBox(json& layer)
{
    const auto box = pathBounds(layer["d"].get<std::string>());
    bool ignored;
    layer["d"] = path(layer["d"].get<std::string>(), { 1, -box[0], -box[1] }, ignored);
    layer["box"] = box;
}
// One drawing element being converted: its layer, inherited paint and transform, and how its stroke was converted.
struct ShapeImport {
    Transform t;
    Paint paint;
    double opacity;
    json l;
    std::string gradientId;   // (the linear gradient filling it, if any)
    bool outlined = false;   // (an open stroke expanded into a filled outline)
    json splitStrokes = json::array();   // (a stroke mixing closed and open contours, one layer per contour)
    // (a gradient fill reference is resolved later, against the shape's box)
    void takeGradientFill(const std::map<std::string, Linear>& gradients)
    {
        if (paint.fill.compare(0, 5, "url(#") == 0 && paint.fill.back() == ')') {
            gradientId = paint.fill.substr(5, paint.fill.size() - 6);
            if (!gradients.count(gradientId)) throw std::runtime_error("Missing SVG gradient definition");
            paint.fill = "none";
        }
    }
    void fromRect(const Attrs& a)
    {
        const double x = get(a, "x"), y = get(a, "y"), w = get(a, "width"), h = get(a, "height"), rx = get(a, "rx", get(a, "ry")), ry = get(a, "ry", rx);
        if (w < 0 || h < 0 || rx < 0 || ry < 0 || rx != ry) throw std::runtime_error("Invalid or elliptical rounded SVG rectangle");
        l["shape"] = "rect";
        l["box"] = { t.x + x * t.scale, t.y + y * t.scale, w * t.scale, h * t.scale };
        if (rx > 0) l["radius"] = rx * t.scale;
        l["effects"] = effects(paint, t.scale);
    }
    void fromEllipse(const Tag& e)
    {
        const double rx = e.name == "circle" ? get(e.attrs, "r") : get(e.attrs, "rx"), ry = e.name == "circle" ? rx : get(e.attrs, "ry");
        if (rx < 0 || ry < 0) throw std::runtime_error("Negative SVG radius");
        l["shape"] = "ellipse";
        l["box"] = { t.x + (get(e.attrs, "cx") - rx) * t.scale, t.y + (get(e.attrs, "cy") - ry) * t.scale, 2 * rx * t.scale, 2 * ry * t.scale };
        l["effects"] = effects(paint, t.scale);
    }
    // (path, polygon, polyline or line data; a line has no fill)
    std::string pathData(const Tag& e)
    {
        if (e.name == "path") return get(e.attrs, "d", std::string());
        if (e.name == "polygon" || e.name == "polyline") return pointsPath(e);
        const std::string d = "M" + number(get(e.attrs, "x1")) + " " + number(get(e.attrs, "y1")) + "L" + number(get(e.attrs, "x2")) + " " + number(get(e.attrs, "y2"));
        paint.fill = "none";
        return d;
    }
    // A stroke-only icon may mix a closed outline and an open detail in
    // one SVG path. Keep each closed contour as a centered stroke; only
    // expand its open siblings. Opaque strokes may split without
    // changing overlap compositing, unlike compound filled geometry.
    void splitMixedStroke(const std::string& normalized)
    {
        const auto starts = contourStarts(normalized);
        for (size_t i = 0; i < starts.size(); ++i) {
            const std::string part = trim(contourAt(normalized, starts, i));
            bool partClosed = false;
            json one = l;
            Paint onePaint = paint;
            one["d"] = path(part, {}, partClosed);
            if (!partClosed) {
                one["d"] = strokeOutline(one["d"].get<std::string>(), paint.width * t.scale, paint.cap, paint.join);
                strokeToFill(onePaint);
            }
            fitPathBox(one);
            one["effects"] = effects(onePaint, t.scale, true);
            one["name"] = l["name"].get<std::string>() + "_" + std::to_string(i + 1);
            splitStrokes.push_back(std::move(one));
        }
    }
    // (an open stroke becomes a filled outline; Ooidget strokes are closed)
    void convertOpenStroke(std::ptrdiff_t contours)
    {
        if (paint.fill != "none" || !gradientId.empty()) throw std::runtime_error("Open SVG fill plus stroke requires isolated outline conversion");
        if (contours > 1 && (paint.strokeAlpha != 1 || opacity != 1)) throw std::runtime_error("Translucent compound strokes require isolated contour conversion");
        const std::string normalized = l["d"].get<std::string>();
        if (contours > 1 && normalized.find('Z') != std::string::npos) splitMixedStroke(normalized);
        else {
            l["d"] = strokeOutline(normalized, paint.width * t.scale, paint.cap, paint.join);
            outlined = true;
            strokeToFill(paint);
        }
    }
    void fromPath(const Tag& e, double W, double H)
    {
        const std::string d = pathData(e);
        bool closed = false;
        l["shape"] = "path";
        l["d"] = path(d, t, closed);
        l["box"] = { 0, 0, W, H };
        const auto contours = std::count(l["d"].get_ref<const std::string&>().begin(), l["d"].get_ref<const std::string&>().end(), 'M');
        if (contours > 1 && (paint.fill != "none" || !gradientId.empty())) throw std::runtime_error("Compound SVG fills require winding-aware contour conversion");
        if (!closed && paint.stroke != "none" && paint.width > 0) convertOpenStroke(contours);
        fitPathBox(l);
        l["effects"] = effects(paint, t.scale, true);
    }
    void addGradientFill(const std::map<std::string, Linear>& gradients)
    {
        auto& fx = l["effects"];
        fx.insert(fx.begin(), json{ { "type", "fill" }, { "linear", linearForBox(gradients.at(gradientId), l["box"].get<std::vector<double>>(), t) }, { "opacity", paint.fillAlpha } });
    }
    // (an outline of several contours becomes one layer per contour, each in its own box)
    void emitOutlinedContours(json& layers)
    {
        const std::string d = l["d"].get<std::string>();
        const auto starts = contourStarts(d);
        if (starts.size() > 1) {
            const auto originalBox = l["box"].get<std::vector<double>>();
            for (size_t i = 0; i < starts.size(); ++i) {
                json one = l;
                bool ignored;
                const std::string part = contourAt(d, starts, i);
                const auto box = pathBounds(part);
                one["name"] = l["name"].get<std::string>() + "_" + std::to_string(i + 1);
                one["box"] = { originalBox[0] + box[0], originalBox[1] + box[1], box[2], box[3] };
                one["d"] = path(part, { 1, -box[0], -box[1] }, ignored);
                layers.push_back(std::move(one));
            }
        } else layers.push_back(std::move(l));
    }
    void emit(json& layers)
    {
        if (!splitStrokes.empty()) {
            for (auto& one : splitStrokes) layers.push_back(std::move(one));
        } else if (outlined) emitOutlinedContours(layers);
        else layers.push_back(std::move(l));
    }
};
// The import of one document: the open elements, the gradients defined so far and the layers made.
struct SvgImporter {
    const std::string& source;
    std::vector<ImportScope> stack;
    std::map<std::string, Linear> gradients;
    json layers = json::array();
    double W = 0, H = 0;   // (the root viewport's size)
    size_t pos = 0, tags = 0;
    bool rootSeen = false, rootEnded = false;
    void close(const Tag& e)
    {
        if (stack.empty() || stack.back().name != e.name) throw std::runtime_error("Unbalanced SVG tags");
        stack.pop_back();
        if (stack.empty()) rootEnded = true;
    }
    // (drawing elements only inside the root and its groups)
    void requireDrawingContext() const
    {
        if (rootEnded) throw std::runtime_error("Multiple SVG roots");
        if (!stack.empty() && stack.back().name != "svg" && stack.back().name != "g") throw std::runtime_error("SVG shapes cannot contain drawing elements");
    }
    void openDefs(const Tag& e)
    {
        if (stack.empty() || !e.attrs.empty() || e.empty) throw std::runtime_error("Unsupported SVG defs");
        readDefs(source, pos, gradients);
    }
    // (the root sets the document size and maps its viewBox into it)
    void readRoot(const Tag& e, Transform& t)
    {
        if (e.name != "svg") throw std::runtime_error("SVG root required");
        rootSeen = true;
        const auto vb = e.attrs.find("viewBox");
        if (vb != e.attrs.end()) {
            const auto v = numbers(vb->second);
            if (v.size() != 4 || v[2] <= 0 || v[3] <= 0) throw std::runtime_error("Invalid SVG viewBox");
            W = get(e.attrs, "width", v[2]);
            H = get(e.attrs, "height", v[3]);
            const double scale = std::min(W / v[2], H / v[3]);
            t = { scale, (W - v[2] * scale) / 2 - v[0] * scale, (H - v[3] * scale) / 2 - v[1] * scale };
        } else {
            W = get(e.attrs, "width");
            H = get(e.attrs, "height");
        }
        if (!(W > 0 && H > 0 && W <= 16384 && H <= 16384)) throw std::runtime_error("SVG needs positive bounded dimensions or viewBox");
    }
    // (a group only passes its transform and paint on; an empty root ends the document)
    void openGroup(const Tag& e, const Transform& t, const Paint& paint, double opacity, bool root)
    {
        if (opacity != 1) throw std::runtime_error("Group opacity requires isolated-group conversion");
        if (!e.empty) {
            if (stack.size() >= 64) throw std::runtime_error("SVG nesting exceeds 64 levels");
            stack.push_back({ e.name, t, paint });
        } else if (root) rootEnded = true;
    }
    void shape(const Tag& e, const Transform& t, const Paint& paint, double opacity)
    {
        if (stack.empty()) throw std::runtime_error("SVG shape outside root");
        ShapeImport s{ t, paint, opacity };
        s.takeGradientFill(gradients);
        s.l = { { "name", get(e.attrs, "id", std::string("shape_") + std::to_string(layers.size() + 1)) }, { "opacity", opacity } };
        if (e.name == "rect") s.fromRect(e.attrs);
        else if (e.name == "ellipse" || e.name == "circle") s.fromEllipse(e);
        else s.fromPath(e, W, H);
        if (!s.gradientId.empty()) s.addGradientFill(gradients);
        s.emit(layers);
        if (!e.empty) stack.push_back({ e.name, s.t, s.paint });
    }
    void open(Tag& e)
    {
        requireDrawingContext();
        if (e.name == "defs") {
            openDefs(e);
            return;
        }
        styles(e.attrs);
        Transform t = stack.empty() ? Transform{} : stack.back().t;
        Paint paint = stack.empty() ? Paint{} : stack.back().p;
        const bool root = !rootSeen;
        if (root) readRoot(e, t);
        else if (e.name == "svg") throw std::runtime_error("Nested SVG viewports are unsupported");
        const bool group = e.name == "g" || root;
        requireImportable(e, root, group);
        if (e.attrs.count("transform")) t = transform(t, e.attrs.at("transform"));
        inheritPaint(e.attrs, paint);
        const double opacity = e.attrs.count("opacity") ? alpha(e.attrs.at("opacity")) : 1;
        if (group) openGroup(e, t, paint, opacity, root);
        else shape(e, t, paint, opacity);
    }
    json run()
    {
        while (pos < source.size()) {
            skipXmlSpace(source, pos);
            if (pos == source.size()) break;
            if (skipComment(source, pos) || (!rootSeen && skipDeclaration(source, pos, "<?xml"))) continue;
            if (source[pos] != '<' || source.compare(pos, 2, "<!") == 0) throw std::runtime_error("Unsupported SVG text, entity declaration or doctype");
            Tag e = tag(source, pos);
            if (++tags > 10000) throw std::runtime_error("SVG exceeds 10000 tag limit");
            if (e.closing) close(e);
            else open(e);
        }
        if (!rootSeen || !stack.empty() || !rootEnded) throw std::runtime_error("Incomplete SVG document");
        return { { "widget", { { "size", { W, H } }, { "state", { { "ink", "#000000" } } }, { "layers", layers } } }, { "issues", json::array() }, { "source", source } };
    }
};

// SVG export (exportSvg): each layer a group of one element per fill or stroke effect.
// (the widget's fixed numeric size; only a flat widget exports)
inline std::pair<double, double> exportSize(const json& widget)
{
    if (!widget.is_object() || !widget.contains("size") || !widget["size"].is_array() || widget["size"].size() != 2 || !widget["size"][0].is_number() || !widget["size"][1].is_number())
        throw std::runtime_error("SVG export requires a fixed numeric widget size");
    if (widget.contains("children") && !widget["children"].empty()) throw std::runtime_error("SVG authoring export does not flatten child components");
    const double W = widget["size"][0].get<double>(), H = widget["size"][1].get<double>();
    if (!(W > 0 && H > 0)) throw std::runtime_error("Invalid widget size");
    return { W, H };
}
// (a static stop no earlier than the previous one, at offset `last`)
inline std::string stopElement(const json& stop, double& last, const Paint& p)
{
    if (!stop.is_array() || stop.size() < 2 || stop.size() > 3 || !stop[0].is_number() || !stop[1].is_string() || (stop.size() > 2 && !stop[2].is_number()))
        throw std::runtime_error("Only static linear gradient stops are supported");
    const double at = stop[0].get<double>(), sa = stop.size() > 2 ? stop[2].get<double>() : 1;
    if (at < last || at < 0 || at > 1 || sa < 0 || sa > 1) throw std::runtime_error("Invalid linear gradient stop");
    last = at;
    const std::string col = stop[1].get<std::string>();
    colour(col, p);
    return "<stop offset=\"" + number(at) + "\" stop-color=\"" + escape(col) + "\" stop-opacity=\"" + number(sa) + "\"/>";
}
// The export of one widget of size W x H, written to out.
struct SvgExporter {
    const json& widget;
    double W, H;
    size_t gradientIndex = 0;   // (numbers the gradient definitions)
    std::string out;
    // (a frame resolved against the widget: an edge anchor, else centred; both edges anchored stretch)
    std::vector<double> frameBox(const json& f) const
    {
        for (const auto& v : f.items())
            if (!v.value().is_number()) throw std::runtime_error("SVG export requires fixed numeric frames");
        const double w = f.value("w", W), h = f.value("h", H);
        std::vector<double> b = { f.contains("l") ? f["l"].get<double>() :
                                  f.contains("r") ? W - f["r"].get<double>() - w :
                                                    (W - w) / 2,
                                  f.contains("t") ? f["t"].get<double>() :
                                  f.contains("b") ? H - f["b"].get<double>() - h :
                                                    (H - h) / 2,
                                  w, h };
        if (f.contains("l") && f.contains("r")) b[2] = W - f["l"].get<double>() - f["r"].get<double>();
        if (f.contains("t") && f.contains("b")) b[3] = H - f["t"].get<double>() - f["b"].get<double>();
        return b;
    }
    // (a layer's design box: its fixed box, its frame, or the whole widget)
    std::vector<double> layerBox(const json& l) const
    {
        std::vector<double> b{ 0, 0, W, H };
        if (l.contains("box")) {
            if (!l["box"].is_array() || l["box"].size() != 4) throw std::runtime_error("Invalid shape box");
            for (int i = 0; i < 4; ++i) {
                if (!l["box"][i].is_number()) throw std::runtime_error("SVG export requires fixed shape boxes");
                b[i] = l["box"][i].get<double>();
            }
        } else if (l.contains("frame")) b = frameBox(l["frame"]);
        return b;
    }
    // (the element's opening and geometry attributes, left open for its paint)
    static std::string geometry(const json& l, const std::string& kind, const std::vector<double>& b)
    {
        if (kind == "rect") {
            std::string g = "<rect x=\"" + number(b[0]) + "\" y=\"" + number(b[1]) + "\" width=\"" + number(b[2]) + "\" height=\"" + number(b[3]) + "\"";
            if (l.contains("radius")) {
                if (!l["radius"].is_number()) throw std::runtime_error("Per-corner radii cannot be exported as SVG rect");
                g += " rx=\"" + number(l["radius"].get<double>()) + "\"";
            }
            return g;
        }
        if (kind == "ellipse") return "<ellipse cx=\"" + number(b[0] + b[2] / 2) + "\" cy=\"" + number(b[1] + b[3] / 2) + "\" rx=\"" + number(b[2] / 2) + "\" ry=\"" + number(b[3] / 2) + "\"";
        if (kind == "path") {
            bool closed;
            const std::string d = path(l.value("d", std::string()), { 1, b[0], b[1] }, closed);
            return "<path d=\"" + escape(d) + "\"";
        }
        throw std::runtime_error("Unsupported SVG export shape: " + kind);
    }
    // (an effect's colour; the ink binding is evaluated from the widget's state)
    std::string effectInk(const json& fx) const
    {
        std::string ink = fx.value("color", std::string("#000000"));
        if (fx.contains("colorExpr")) {
            if (fx["colorExpr"] != "s.ink" || !widget.contains("state") || !widget["state"].contains("ink") || !widget["state"]["ink"].is_string())
                throw std::runtime_error("SVG export cannot evaluate color expressions");
            ink = widget["state"]["ink"].get<std::string>();
        }
        return ink;
    }
    // (writes a box gradient as a user-space definition spanning the box; returns its paint reference)
    std::string linearGradient(const json& g, const std::vector<double>& b, const Paint& p)
    {
        if (!g.is_object()) throw std::runtime_error("Invalid linear gradient");
        for (const auto& k : g.items())
            if (k.key() != "angle" && k.key() != "stops") throw std::runtime_error("Unsupported linear gradient parameter: " + k.key());
        const double angle = g.value("angle", 180.0) * pi / 180, dx = std::sin(angle), dy = -std::cos(angle), len = std::abs(b[2] * dx) + std::abs(b[3] * dy), cx = b[0] + b[2] / 2,
                     cy = b[1] + b[3] / 2;
        const auto stops = g.value("stops", json::array());
        if (!stops.is_array() || stops.size() < 2) throw std::runtime_error("Linear gradient needs two stops");
        const std::string id = "oo-gradient-" + std::to_string(++gradientIndex);
        std::string def = "<defs><linearGradient id=\"" + id + "\" gradientUnits=\"userSpaceOnUse\" x1=\"" + number(cx - dx * len / 2) + "\" y1=\"" + number(cy - dy * len / 2) + "\" x2=\"" +
                          number(cx + dx * len / 2) + "\" y2=\"" + number(cy + dy * len / 2) + "\">";
        double last = -1;
        for (const auto& stop : stops) def += stopElement(stop, last, p);
        out += def + "</linearGradient></defs>";
        return "url(#" + id + ")";
    }
    // (one fill or stroke effect as a painted copy of the layer's element)
    void effect(const json& fx, const std::string& element, const std::vector<double>& b)
    {
        const std::string type = fx.value("type", std::string());
        if (type != "fill" && type != "stroke") throw std::runtime_error("Unsupported SVG export effect: " + type);
        static const std::set<std::string> effectKeys{ "type", "color", "colorExpr", "linear", "opacity", "width", "position" };
        for (const auto& k : fx.items())
            if (!effectKeys.count(k.key())) throw std::runtime_error("Unsupported SVG export effect property: " + k.key());
        std::string ink = effectInk(fx);
        Paint p;
        colour(ink, p);
        const double a = fx.value("opacity", 1.0);
        if (a < 0 || a > 1) throw std::runtime_error("Invalid effect opacity");
        std::string attributes = " opacity=\"" + number(a) + "\"";
        if (fx.contains("linear")) ink = linearGradient(fx["linear"], b, p);
        if (type == "fill") attributes += " fill=\"" + escape(ink) + "\"";
        else {
            if (fx.value("position", std::string("inside")) != "center") throw std::runtime_error("SVG authoring export supports centered strokes only");
            attributes += " fill=\"none\" stroke=\"" + escape(ink) + "\" stroke-width=\"" + number(fx.value("width", 1.0)) + "\" stroke-linejoin=\"round\"";
        }
        out += element + attributes + "/>";
    }
    void layer(const json& l)
    {
        static const std::set<std::string> allowed{ "name", "shape", "box", "frame", "d", "radius", "effects", "opacity" };
        for (const auto& k : l.items())
            if (!allowed.count(k.key())) throw std::runtime_error("Unsupported SVG export layer property: " + k.key());
        const std::string kind = l.value("shape", std::string());
        const std::vector<double> b = layerBox(l);
        const std::string element = geometry(l, kind, b);
        const double opacity = l.value("opacity", 1.0);
        if (opacity < 0 || opacity > 1) throw std::runtime_error("Invalid shape opacity");
        out += "<g opacity=\"" + number(opacity) + "\">";
        for (const auto& fx : l.value("effects", json::array())) effect(fx, element, b);
        out += "</g>";
    }
};
}   // namespace svg_detail

// Edit path geometry inside an SVG asset without flattening its paints, winding,
// dashes or definitions. Coordinates are normalized into the containing viewport.
inline nlohmann::json svgPaths(const std::string& source)
{
    using namespace svg_detail;
    json out = json::array();
    std::vector<std::pair<std::string, Transform>> stack;
    size_t p = 0;
    while ((p = source.find('<', p)) != std::string::npos) {
        if (skipComment(source, p)) continue;
        const Tag e = tag(source, p);
        if (e.closing) {
            if (stack.empty() || stack.back().first != e.name) throw std::runtime_error("Unbalanced SVG tags");
            stack.pop_back();
            continue;
        }
        Transform t = stack.empty() ? Transform{} : stack.back().second;
        if (e.attrs.count("transform")) t = transform(t, e.attrs.at("transform"));
        if (e.name == "svg" && e.attrs.count("viewBox")) fitViewBox(e.attrs, t);
        if (e.name == "path" && e.attrs.count("d")) {
            bool closed;
            const auto span = e.spans.at("d");
            out.push_back({ { "d", path(e.attrs.at("d"), t, closed) }, { "scale", t.scale }, { "x", t.x }, { "y", t.y }, { "start", span.first }, { "end", span.second } });
        }
        if (!e.empty) stack.push_back({ e.name, t });
    }
    if (!stack.empty()) throw std::runtime_error("Unclosed SVG tags");
    return out;
}
inline std::string svgPath(const std::string& source, size_t index, const std::string& data)
{
    using namespace svg_detail;
    const auto paths = svgPaths(source);
    if (index >= paths.size()) throw std::invalid_argument("No such SVG path");
    const auto& item = paths[index];
    const double k = item.at("scale");
    bool closed;
    const std::string local = path(data, { 1 / k, -item.at("x").get<double>() / k, -item.at("y").get<double>() / k }, closed);
    std::string out = source;
    const size_t start = item.at("start"), end = item.at("end");
    out.replace(start, end - start, escape(local));
    return out;
}

// Structured SVG authoring retains gradients, clipping and unknown drawing attributes.
// Node indices are document order; offsets are internal, never written into the document.
inline nlohmann::json svgElements(const std::string& source)
{
    using namespace svg_detail;
    json nodes = json::array();
    std::vector<size_t> stack;
    size_t p = 0;
    while ((p = source.find('<', p)) != std::string::npos) {
        if (skipComment(source, p) || skipDeclaration(source, p, "<?")) continue;
        const auto begin = p;
        const auto e = tag(source, p);
        if (e.closing) {
            closeElement(nodes, stack, e.name, begin, p);
            continue;
        }
        if (nodes.empty() && e.name != "svg") throw std::runtime_error("SVG root required");
        if (!nodes.empty() && stack.empty()) throw std::runtime_error("Multiple SVG roots");
        json attrs = json::object();
        for (const auto& a : e.attrs) attrs[a.first] = a.second;
        nodes.push_back({ { "kind", e.name },
                          { "attrs", attrs },
                          { "parent", stack.empty() ? -1 : (int)stack.back() },
                          { "begin", begin },
                          { "openEnd", p },
                          { "close", p },
                          { "end", p },
                          { "empty", e.empty },
                          { "depth", stack.size() } });
        if (!e.empty) stack.push_back(nodes.size() - 1);
    }
    if (nodes.empty() || !stack.empty()) throw std::runtime_error("Incomplete SVG document");
    return nodes;
}
inline std::string svgAttribute(const std::string& source, size_t index, const std::string& key, const nlohmann::json& value)
{
    using namespace svg_detail;
    auto nodes = svgElements(source);
    if (index >= nodes.size()) throw std::invalid_argument("No such SVG element");
    size_t p = 0;
    if (word(key, p) != key || p != key.size()) throw std::invalid_argument("Invalid SVG attribute name");
    auto node = nodes[index];
    if (value.is_null()) node["attrs"].erase(key);
    else node["attrs"][key] = value.is_string() ? value.get<std::string>() : value.dump();
    std::string opening = "<" + node["kind"].get<std::string>();
    for (const auto& a : node["attrs"].items()) opening += " " + a.key() + "=\"" + escape(a.value().get<std::string>()) + "\"";
    opening += node["empty"].get<bool>() ? "/>" : ">";
    std::string out = source;
    const size_t begin = node["begin"], end = node["openEnd"];
    out.replace(begin, end - begin, opening);
    svgElements(out);
    return out;
}
inline std::string svgAddElement(const std::string& source, size_t parent, const std::string& kind, const nlohmann::json& attributes = nlohmann::json::object())
{
    using namespace svg_detail;
    const std::set<std::string> kinds{ "g", "defs", "path", "rect", "circle", "ellipse", "line", "polyline", "polygon", "linearGradient", "radialGradient", "stop", "clipPath", "mask" };
    if (!kinds.contains(kind) || !attributes.is_object()) throw std::invalid_argument("Choose an SVG shape, group, gradient, stop, clipPath or mask");
    const auto nodes = svgElements(source);
    if (parent >= nodes.size()) throw std::invalid_argument("No such SVG parent");
    const auto& node = nodes[parent];
    const auto pk = node["kind"].get<std::string>();
    const bool gradient = pk == "linearGradient" || pk == "radialGradient";
    if ((kind == "stop" && !gradient) || (gradient && kind != "stop")) throw std::invalid_argument("Gradient children must be stops; add stops inside a gradient");
    const std::set<std::string> containers{ "svg", "g", "defs", "linearGradient", "radialGradient", "clipPath", "mask" };
    if (!containers.contains(pk)) throw std::invalid_argument("Choose a group, defs or gradient as the parent");
    std::string child = "<" + kind;
    for (const auto& a : attributes.items()) {
        size_t p = 0;
        if (word(a.key(), p) != a.key() || p != a.key().size()) throw std::invalid_argument("Invalid SVG attribute name");
        child += " " + a.key() + "=\"" + escape(a.value().is_string() ? a.value().get<std::string>() : a.value().dump()) + "\"";
    }
    child += "/>";
    std::string out = source;
    if (node["empty"].get<bool>()) {
        const size_t end = node["openEnd"];
        out.replace(end - 2, 2, ">" + child + "</" + pk + ">");
    } else out.insert(node["close"].get<size_t>(), child);
    svgElements(out);
    return out;
}
inline std::string svgRemoveElement(const std::string& source, size_t index)
{
    const auto nodes = svgElements(source);
    if (index == 0 || index >= nodes.size()) throw std::invalid_argument("Keep the SVG root");
    const size_t begin = nodes[index]["begin"], end = nodes[index]["end"];
    std::string out = source;
    out.erase(begin, end - begin);
    svgElements(out);
    return out;
}

inline nlohmann::json importSvg(const std::string& source)
{
    using namespace svg_detail;
    try {
        if (source.size() > 1024 * 1024) throw std::runtime_error("SVG exceeds 1 MiB authoring import limit");
        SvgImporter importer{ source };
        return importer.run();
    } catch (const std::exception& e) {
        json result = failure(e.what());
        result["source"] = source;
        return result;
    }
}

inline nlohmann::json exportSvg(const nlohmann::json& widget)
{
    using namespace svg_detail;
    try {
        const auto [W, H] = exportSize(widget);
        SvgExporter exporter{ widget, W, H };
        exporter.out = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + number(W) + "\" height=\"" + number(H) + "\" viewBox=\"0 0 " + number(W) + " " + number(H) + "\">";
        for (const auto& l : widget.value("layers", json::array())) exporter.layer(l);
        exporter.out += "</svg>";
        return { { "svg", exporter.out }, { "issues", json::array() } };
    } catch (const std::exception& e) {
        return failure(e.what());
    }
}
}   // namespace ooidget_ui::authoring
