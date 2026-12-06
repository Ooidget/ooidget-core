// Shared vector path authoring operations used by authoring tools; standard M/L/C/Z output.
#pragma once
#include <vector>
#include <string>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <algorithm>
#include <stdexcept>
#include <cmath>
namespace ooidget_ui::authoring {
struct PathSegment {
    char cmd = 'L';
    float p[6] = {};
};
namespace path_detail {
// (a cursor over path data: the command repeating implicitly, the current point and the open contour's start)
struct PathParser {
    const char* q;
    char cmd = 0;   // (0 after Z, until the next command letter)
    float cx = 0, cy = 0, sx = 0, sy = 0;
    void skipSeparators()
    {
        while (*q == ' ' || *q == ',' || *q == '\n' || *q == '\t') ++q;
    }
    float number()
    {
        skipSeparators();
        char* e;
        const float v = std::strtof(q, &e);
        if (e == q || !std::isfinite(v)) throw std::invalid_argument("Malformed editable path coordinate");
        q = e;
        return v;
    }
    // (Z returns to the contour's start and ends the implicit repetition)
    void close(PathSegment& s)
    {
        s.cmd = 'Z';
        cx = sx;
        cy = sy;
        cmd = 0;
    }
    // (M and L; a move starts a contour and turns its further pairs into lines)
    void moveOrLine(PathSegment& s, char C, bool rel, float bx, float by)
    {
        s.p[0] = number();
        s.p[1] = number();
        s.p[0] += bx;
        s.p[1] += by;
        s.cmd = C;
        cx = s.p[0];
        cy = s.p[1];
        if (C == 'M') {
            sx = cx;
            sy = cy;
            cmd = rel ? 'l' : 'L';
        }
    }
    // (H and V become lines keeping the other coordinate)
    void axisLine(PathSegment& s, char C, float bx, float by)
    {
        const float v = number();
        s.cmd = 'L';
        s.p[0] = C == 'H' ? v + bx : cx;
        s.p[1] = C == 'V' ? v + by : cy;
        cx = s.p[0];
        cy = s.p[1];
    }
    void cubic(PathSegment& s, float bx, float by)
    {
        for (int i = 0; i < 6; ++i) s.p[i] = number();
        for (int i = 0; i < 6; i += 2) {
            s.p[i] += bx;
            s.p[i + 1] += by;
        }
        s.cmd = 'C';
        cx = s.p[4];
        cy = s.p[5];
    }
    // (Q is raised to the equivalent cubic)
    void quadratic(PathSegment& s, float bx, float by)
    {
        float a = number(), b = number(), e = number(), f = number();
        a += bx;
        b += by;
        e += bx;
        f += by;
        s.cmd = 'C';
        s.p[0] = cx + (a - cx) * 2 / 3;
        s.p[1] = cy + (b - cy) * 2 / 3;
        s.p[2] = e + (a - e) * 2 / 3;
        s.p[3] = f + (b - f) * 2 / 3;
        s.p[4] = e;
        s.p[5] = f;
        cx = e;
        cy = f;
    }
    // One segment of the current command, relative coordinates made absolute.
    PathSegment segment()
    {
        const bool rel = std::islower((unsigned char)cmd);
        const char C = (char)std::toupper((unsigned char)cmd);
        PathSegment s;
        const float bx = rel ? cx : 0, by = rel ? cy : 0;
        if (C == 'Z') close(s);
        else if (C == 'M' || C == 'L') moveOrLine(s, C, rel, bx, by);
        else if (C == 'H' || C == 'V') axisLine(s, C, bx, by);
        else if (C == 'C') cubic(s, bx, by);
        else if (C == 'Q') quadratic(s, bx, by);
        else throw std::invalid_argument("Unsupported editable path command");
        return s;
    }
};
}   // namespace path_detail
inline std::vector<PathSegment> parsePath(const std::string& d)
{
    std::vector<PathSegment> out;
    path_detail::PathParser in{ d.c_str() };
    for (;;) {
        in.skipSeparators();
        if (!*in.q) break;
        if (std::isalpha((unsigned char)*in.q)) in.cmd = *in.q++;
        if (!in.cmd) break;
        out.push_back(in.segment());
    }
    return out;
}
// (written: at the design's numbers, or moved and scaled to the screen)
inline std::string writePath(const std::vector<PathSegment>& segs, float ox = 0, float oy = 0, float k = 1)
{
    std::string d;
    char b[32];
    const auto put = [&](float x, float y, bool more) {
        std::snprintf(b, sizeof b, "%g %g%s", ox + x * k, oy + y * k, more ? " " : "");
        d += b;
    };
    for (const PathSegment& s : segs) {
        if (!d.empty()) d += ' ';
        d += s.cmd;
        if (s.cmd == 'C') {
            put(s.p[0], s.p[1], true);
            put(s.p[2], s.p[3], true);
            put(s.p[4], s.p[5], false);
        } else if (s.cmd != 'Z') put(s.p[0], s.p[1], false);
    }
    return d;
}
inline void pathEnd(const PathSegment& s, float& x, float& y)
{
    const int k = s.cmd == 'C' ? 4 : 0;
    x = s.p[k];
    y = s.p[k + 1];
}
// The number of coordinates a segment carries (a cubic's two controls and endpoint, none for Z).
inline int pathCoordinateCount(const PathSegment& s) { return s.cmd == 'C' ? 6 : s.cmd == 'Z' ? 0 : 2; }
namespace path_detail {
// (reverses one contour at a time: its edges are kept with their start points until the contour ends)
struct PathReverser {
    struct Edge {
        PathSegment segment;
        float x, y;   // (the point the edge starts from)
    };
    std::vector<Edge> edges;
    std::vector<PathSegment> out;
    float sx = 0, sy = 0, x = 0, y = 0;   // (the contour's start and the current point)
    bool active = false;
    // (a closed contour gets an explicit edge back to its start, so its reversal starts there)
    void closeGap()
    {
        if (x != sx || y != sy) {
            PathSegment line;
            line.cmd = 'L';
            line.p[0] = sx;
            line.p[1] = sy;
            edges.push_back({ line, x, y });
            x = sx;
            y = sy;
        }
    }
    // (each edge, last first, now ends where it started; a cubic's controls swap)
    void emitReversedEdges()
    {
        for (auto it = edges.rbegin(); it != edges.rend(); ++it) {
            PathSegment s = it->segment;
            if (s.cmd == 'C') {
                std::swap(s.p[0], s.p[2]);
                std::swap(s.p[1], s.p[3]);
                s.p[4] = it->x;
                s.p[5] = it->y;
            } else {
                s.p[0] = it->x;
                s.p[1] = it->y;
            }
            out.push_back(s);
        }
    }
    // (Z closes the straight edge back to the start without repeating it)
    void emitClose()
    {
        if (!edges.empty() && out.back().cmd == 'L' && out.back().p[0] == x && out.back().p[1] == y) out.pop_back();
        PathSegment close;
        close.cmd = 'Z';
        out.push_back(close);
    }
    void flush(bool closed)
    {
        if (!active) return;
        if (closed) closeGap();
        PathSegment move;
        move.cmd = 'M';
        move.p[0] = x;
        move.p[1] = y;
        out.push_back(move);
        emitReversedEdges();
        if (closed) emitClose();
        edges.clear();
        active = false;
    }
    void add(const PathSegment& s)
    {
        if (s.cmd == 'M') {
            flush(false);
            sx = x = s.p[0];
            sy = y = s.p[1];
            active = true;
        } else if (s.cmd == 'Z') {
            if (!active) throw std::invalid_argument("Close an existing contour");
            flush(true);
        } else {
            if (!active || (s.cmd != 'L' && s.cmd != 'C')) throw std::invalid_argument("Choose an M/L/C/Z path");
            edges.push_back({ s, x, y });
            pathEnd(s, x, y);
        }
    }
};
}   // namespace path_detail
inline std::vector<PathSegment> reversePath(const std::vector<PathSegment>& segments)
{
    path_detail::PathReverser reverser;
    for (const auto& s : segments) reverser.add(s);
    reverser.flush(false);
    return std::move(reverser.out);
}
namespace path_detail {
// (the contour holding a segment: its M, and the segment whose endpoint repeats that M before Z, or none: size())
struct Contour { size_t first, closing; };
inline Contour contourOf(const std::vector<PathSegment>& segs, size_t k)
{
    size_t first = k;
    while (first > 0 && segs[first].cmd != 'M') --first;
    size_t end = first + 1;
    while (end < segs.size() && segs[end].cmd != 'M' && segs[end].cmd != 'Z') ++end;
    size_t closing = segs.size();
    if (end < segs.size() && segs[end].cmd == 'Z' && end > first + 1) {
        float x, y;
        pathEnd(segs[end - 1], x, y);
        if (x == segs[first].p[0] && y == segs[first].p[1]) closing = end - 1;
    }
    return { first, closing };
}
// (moves the coordinate pair at p[at] of a segment, when there is one)
inline void nudge(PathSegment* s, int at, float dx, float dy)
{
    if (!s) return;
    s->p[at] += dx;
    s->p[at + 1] += dy;
}
// Moves anchor k's point ("" its anchor with both controls, "in" or "out" one control alone).
inline void moveAnchor(std::vector<PathSegment>& segs, size_t k, const Contour& contour, const std::string& side, float dx, float dy)
{
    PathSegment& s = segs[k];
    const bool wraps = k == contour.first && contour.closing < segs.size();   // (the first anchor of a closed contour)
    PathSegment* next = k + 1 < segs.size() && segs[k + 1].cmd == 'C' ? &segs[k + 1] : nullptr;
    PathSegment* incoming = s.cmd == 'C' ? &s : wraps && segs[contour.closing].cmd == 'C' ? &segs[contour.closing] : nullptr;
    if (side == "in") nudge(incoming, 2, dx, dy);
    else if (side == "out") nudge(next, 0, dx, dy);
    else {
        nudge(&s, s.cmd == 'C' ? 4 : 0, dx, dy);
        if (wraps) nudge(&segs[contour.closing], segs[contour.closing].cmd == 'C' ? 4 : 0, dx, dy);
        nudge(incoming, 2, dx, dy);
        nudge(next, 0, dx, dy);
    }
}
// (an anchor's id for a coordinate of segment s: a cubic's first control is the previous anchor's "out")
inline std::string pointId(const PathSegment& s, size_t local, int anchor)
{ return s.cmd == 'C' && local < 2 ? "p" + std::to_string(anchor - 1) + ".out" : s.cmd == 'C' && local < 4 ? "p" + std::to_string(anchor) + ".in" : "p" + std::to_string(anchor); }
// (path data written with absolute M, L, C and Z only, so its coordinates index directly; also for profiles)
inline void requireAbsoluteCommands(const std::string& d, const char* message)
{
    for (const char c : d)
        if (std::isalpha((unsigned char)c) && c != 'e' && c != 'E' && c != 'M' && c != 'L' && c != 'C' && c != 'Z') throw std::invalid_argument(message);
}
}   // namespace path_detail
inline std::vector<PathSegment> movePathPoint(std::vector<PathSegment> segs, const std::string& id, float dx, float dy)
{   // ("p2": the anchor, its controls with it; "p2.in", "p2.out": a control alone)
    const size_t dot = id.find('.');
    const int n = std::stoi(id.substr(1, dot == std::string::npos ? std::string::npos : dot - 1));
    const std::string side = dot == std::string::npos ? std::string() : id.substr(dot + 1);
    int i = -1;
    for (size_t k = 0; k < segs.size(); ++k) {
        if (segs[k].cmd == 'Z') continue;
        ++i;
        if (i != n) continue;
        const auto contour = path_detail::contourOf(segs, k);
        if (k == contour.closing) k = contour.first;   // The explicit closing endpoint aliases the first anchor.
        path_detail::moveAnchor(segs, k, contour, side, dx, dy);
        break;
    }
    return segs;
}
inline std::string movePathData(const std::string& d, const std::string& id, float dx, float dy)
{
    if (!std::isfinite(dx) || !std::isfinite(dy)) throw std::invalid_argument("Path movement must be finite");
    if (dx == 0 && dy == 0) return d;
    const auto original = parsePath(d), moved = movePathPoint(original, id, dx, dy);
    for (const auto& s : moved)
        for (int i = 0; i < pathCoordinateCount(s); ++i)
            if (!std::isfinite(s.p[i])) throw std::invalid_argument("Moved coordinates are out of range");
    const auto result = writePath(moved);
    return result == writePath(original) ? d : result;
}
// Inspector coordinates use the same anchor/control movement as viewport dragging.
inline std::string setPathCoordinate(const std::string& d, size_t coordinate, float value)
{
    if (!std::isfinite(value)) throw std::invalid_argument("A path coordinate must be finite");
    path_detail::requireAbsoluteCommands(d, "Choose an absolute M/L/C/Z path");
    const auto segments = parsePath(d);
    size_t at = 0;
    int anchor = -1;
    for (const auto& s : segments) {
        if (s.cmd == 'Z') continue;
        ++anchor;
        const size_t count = (size_t)pathCoordinateCount(s);
        if (coordinate < at + count) {
            const size_t local = coordinate - at;
            const float delta = value - s.p[local];
            if (delta == 0) return d;
            const auto moved = movePathPoint(segments, path_detail::pointId(s, local, anchor), local % 2 ? 0 : delta, local % 2 ? delta : 0);
            return writePath(moved);
        }
        at += count;
    }
    throw std::invalid_argument("No such path coordinate");
}
inline std::vector<PathSegment> removePathPoint(std::vector<PathSegment> segs, int n)
{
    int i = -1;
    for (size_t k = 0; k < segs.size(); ++k) {
        if (segs[k].cmd == 'Z' || ++i != n) continue;
        if (!k && k + 1 < segs.size()) {
            float x, y;
            pathEnd(segs[1], x, y);
            PathSegment m;
            m.cmd = 'M';
            m.p[0] = x;
            m.p[1] = y;
            segs[1] = m;
        }
        segs.erase(segs.begin() + (long)k);
        break;
    }
    return segs;
}
inline std::vector<PathSegment> splitPath(std::vector<PathSegment> segs, size_t k, float t)
{
    if (k == 0 || k >= segs.size() || t <= 0 || t >= 1) throw std::invalid_argument("Split requires an interior point on an existing segment");
    float ax = 0, ay = 0;
    if (k) pathEnd(segs[k - 1], ax, ay);
    const auto mix = [t](float a, float b) { return a + (b - a) * t; };
    PathSegment one, two;
    if (segs[k].cmd == 'C') {
        const float* p = segs[k].p;
        const float bx = mix(ax, p[0]), by = mix(ay, p[1]), mx = mix(p[0], p[2]), my = mix(p[1], p[3]), cx = mix(p[2], p[4]), cy = mix(p[3], p[5]), dx = mix(bx, mx), dy = mix(by, my),
                    ex = mix(mx, cx), ey = mix(my, cy), fx = mix(dx, ex), fy = mix(dy, ey);
        one.cmd = two.cmd = 'C';
        const float a[6] = { bx, by, dx, dy, fx, fy }, b[6] = { ex, ey, cx, cy, p[4], p[5] };
        std::copy(a, a + 6, one.p);
        std::copy(b, b + 6, two.p);
        segs[k] = one;
        segs.insert(segs.begin() + (long)k + 1, two);
    } else {
        one.cmd = 'L';
        one.p[0] = mix(ax, segs[k].p[0]);
        one.p[1] = mix(ay, segs[k].p[1]);
        segs.insert(segs.begin() + (long)k, one);
    }
    return segs;
}
}
