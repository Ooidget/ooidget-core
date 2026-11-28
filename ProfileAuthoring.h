// Geometry-only vector profiles for authoring hosts. No Solid or renderer dependency.
#pragma once
#include "Authoring.h"
#include "AuthoringSvg.h"
#include "PathOperations.h"
#include <algorithm>
#include <array>
namespace ooidget_ui::authoring {
namespace profile_detail {
// (the tilt's per-axis angles in degrees and its pivot, each zero when absent)
inline void readTilt(const json& tilt, std::array<double, 3>& pivot, std::array<double, 3>& angles)
{
    const char* axes[] = { "x", "y", "z" };
    for (size_t k = 0; k < 3; ++k)
        if (tilt.contains(axes[k])) {
            if (!tilt[axes[k]].is_number() || !std::isfinite(angles[k] = tilt[axes[k]].get<double>())) throw std::invalid_argument("Tilt angles must be finite numbers");
        }
    if (tilt.contains("about")) {
        const auto& p = tilt["about"];
        if (!p.is_array() || p.size() != 3) throw std::invalid_argument("The pivot needs three finite numbers");
        for (size_t k = 0; k < 3; ++k)
            if (!p[k].is_number() || !std::isfinite(pivot[k] = p[k].get<double>())) throw std::invalid_argument("The pivot needs three finite numbers");
    }
}
// (rotates about X, then Y, then Z)
inline void rotateXyz(std::array<double, 3>& point, const std::array<double, 3>& angles)
{
    for (size_t k = 0; k < 3; ++k) {
        const double a = std::remainder(angles[k], 360.0) * std::acos(-1.0) / 180, c = std::cos(a), s = std::sin(a);
        const size_t u = (k + 1) % 3, v = (k + 2) % 3;
        const double x = point[u], y = point[v];
        point[u] = c * x - s * y;
        point[v] = s * x + c * y;
    }
}
}   // namespace profile_detail
// Operand-local profile coordinates mapped through the Solid extension's XYZ tilt.
inline std::array<double, 3> profilePoint3d(const nlohmann::json& body, std::array<double, 3> point, bool direction = false)
{
    using namespace profile_detail;
    for (const auto v : point)
        if (!std::isfinite(v)) throw std::invalid_argument("Profile coordinates must be finite");
    if (!body.contains("tilt")) return point;
    const auto& tilt = body["tilt"];
    if (!tilt.is_object()) throw std::invalid_argument("Choose a numeric operand tilt");
    std::array<double, 3> pivot{}, angles{};
    readTilt(tilt, pivot, angles);
    if (direction) pivot = {};
    for (size_t k = 0; k < 3; ++k) point[k] -= pivot[k];
    rotateXyz(point, angles);
    for (size_t k = 0; k < 3; ++k) {
        point[k] += pivot[k];
        if (!std::isfinite((float)point[k])) throw std::invalid_argument("Transformed profile coordinates are out of range");
    }
    return point;
}
// An extruded profile's two source coordinates placed on its world-space end plane.
inline std::array<double, 3> profilePlanePoint3d(const nlohmann::json& body, double u, double v, double depth)
{
    const auto axis = body.value("axis", std::string("z"));
    if (axis != "x" && axis != "y" && axis != "z") throw std::invalid_argument("Choose an X, Y or Z extrusion");
    const std::array<double, 3> point = axis == "x" ? std::array<double, 3>{ depth, u, v } : axis == "y" ? std::array<double, 3>{ u, depth, v } : std::array<double, 3>{ u, v, depth };
    return profilePoint3d(body, point);
}
namespace profile_detail {
using edit_detail::isFiniteNumber;
using edit_detail::rejectKeys;
// (a layer with a literal four-number box and no bound geometry)
inline void requirePlainBox(const json& layer)
{
    for (const char* key : { "boxExpr", "shapeExpr", "radiusExpr", "rotateExpr", "dExpr", "frame", "corner" })
        if (layer.is_object() && layer.contains(key)) throw std::invalid_argument("Apply bound geometry, layout and corner modifiers before creating a profile");
    if (!layer.is_object() || !layer.contains("box") || !layer["box"].is_array() || layer["box"].size() != 4) throw std::invalid_argument("Choose a shape with a numeric box");
    for (const auto& v : layer["box"])
        if (!isFiniteNumber(v)) throw std::invalid_argument("Bound geometry must be edited through its source");
}
// (no transform, embedding, operation, rotation or scale the profile would drop)
inline void requireUntransformed(const json& layer)
{
    rejectKeys(layer, { "transform", "clip", "edge", "pathExpr", "svg", "svgExpr" }, "Convert transformed or embedded geometry to plain editable shapes first");
    if (layer.contains("ops") && (!layer["ops"].is_array() || !layer["ops"].empty())) throw std::invalid_argument("Apply geometry operations before creating a profile");
    if (layer.contains("rotate") && (!layer["rotate"].is_number() || layer["rotate"].get<double>() != 0)) throw std::invalid_argument("Apply rotation before creating a profile");
    rejectKeys(layer, { "scale", "scaleX", "scaleY", "skew", "skewX", "skewY" }, "Apply transforms before creating a profile");
}
// (a solid is made from a filled area; a stroke alone has none)
inline void requireFilled(const json& layer)
{
    bool filled = false;
    const auto effects = layer.value("effects", json::array());
    if (effects.is_array())
        for (const auto& fx : effects)
            if (fx.is_object() && fx.value("type", std::string()) == "fill" && !(fx.contains("color") && fx["color"] == "none")) filled = true;
    if (!filled) throw std::invalid_argument("Choose a filled outline; strokes need outline conversion");
}
inline void requireProfileContour(const std::vector<PathSegment>& segments)
{
    int moves = 0, closes = 0;
    for (const auto& s : segments) {
        moves += s.cmd == 'M';
        closes += s.cmd == 'Z';
    }
    if (moves != 1 || closes != 1 || segments.size() < 3 || segments.back().cmd != 'Z') throw std::invalid_argument("Choose one closed contour; build holes as separate solid cuts");
}
// (design coordinates to the profile plane: y up, about the box's centre, or its left edge and bottom for a revolution)
inline void toProfilePlane(std::vector<PathSegment>& segments, double w, double h, bool radial)
{
    for (auto& segment : segments) {
        const int count = pathCoordinateCount(segment);
        for (int i = 0; i < count; i += 2) {
            const double x = segment.p[i] - (radial ? 0 : w / 2), y = (radial ? h : h / 2) - segment.p[i + 1];
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7 || std::abs(y) > 1e7) throw std::invalid_argument("Profile coordinates are out of range");
            if (radial && x < 0) throw std::invalid_argument("The profile crosses the revolution axis");
            segment.p[i] = (float)x;
            segment.p[i + 1] = (float)y;
        }
    }
}
inline json rectProfile(const json& layer, double w, double h, bool radial)
{
    const json radius = layer.value("radius", json(0));
    if (!isFiniteNumber(radius) || radius.get<double>() < 0) throw std::invalid_argument("Choose a uniform numeric corner radius");
    return { { "shape", "rect" }, { "x", radial ? w / 2 : 0.0 }, { "y", radial ? h / 2 : 0.0 }, { "w", w }, { "h", h }, { "round", std::min({ radius.get<double>(), w / 2, h / 2 }) } };
}
inline json pathProfile(const json& layer, double w, double h, bool radial)
{
    bool closed = false;
    const auto normalized = svg_detail::path(layer["d"].get<std::string>(), { 1, 0, 0 }, closed);
    if (!closed) throw std::invalid_argument("Close the outline before making a solid");
    auto segments = parsePath(normalized);
    requireProfileContour(segments);
    toProfilePlane(segments, w, h, radial);
    return { { "shape", "path" }, { "d", writePath(segments) } };
}
}   // namespace profile_detail
inline nlohmann::json profile2d(const nlohmann::json& layer, bool radial = false)
{
    using namespace profile_detail;
    requirePlainBox(layer);
    const double w = layer["box"][2], h = layer["box"][3];
    if (w <= 0 || h <= 0 || w > 1e7 || h > 1e7) throw std::invalid_argument("Choose a finite, positive profile size");
    requireUntransformed(layer);
    requireFilled(layer);
    const std::string shape = layer.value("shape", std::string());
    if (shape == "rect") return rectProfile(layer, w, h, radial);
    if (shape == "ellipse") return { { "shape", "ellipse" }, { "x", radial ? w / 2 : 0.0 }, { "y", radial ? h / 2 : 0.0 }, { "rx", w / 2 }, { "ry", h / 2 } };
    if (shape != "path" || !layer.contains("d") || !layer["d"].is_string()) throw std::invalid_argument("Choose a rectangle, ellipse or closed editable path");
    return pathProfile(layer, w, h, radial);
}
// Replace only the extracted outline. Depth, paint and operation modifiers stay authored.
inline nlohmann::json profileGeometry2d(const nlohmann::json& body)
{
    using json = nlohmann::json;
    if (!body.is_object() || body.contains("sketch") || body.contains("of")) throw std::invalid_argument("Choose a plain vector-derived profile");
    const std::string shape = body.value("shape", std::string());
    if (shape != "rect" && shape != "ellipse" && shape != "path") throw std::invalid_argument("Choose a supported profile shape");
    json geometry = { { "shape", shape } };
    for (const char* key : { "x", "y", "w", "h", "rx", "ry", "round", "d" })
        if (body.contains(key)) {
            if (std::string_view(key) == "d") {
                if (!body[key].is_string()) throw std::invalid_argument("Bound outlines must be edited through their source");
                parsePath(body[key].get<std::string>());
            } else if (!body[key].is_number() || !std::isfinite(body[key].get<double>())) throw std::invalid_argument("Bound profile coordinates must be edited through their source");
            geometry[key] = body[key];
        }
    return geometry;
}
inline nlohmann::json replaceProfile2d(const nlohmann::json& body, const nlohmann::json& layer, bool radial = false)
{
    profileGeometry2d(body);   // refuse flattening expression-bound geometry
    if (body.contains("axis") && (!body["axis"].is_string() || (body["axis"] != "turn" && body["axis"] != "z"))) throw std::invalid_argument("Choose an extruded or revolved profile");
    if ((body.value("axis", std::string("z")) == "turn") != radial) throw std::invalid_argument("The source and operation modelling modes differ");
    const auto geometry = profile2d(layer, radial);
    auto result = body;
    for (const char* key : { "shape", "x", "y", "w", "h", "rx", "ry", "round", "d" }) result.erase(key);
    for (const auto& entry : geometry.items()) result[entry.key()] = entry.value();
    return result;
}

namespace profile_detail {
// (a plain extruded path: no composition, transform, bound offset, rotation or taper between the path and the solid)
inline void requirePathProfileBody(const json& body)
{
    if (!body.is_object() || body.value("shape", std::string()) != "path" || !body.value("d", json()).is_string()) throw std::invalid_argument("Choose an extruded path profile");
    const auto axis = body.value("axis", std::string("z"));
    if (axis != "x" && axis != "y" && axis != "z") throw std::invalid_argument("Choose an X, Y or Z path profile");
    rejectKeys(body, { "sketch", "of", "part", "all", "any", "transform", "scale", "scaleX", "scaleY" }, "Edit transformed or composed profiles through their source");
    for (const char* key : { "x", "y", "rotate", "taper" })
        if (body.contains(key) && (!body[key].is_number() || !std::isfinite(body[key].get<double>()))) throw std::invalid_argument("Bound profile coordinates must be edited through their source");
    if (body.value("rotate", 0.0) != 0 || body.value("taper", 0.0) != 0) throw std::invalid_argument("Edit rotated or tapered outlines through their source");
}
// Whether the path is one contour, and closed; anything else, or an open contour when one is required, is rejected.
inline bool profileContourClosed(const std::vector<PathSegment>& segs, bool requireClosed)
{
    int moves = 0, closes = 0;
    for (const auto& seg : segs) {
        moves += seg.cmd == 'M';
        closes += seg.cmd == 'Z';
    }
    const bool closed = !segs.empty() && segs.back().cmd == 'Z';
    if (segs.size() < (closed ? 3u : 2u) || segs.front().cmd != 'M' || moves != 1 || closes != (closed ? 1 : 0) || (requireClosed && !closed))
        throw std::invalid_argument(requireClosed ? "Choose one closed path contour" : "Choose one path contour");
    return closed;
}
// (a path's editable points, each with the index of the path coordinate it sets)
struct ProfileNodes {
    const std::vector<PathSegment>& segs;
    bool closed;
    json nodes = json::array();
    int coordinate = 0;   // (the first coordinate of the current segment)
    void add(const std::string& id, bool control, float x, float y, float ax, float ay, int index, const std::string& label, const std::string& title)
    { nodes.push_back({ { "id", id }, { "control", control }, { "x", x }, { "y", y }, { "anchorX", ax }, { "anchorY", ay }, { "coordinate", index }, { "label", label }, { "title", title } }); }
    // (the endpoint closing a contour onto its start is the first anchor again: only its incoming control is listed)
    bool addSeam(size_t i, float x, float y)
    {
        const auto& seg = segs[i];
        if (!(closed && i + 2 == segs.size() && i > 0 && x == segs[0].p[0] && y == segs[0].p[1])) return false;
        if (seg.cmd == 'C') add("p0.in", true, seg.p[2], seg.p[3], x, y, coordinate + 2, "A1 in", "Anchor 1 incoming control");
        coordinate += seg.cmd == 'C' ? 6 : 2;
        return true;
    }
    // (anchor n ending segment i, its incoming control, and the next cubic's outgoing control)
    void addAnchor(size_t i, int n)
    {
        const auto& seg = segs[i];
        float x, y;
        pathEnd(seg, x, y);
        if (addSeam(i, x, y)) return;
        const auto id = "p" + std::to_string(n), anchor = "Anchor " + std::to_string(n + 1), shortName = "A" + std::to_string(n + 1);
        add(id, false, x, y, x, y, coordinate + (seg.cmd == 'C' ? 4 : 0), anchor, anchor);
        if (seg.cmd == 'C') add(id + ".in", true, seg.p[2], seg.p[3], x, y, coordinate + 2, shortName + " in", anchor + " incoming control");
        const int count = seg.cmd == 'C' ? 6 : 2;
        if (i + 1 < segs.size() && segs[i + 1].cmd == 'C') add(id + ".out", true, segs[i + 1].p[0], segs[i + 1].p[1], x, y, coordinate + count, shortName + " out", anchor + " outgoing control");
        coordinate += count;
    }
};
}   // namespace profile_detail
// The two untransformed source coordinates of a canonical extruded Solid path.
inline nlohmann::json profilePathNodes(const nlohmann::json& body, bool requireClosed = true)
{
    using namespace profile_detail;
    requirePathProfileBody(body);
    const std::string d = body["d"];
    path_detail::requireAbsoluteCommands(d, "Choose an absolute M/L/C/Z profile");
    const auto segs = parsePath(d);
    const bool closed = profileContourClosed(segs, requireClosed);
    // Path data is absolute in the source plane; x/y are not path translations.
    ProfileNodes list{ segs, closed };
    int n = -1;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (segs[i].cmd == 'Z') continue;
        list.addAnchor(i, ++n);
    }
    return std::move(list.nodes);
}
namespace profile_detail {
inline bool hasNode(const json& nodes, const std::string& id)
{
    return std::any_of(nodes.begin(), nodes.end(), [&](const json& node) { return node["id"] == id; });
}
// (every coordinate finite and within the profile range)
inline void requireProfileRange(const std::vector<PathSegment>& segments)
{
    for (const auto& seg : segments)
        for (int i = 0; i < pathCoordinateCount(seg); ++i)
            if (!std::isfinite(seg.p[i]) || std::abs(seg.p[i]) > 1e7f) throw std::invalid_argument("Profile coordinates are out of range");
}
// (the body with its path replaced)
inline json withPath(const json& body, const std::vector<PathSegment>& segments)
{
    auto result = body;
    result["d"] = writePath(segments);
    return result;
}
// (an explicit straight edge from the last endpoint back to the start, before the closing Z)
inline void insertClosingLine(std::vector<PathSegment>& segments)
{
    PathSegment line;
    line.cmd = 'L';
    line.p[0] = segments[0].p[0];
    line.p[1] = segments[0].p[1];
    segments.insert(segments.end() - 1, line);
}
// (line i becomes the straight cubic with controls at its thirds; false when it is not a line)
inline bool curveLine(std::vector<PathSegment>& segments, size_t i)
{
    if (i == 0 || i >= segments.size() || segments[i].cmd != 'L') return false;
    float x, y;
    pathEnd(segments[i - 1], x, y);
    const float ex = segments[i].p[0], ey = segments[i].p[1];
    auto& s = segments[i];
    s.cmd = 'C';
    s.p[0] = x + (ex - x) / 3;
    s.p[1] = y + (ey - y) / 3;
    s.p[2] = ex + (x - ex) / 3;
    s.p[3] = ey + (y - ey) / 3;
    s.p[4] = ex;
    s.p[5] = ey;
    return true;
}
// Gives anchor k cubic handles by curving its lines in and out (at the seam, the closing edge made explicit).
inline void createHandles(std::vector<PathSegment>& segments, size_t k, bool closed)
{
    float sx = segments[0].p[0], sy = segments[0].p[1], ex, ey;
    pathEnd(segments[segments.size() - (closed ? 2u : 1u)], ex, ey);
    if (closed && (k == 0 || k + 2 == segments.size()) && (ex != sx || ey != sy)) insertClosingLine(segments);
    bool changed = false;
    if (k > 0) changed = curveLine(segments, k);
    else if (closed) changed = curveLine(segments, segments.size() - 2);
    changed = curveLine(segments, k + 1) || changed;
    if (!changed) throw std::invalid_argument("Cubic handles already exist");
}
// (the cubics holding anchor k's incoming and outgoing controls, -1 for none; the seam's incoming one closes the contour)
struct Handles { int incoming, outgoing; };
inline Handles anchorHandles(const std::vector<PathSegment>& segments, size_t k, bool closed, float x, float y)
{
    Handles h{ segments[k].cmd == 'C' ? (int)k : -1, k + 1 < segments.size() && segments[k + 1].cmd == 'C' ? (int)k + 1 : -1 };
    if (closed && k == 0 && segments.size() > 2 && segments[segments.size() - 2].cmd == 'C') {
        float ex, ey;
        pathEnd(segments[segments.size() - (closed ? 2u : 1u)], ex, ey);
        if (ex == x && ey == y) h.incoming = (int)segments.size() - 2;
    }
    return h;
}
// (both controls on one tangent through the anchor, keeping their lengths or, symmetric, their mean; false when no
// direction exists)
inline bool alignHandles(std::vector<PathSegment>& segments, const Handles& h, float x, float y, bool symmetric)
{
    auto& in = segments[h.incoming];
    auto& out = segments[h.outgoing];
    const double ix = in.p[2] - x, iy = in.p[3] - y, ox = out.p[0] - x, oy = out.p[1] - y;
    double li = std::hypot(ix, iy), lo = std::hypot(ox, oy), tx = ox - ix, ty = oy - iy, n = std::hypot(tx, ty);
    if (n == 0) {
        tx = ox;
        ty = oy;
        n = lo;
    }
    if (n == 0) return false;
    if (symmetric) li = lo = (li + lo) / 2;
    tx /= n;
    ty /= n;
    in.p[2] = (float)(x - tx * li);
    in.p[3] = (float)(y - ty * li);
    out.p[0] = (float)(x + tx * lo);
    out.p[1] = (float)(y + ty * lo);
    return true;
}
// Aligns, mirrors or collapses anchor k's handles; false when there is nothing to change.
inline bool editHandles(std::vector<PathSegment>& segments, size_t k, bool closed, const std::string& action)
{
    float x, y;
    pathEnd(segments[k], x, y);
    const Handles h = anchorHandles(segments, k, closed, x, y);
    if (action != "collapse" && (h.incoming < 0 || h.outgoing < 0)) throw std::invalid_argument("Choose an anchor with two cubic handles");
    if (h.incoming < 0 && h.outgoing < 0) throw std::invalid_argument("Choose an anchor with a cubic handle");
    if (action != "collapse") return alignHandles(segments, h, x, y, action == "symmetric");
    if (h.incoming >= 0) {
        segments[h.incoming].p[2] = x;
        segments[h.incoming].p[3] = y;
    }
    if (h.outgoing >= 0) {
        segments[h.outgoing].p[0] = x;
        segments[h.outgoing].p[1] = y;
    }
    return true;
}
}   // namespace profile_detail
inline nlohmann::json profileTangents(const nlohmann::json& body, const std::string& id, const std::string& action, bool requireClosed = true)
{
    using namespace profile_detail;
    const auto nodes = profilePathNodes(body, requireClosed);
    if (!hasNode(nodes, id)) throw std::invalid_argument("Choose an existing profile point");
    if (action != "align" && action != "symmetric" && action != "collapse" && action != "create") throw std::invalid_argument("Choose a tangent action");
    const auto anchor = id.substr(0, id.find('.'));
    const size_t k = std::stoull(anchor.substr(1));
    auto segments = parsePath(body["d"]);
    const bool closed = segments.back().cmd == 'Z';
    if (k >= segments.size() - (closed ? 1u : 0u)) throw std::invalid_argument("Choose an anchor");
    if (action == "create") {
        createHandles(segments, k, closed);
        return withPath(body, segments);
    }
    if (!editHandles(segments, k, closed, action)) return body;
    requireProfileRange(segments);
    return withPath(body, segments);
}
namespace profile_detail {
// (a midpoint anchor on the segment after anchor k, which becomes the selection)
inline std::string splitAfter(std::vector<PathSegment>& segments, size_t k)
{
    if (k + 1 >= segments.size()) throw std::invalid_argument("The last open anchor has no next segment");
    if (segments[k + 1].cmd == 'Z') insertClosingLine(segments);
    segments = splitPath(std::move(segments), k + 1, .5f);
    return "p" + std::to_string(k + 1);
}
// Removes anchor k of a path with this many anchors, returning the anchor selected afterwards.
inline std::string deleteAnchor(std::vector<PathSegment>& segments, size_t k, size_t anchors, bool closed)
{
    if (anchors <= 2) throw std::invalid_argument("A path keeps at least two anchors");
    if (closed) {
        float x, y;
        pathEnd(segments[segments.size() - 2], x, y);
        if (x != segments[0].p[0] || y != segments[0].p[1]) insertClosingLine(segments);
    }
    std::string selected;
    if (closed && k == 0) {
        // Rotate the closed edge cycle before removal so the old seam endpoint cannot survive as another anchor.
        PathSegment start;
        start.cmd = 'M';
        pathEnd(segments[1], start.p[0], start.p[1]);
        std::vector<PathSegment> rotated{ start };
        for (size_t i = 2; i + 1 < segments.size(); ++i) rotated.push_back(segments[i]);
        rotated.push_back(segments[1]);
        rotated.push_back(segments.back());
        segments = std::move(rotated);
        k = anchors - 1;
        selected = "p0";
    } else selected = "p" + std::to_string(std::min(k, anchors - 2));
    segments = removePathPoint(std::move(segments), (int)k);
    return selected;
}
}   // namespace profile_detail
// Topology edits return the retained source body and a rebased personal selection.
inline nlohmann::json editProfilePathPoint(const nlohmann::json& body, const std::string& id, const std::string& action, bool requireClosed = true)
{
    using namespace profile_detail;
    const auto nodes = profilePathNodes(body, requireClosed);
    json picked;
    size_t anchors = 0;
    for (const auto& node : nodes) {
        if (!node["control"].get<bool>()) ++anchors;
        if (node["id"] == id) picked = node;
    }
    if (picked.is_null()) throw std::invalid_argument("Choose an existing profile point");
    auto result = body;
    if (action == "collapse_control") {
        if (!picked["control"].get<bool>()) throw std::invalid_argument("Choose a control handle");
        result["d"] = movePathData(body["d"], id, picked["anchorX"].get<float>() - picked["x"].get<float>(), picked["anchorY"].get<float>() - picked["y"].get<float>());
        return { { "profile", result }, { "selected", id } };
    }
    if (picked["control"].get<bool>()) throw std::invalid_argument("Choose an anchor rather than a control handle");
    auto segments = parsePath(body["d"]);
    const bool closed = segments.back().cmd == 'Z';
    const size_t k = std::stoull(id.substr(1));
    std::string selected;
    if (action == "split") selected = splitAfter(segments, k);
    else if (action == "delete") selected = deleteAnchor(segments, k, anchors, closed);
    else throw std::invalid_argument("Choose a point editing action");
    requireProfileRange(segments);
    result["d"] = writePath(segments);
    profilePathNodes(result, requireClosed);
    return { { "profile", result }, { "selected", selected } };
}
inline nlohmann::json moveProfilePathPoint(const nlohmann::json& body, const std::string& id, float dx, float dy)
{
    using namespace profile_detail;
    const auto nodes = profilePathNodes(body);
    if (!hasNode(nodes, id) || !std::isfinite(dx) || !std::isfinite(dy)) throw std::invalid_argument("Choose a valid profile point and finite movement");
    if (dx == 0 && dy == 0) return body;
    const auto moved = movePathPoint(parsePath(body["d"].get<std::string>()), id, dx, dy);
    requireProfileRange(moved);
    return withPath(body, moved);
}

}
