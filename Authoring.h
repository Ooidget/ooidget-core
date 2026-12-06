// Pure authoring operations on standard Ooidget documents. No renderer or application state.
#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>
#include <numeric>
#include "PathOperations.h"

namespace ooidget_ui::authoring {
using json = nlohmann::json;
namespace edit_detail {
inline bool isFiniteNumber(const json& v) { return v.is_number() && std::isfinite(v.get<double>()); }
// (a fill or stroke effect, the paints a gradient or rotation edit applies to)
inline bool isPaintEffect(const json& fx) { return fx.is_object() && (fx.value("type", std::string()) == "fill" || fx.value("type", std::string()) == "stroke"); }
// (an explicit "d" path, the only layer the path edits change)
inline void requireEditablePath(const json& layer)
{
    if (!layer.is_object() || layer.value("shape", std::string()) != "path" || !layer.value("d", json()).is_string()) throw std::invalid_argument("Choose an editable path");
}
// (a layer carrying any of these keys would override the edit, so it must be applied first)
inline void rejectKeys(const json& layer, std::initializer_list<const char*> keys, const char* message)
{
    for (const char* key : keys)
        if (layer.contains(key)) throw std::invalid_argument(message);
}
// (four finite numbers; one message for the wrong shape, one for a bad coordinate)
inline void requireFiniteBox(const json& box, const char* shapeMessage, const char* finiteMessage)
{
    if (!box.is_array() || box.size() != 4) throw std::invalid_argument(shapeMessage);
    for (const auto& v : box)
        if (!isFiniteNumber(v)) throw std::invalid_argument(finiteMessage);
}
// Whether a path is one contour, and closed; anything else is rejected.
inline bool singleContourClosed(const std::vector<PathSegment>& segments)
{
    int moves = 0, closes = 0;
    for (const auto& s : segments) {
        moves += s.cmd == 'M';
        closes += s.cmd == 'Z';
    }
    const bool closed = !segments.empty() && segments.back().cmd == 'Z';
    if (segments.size() < 2 || segments.front().cmd != 'M' || moves != 1 || closes != (closed ? 1 : 0)) throw std::invalid_argument("Choose one path contour");
    return closed;
}
// (dropping Z keeps the closing edge as an explicit line back to the start)
inline void openContour(std::vector<PathSegment>& segments)
{
    segments.pop_back();
    float x, y;
    pathEnd(segments.back(), x, y);
    if (x != segments.front().p[0] || y != segments.front().p[1]) {
        PathSegment edge;
        edge.cmd = 'L';
        edge.p[0] = segments.front().p[0];
        edge.p[1] = segments.front().p[1];
        segments.push_back(edge);
    }
}
// (builds an outline, dropping a line that would not move the pen)
struct Outline {
    std::vector<PathSegment> path;
    void put(char cmd, std::initializer_list<double> values)
    {
        PathSegment s;
        s.cmd = cmd;
        int i = 0;
        for (const auto v : values) s.p[i++] = (float)v;
        if (cmd == 'L' && !path.empty()) {
            float x, y;
            pathEnd(path.back(), x, y);
            if (x == s.p[0] && y == s.p[1]) return;
        }
        path.push_back(s);
    }
};
// (four quarter arcs; k is the cubic's control distance for a unit quarter circle)
inline void ellipseOutline(Outline& o, double w, double h, double k)
{
    const double x = w / 2, y = h / 2;
    o.put('M', { w, y });
    o.put('C', { w, y + k * y, x + k * x, h, x, h });
    o.put('C', { x - k * x, h, 0, y + k * y, 0, y });
    o.put('C', { 0, y - k * y, x - k * x, 0, x, 0 });
    o.put('C', { x + k * x, 0, w, y - k * y, w, y });
}
// (straight edges with a quarter arc at each corner when the layer's uniform radius is nonzero)
inline void rectOutline(Outline& o, const json& layer, double w, double h, double k)
{
    const auto radius = layer.value("radius", json(0));
    if (!isFiniteNumber(radius) || radius.get<double>() < 0) throw std::invalid_argument("Choose a uniform numeric radius");
    const double r = std::min({ radius.get<double>(), w / 2, h / 2 }), a = r * k;
    o.put('M', { r, 0 });
    o.put('L', { w - r, 0 });
    if (r) o.put('C', { w - r + a, 0, w, r - a, w, r });
    o.put('L', { w, h - r });
    if (r) o.put('C', { w, h - r + a, w - r + a, h, w - r, h });
    o.put('L', { r, h });
    if (r) o.put('C', { r - a, h, 0, h - r + a, 0, h - r });
    o.put('L', { 0, r });
    if (r) o.put('C', { 0, r - a, r - a, 0, r, 0 });
}
// (only solid fills and strokes: other paint has coordinates of its own that would stop following the layer)
inline void requireSolidPaint(const json& layer)
{
    const auto effects = layer.value("effects", json::array());
    if (!effects.is_array()) throw std::invalid_argument("Choose ordinary solid paint");
    for (const auto& fx : effects) {
        if (!isPaintEffect(fx)) throw std::invalid_argument("Apply rotation only to paths with solid fills and strokes");
        rejectKeys(fx, { "linear", "radial", "conic", "field", "image", "fn" }, "Keep paint coordinates linked to the layer rotation");
    }
}
// (rotates every anchor and control about (cx, cy) by the angle's cosine and sine)
inline void rotatePoints(std::vector<PathSegment>& segments, double cs, double sn, double cx, double cy)
{
    for (auto& seg : segments)
        for (int i = 0; i < pathCoordinateCount(seg); i += 2) {
            const double x = seg.p[i] - cx, y = seg.p[i + 1] - cy, rx = cx + cs * x - sn * y, ry = cy + sn * x + cs * y;
            if (!std::isfinite((float)rx) || !std::isfinite((float)ry)) throw std::invalid_argument("Rotated coordinates are out of range");
            seg.p[i] = (float)rx;
            seg.p[i + 1] = (float)ry;
        }
}
}   // namespace edit_detail
inline json pathClosure(const json& layer, bool close)
{
    using namespace edit_detail;
    requireEditablePath(layer);
    rejectKeys(layer, { "dExpr", "pathExpr", "shapeExpr", "ops" }, "Apply procedural geometry before changing closure");
    auto segments = parsePath(layer["d"]);
    const bool closed = singleContourClosed(segments);
    if (close == closed) return layer;
    if (close) {
        PathSegment end;
        end.cmd = 'Z';
        segments.push_back(end);
    } else openContour(segments);
    json out = layer;
    out["d"] = writePath(segments);
    return out;
}
inline json reversePathLayer(const json& layer)
{
    using namespace edit_detail;
    requireEditablePath(layer);
    rejectKeys(layer, { "dExpr", "pathExpr", "shapeExpr", "ops" }, "Apply procedural geometry before reversing the path");
    json out = layer;
    out["d"] = writePath(reversePath(parsePath(layer["d"])));
    return out;
}
// Ordinary primitives become a compact editable cubic outline in the same design box.
inline json shapeToPath(const json& layer)
{
    using namespace edit_detail;
    if (!layer.is_object()) throw std::invalid_argument("Choose a rectangle or ellipse");
    const auto shape = layer.value("shape", std::string());
    if (shape != "rect" && shape != "ellipse") throw std::invalid_argument("Choose a rectangle or ellipse");
    rejectKeys(layer, { "boxExpr", "frame", "shapeExpr", "radiusExpr", "corner", "edge", "ops", "pathExpr", "dExpr", "transform" }, "Apply bound geometry and corner modifiers separately");
    const auto box = layer.value("box", json());
    requireFiniteBox(box, "Choose a numeric design box", "Choose a finite design box");
    const double w = box[2], h = box[3];
    if (w <= 0 || h <= 0 || w > 1e7 || h > 1e7) throw std::invalid_argument("Choose a positive finite shape size");
    Outline outline;
    const double k = 4.0 / 3 * std::tan(std::acos(-1.0) / 8);
    if (shape == "ellipse") ellipseOutline(outline, w, h, k);
    else rectOutline(outline, layer, w, h, k);
    auto& path = outline.path;
    if (path.size() > 1 && path.back().cmd == 'L' && path.back().p[0] == path.front().p[0] && path.back().p[1] == path.front().p[1])
        path.pop_back();   // Z closes straight edges without another anchor.
    outline.put('Z', {});
    json out = layer;
    out["shape"] = "path";
    out["d"] = writePath(path);
    out.erase("radius");
    return out;
}
// Apply a numeric layer rotation to path anchors and controls, retaining its design box.
inline json applyPathRotation(const json& layer)
{
    using namespace edit_detail;
    requireEditablePath(layer);
    rejectKeys(layer, { "boxExpr", "frame", "shapeExpr", "dExpr", "pathExpr", "rotateExpr", "transform", "ops", "clip", "edge", "scale", "scaleX", "scaleY", "skew", "skewX", "skewY" },
               "Apply bound geometry and other transforms separately");
    const auto box = layer.value("box", json());
    requireFiniteBox(box, "Choose a path with a numeric box", "Choose a path with a finite numeric box");
    const auto angle = layer.value("rotate", json(0));
    if (!isFiniteNumber(angle)) throw std::invalid_argument("Choose a numeric rotation");
    requireSolidPaint(layer);
    if (angle.get<double>() == 0) return layer;
    const double a = std::remainder(angle.get<double>(), 360.0) * std::acos(-1.0) / 180, cs = std::cos(a), sn = std::sin(a), cx = box[2].get<double>() / 2, cy = box[3].get<double>() / 2;
    auto segments = parsePath(layer["d"]);
    if (segments.empty()) throw std::invalid_argument("Choose a nonempty path");
    rotatePoints(segments, cs, sn, cx, cy);
    json out = layer;
    out["d"] = writePath(segments);
    out.erase("rotate");
    return out;
}
// Rotation is a layer operation; replacing its expression must not leave an overriding alias behind.
inline json layerRotation(const json& layer, const json& angle)
{
    if (!layer.is_object() || (!layer.contains("shape") && !layer.contains("pathExpr") && !layer.contains("svg"))) throw std::invalid_argument("Choose a shape or static SVG layer");
    if (angle.is_number()) {
        if (!std::isfinite(angle.get<double>())) throw std::invalid_argument("Rotation must be finite");
    } else if (!angle.is_string() || angle.get_ref<const std::string&>().find_first_not_of(" \t\r\n") == std::string::npos) throw std::invalid_argument("Rotation takes a number or expression");
    json out = layer;
    out.erase("rotateExpr");
    out["rotate"] = angle;
    return out;
}
// Structured property edits preserve all surrounding bindings and inheritance.
inline json layerOpacity(const json& layer, const json& opacity)
{
    if (!layer.is_object()) throw std::invalid_argument("Choose a layer");
    json out = layer;
    if (opacity.is_number()) {
        const double value = opacity.get<double>();
        if (!std::isfinite(value) || value < 0 || value > 1) throw std::invalid_argument("Opacity must be between zero and one");
        out.erase("opacityExpr");
        out["opacity"] = opacity;
    } else {
        if (!opacity.is_string() || opacity.get_ref<const std::string&>().find_first_not_of(" \t\r\n") == std::string::npos) throw std::invalid_argument("Opacity takes a number or expression");
        out.erase("opacity");
        out["opacityExpr"] = opacity;
    }
    return out;
}
inline json property(const json& document, const std::string& path, const json& value)
{
    const json::json_pointer at(path);
    if (path.empty() || !document.contains(at)) throw std::invalid_argument("No such property");
    if (value.is_number_float() && !std::isfinite(value.get<double>())) throw std::invalid_argument("A number must be finite");
    json out = document;
    out[at] = value;
    return out;
}
// Repeated layouts can be constructed from one authored item through the authoring tool.
inline json resizeList(const json& document, const std::string& path, size_t count)
{
    if (count > 8192) throw std::invalid_argument("A repeated list is limited to 8192 items");
    const json::json_pointer at(path);
    if (!document.contains(at) || !document[at].is_array()) throw std::invalid_argument("Choose a list");
    json out = document;
    auto& list = out[at];
    const json seed = list.empty() ? json(0) : list.back();
    while (list.size() > count) list.erase(list.end() - 1);
    while (list.size() < count) list.push_back(seed);
    return out;
}
inline json insertProperty(const json& document, const std::string& path, const std::string& key, const json& value)
{
    const json::json_pointer at(path);
    if (!document.contains(at)) throw std::invalid_argument("No such group");
    json out = document;
    json& group = out[at];
    if (group.is_array()) group.push_back(value);
    else if (group.is_object()) {
        if (key.empty() || group.contains(key)) throw std::invalid_argument("Choose a new property name");
        group[key] = value;
    } else throw std::invalid_argument("Choose a group or list");
    return out;
}
inline json removeProperty(const json& document, const std::string& path)
{
    const json::json_pointer at(path);
    if (path.empty() || !document.contains(at)) throw std::invalid_argument("No such property");
    json out = document;
    const std::string key = at.back();
    json& parent = out[at.parent_pointer()];
    if (parent.is_array()) parent.erase(static_cast<size_t>(std::stoull(key)));
    else parent.erase(key);
    return out;
}
namespace edit_detail {
// (the primitives drawn as an open stroked path rather than a filled shape)
inline bool isOpenPrimitive(const std::string& kind) { return kind == "line" || kind == "path" || kind == "pen"; }
// (an angle wrapped into [0, 360))
inline double wrapDegrees(double degrees) { return std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0); }
// The effect a linear paint edit changes: the chosen fill or stroke, else the first fill, appended when there is none.
inline size_t paintEffectIndex(json& effects, int effect)
{
    size_t at = effects.size();
    if (effect < -1 || (effect >= 0 && (effect >= (int)effects.size() || !isPaintEffect(effects[(size_t)effect])))) throw std::invalid_argument("Choose a fill or stroke effect");
    if (effect >= 0) at = (size_t)effect;
    else
        for (size_t i = 0; i < effects.size(); ++i)
            if (effects[i].is_object() && effects[i].value("type", std::string()) == "fill") {
                at = i;
                break;
            }
    if (at == effects.size()) effects.push_back({ { "type", "fill" }, { "color", "#8a8d96" } });
    return at;
}
// (stops whose first and last entries carry a colour)
inline bool isStopRamp(const json& s) { return s.is_array() && s.size() >= 2 && s.front().is_array() && s.front().size() >= 2 && s.back().is_array() && s.back().size() >= 2; }
// The ramp a new linear paint starts from: the paint's last existing gradient, else its colour to a light grey
// (or to itself, for a transparency ramp).
inline json existingStops(const json& fill, bool transparency)
{
    json first = fill.value("color", json("#8a8d96")), last = transparency ? first : json("#e6e6e6");
    json stops = json::array();
    for (const char* type : { "linear", "radial", "conic" })
        if (fill.contains(type) && fill[type].is_object()) {
            if (fill[type].contains("fn")) throw std::invalid_argument("Edit a generated gradient through its function");
            const auto& s = fill[type].value("stops", json::array());
            if (isStopRamp(s)) {
                stops = s;
                first = s.front()[1];
                last = s.back()[1];
            }
        }
    if (stops.empty()) stops = json::array({ json::array({ 0, first }), json::array({ 1, last }) });
    return stops;
}
// (each stop's opacity fades from opaque at offset 0 to clear at offset 1)
inline void fadeStops(json& stops)
{
    for (auto& s : stops) {
        if (!s.is_array() || s.size() < 2 || !s[0].is_number()) throw std::invalid_argument("Transparency requires numeric gradient stops");
        if (s.size() < 3) s.push_back(1.0);
        if (!s[2].is_number()) throw std::invalid_argument("A bound stop opacity must be edited through its binding");
        s[2] = 1.0 - std::clamp(s[0].get<double>(), 0.0, 1.0);
    }
}
// (the paint becomes this linear gradient alone, keeping the linear gradient's other settings)
inline void setLinear(json& fill, double angle, const json& stops)
{
    json linear = fill.value("linear", json::object());
    if (!linear.is_object()) throw std::invalid_argument("Choose a valid gradient");
    if (linear.contains("angle") && !linear["angle"].is_number()) throw std::invalid_argument("A bound gradient angle must be edited through its binding");
    if (linear.contains("fn")) throw std::invalid_argument("Edit a generated gradient through its function");
    linear["angle"] = wrapDegrees(angle);
    linear["stops"] = stops;
    fill.erase("color");
    fill.erase("radial");
    fill.erase("conic");
    fill["linear"] = linear;
}
}   // namespace edit_detail
inline json primitive(const std::string& kind, const std::string& name, const json& box)
{
    using namespace edit_detail;
    requireFiniteBox(box, "A primitive needs a four-number box", "Primitive coordinates must be finite numbers");
    json l = { { "name", name }, { "box", box } };
    if (kind == "rectangle" || kind == "rounded_rectangle") {
        l["shape"] = "rect";
        if (kind == "rounded_rectangle") l["radius"] = std::min(box[2].get<double>(), box[3].get<double>()) * .15;
    } else if (kind == "ellipse") l["shape"] = "ellipse";
    else if (kind == "triangle") {
        l["shape"] = "path";
        const double w = box[2], h = box[3];
        l["d"] = "M" + std::to_string(w / 2) + " 0 L" + std::to_string(w) + " " + std::to_string(h) + " L0 " + std::to_string(h) + " Z";
    } else if (isOpenPrimitive(kind)) {
        l["shape"] = "path";
        l["d"] = "";
    } else throw std::invalid_argument("Unknown Ooidget primitive: " + kind);
    l["effects"] = isOpenPrimitive(kind) ? json::array({ { { "type", "stroke" }, { "color", "#8a8d96" }, { "width", 1.5 }, { "position", "center" } } }) :
                                           json::array({ { { "type", "fill" }, { "color", "#8a8d96" } } });
    return l;
}
inline json linearPaint(json layer, double angle, bool transparency = false, int effect = -1)
{
    using namespace edit_detail;
    if (!layer.is_object() || !std::isfinite(angle)) throw std::invalid_argument("A gradient needs a layer and a finite angle");
    if (!layer.contains("effects")) layer["effects"] = json::array();
    if (!layer["effects"].is_array()) throw std::invalid_argument("Layer effects must be an array");
    auto& effects = layer["effects"];
    const size_t at = paintEffectIndex(effects, effect);
    json& fill = effects[at];
    json stops = existingStops(fill, transparency);
    if (transparency) fadeStops(stops);
    setLinear(fill, angle, stops);
    return layer;
}
// Compatibility operation: the first fill, creating one when needed.
inline json linearFill(json layer, double angle, bool transparency = false) { return linearPaint(std::move(layer), angle, transparency); }
// Edit one selected fill/stroke, or the first gradient fill when no effect is supplied.

// Symbolic stop positions/angles are deliberately preserved by rejecting the edit.
namespace edit_detail {
// (numeric stop offsets ascending within [0, 1]; one message for a bound offset, one for a misplaced one)
inline void requireOrderedStops(const json& stops, const char* boundMessage, const char* orderMessage)
{
    double previous = -1;
    for (const auto& stop : stops) {
        if (!stop.is_array() || stop.size() < 2 || !stop[0].is_number()) throw std::invalid_argument(boundMessage);
        const double offset = stop[0].get<double>();
        if (!std::isfinite(offset) || offset < previous || offset < 0 || offset > 1) throw std::invalid_argument(orderMessage);
        previous = offset;
    }
}
// (turns a linear gradient's angle or a conic's start by degrees)
inline void rotateGradient(json& gradient, const char* kind, double degrees)
{
    if (std::string(kind) == "radial") throw std::invalid_argument("A radial fill has no direction angle");
    const char* angleKey = std::string(kind) == "conic" ? "from" : "angle";
    const json angle = gradient.value(angleKey, json(0));
    if (!isFiniteNumber(angle) || !std::isfinite(degrees)) throw std::invalid_argument("A bound gradient angle must be edited through its binding");
    const double sum = angle.get<double>() + degrees;
    if (!std::isfinite(sum)) throw std::invalid_argument("The rotated angle must be finite");
    gradient[angleKey] = wrapDegrees(sum);
}
// (mirrors the ramp: the stops in reverse order at mirrored offsets)
inline void reverseGradient(json& gradient)
{
    if (gradient.contains("fn")) throw std::invalid_argument("Reverse a generated gradient through its function");
    if (!gradient.contains("stops") || !gradient["stops"].is_array() || gradient["stops"].size() < 2) throw std::invalid_argument("A gradient needs at least two stops");
    auto& stops = gradient["stops"];
    requireOrderedStops(stops, "Bound gradient stop positions must be edited through their bindings", "Gradient stops must be ordered between zero and one");
    std::reverse(stops.begin(), stops.end());
    for (auto& stop : stops) stop[0] = 1.0 - stop[0].get<double>();
}
// (the paints a gradient edit may change: any fill, and a stroke only when chosen explicitly)
inline bool isGradientTarget(const json& fx, int effect) { return fx.is_object() && (fx.value("type", std::string()) == "fill" || (effect >= 0 && fx.value("type", std::string()) == "stroke")); }
// Edits the paint's first gradient; false when it has none.
inline bool editFirstGradient(json& fx, const std::string& action, double degrees)
{
    for (const char* kind : { "linear", "radial", "conic" }) {
        if (!fx.contains(kind) || !fx[kind].is_object()) continue;
        json& gradient = fx[kind];
        if (action == "rotate") rotateGradient(gradient, kind, degrees);
        else reverseGradient(gradient);
        return true;
    }
    return false;
}
// (the copy goes right after the original and becomes the selection)
inline void duplicateStop(json& stops, size_t& index)
{
    if (stops.size() >= 8192) throw std::invalid_argument("A gradient is limited to 8192 stops");
    const json copy = stops[index];
    stops.insert(stops.begin() + index + 1, copy);
    ++index;
}
inline void removeStop(json& stops, size_t& index)
{
    if (stops.size() <= 2) throw std::invalid_argument("Keep at least two gradient stops");
    stops.erase(stops.begin() + index);
    index = std::min(index, stops.size() - 1);
}
// (a moved stop is reinserted after the stops at or before its new offset, keeping the ramp ordered)
inline void positionStop(json& stops, size_t& index, double value)
{
    if (!std::isfinite(value) || value < 0 || value > 1) throw std::invalid_argument("Position must be between zero and one");
    requireOrderedStops(stops, "Bound stop positions must be edited through their bindings", "Stops must be ordered between zero and one");
    if (stops[index][0].get<double>() != value) {
        json moved = stops[index];
        moved[0] = value;
        stops.erase(stops.begin() + index);
        index = 0;
        while (index < stops.size() && stops[index][0].get<double>() <= value) ++index;
        stops.insert(stops.begin() + index, moved);
    }
}
inline void stopAlpha(json& stop, double value)
{
    if (!std::isfinite(value) || value < 0 || value > 1) throw std::invalid_argument("Opacity must be between zero and one");
    if (stop.size() > 2 && !stop[2].is_number()) throw std::invalid_argument("Bound stop opacity must be edited through its binding");
    if (stop.size() < 3) stop.push_back(value);
    else stop[2] = value;
}
}   // namespace edit_detail
inline json gradientEdit(json layer, const std::string& action, double degrees = 90, int effect = -1)
{
    using namespace edit_detail;
    if (!layer.is_object() || !layer.contains("effects") || !layer["effects"].is_array()) throw std::invalid_argument("Choose a gradient fill or stroke");
    if (action != "reverse" && action != "rotate") throw std::invalid_argument("Choose reverse or rotate");
    if (effect < -1 || effect >= (int)layer["effects"].size()) throw std::invalid_argument("Choose a fill or stroke effect");
    for (size_t i = 0; i < layer["effects"].size(); ++i) {
        auto& fx = layer["effects"][i];
        if (effect >= 0 && i != (size_t)effect) continue;
        if (isGradientTarget(fx, effect) && editFirstGradient(fx, action, degrees)) return layer;
    }
    throw std::invalid_argument("Choose a gradient fill or stroke");
}
// A stop editor operates on one explicit gradient, returning its new selection.
// Duplicating a stop at its original offset preserves the ramp, including bindings.
inline json gradientStopEdit(json gradient, const std::string& action, size_t index, double value = 0)
{
    using namespace edit_detail;
    if (!gradient.is_object() || !gradient.contains("stops") || !gradient["stops"].is_array() || gradient["stops"].size() < 2) throw std::invalid_argument("Choose a gradient with at least two stops");
    auto& stops = gradient["stops"];
    if (index >= stops.size() || !stops[index].is_array() || stops[index].size() < 2) throw std::invalid_argument("Choose a gradient stop");
    if (action == "duplicate") duplicateStop(stops, index);
    else if (action == "remove") removeStop(stops, index);
    else if (action == "position") positionStop(stops, index, value);
    else if (action == "alpha") stopAlpha(stops[index], value);
    else throw std::invalid_argument("Choose duplicate, remove, position or alpha");
    return { { "gradient", gradient }, { "index", index } };
}
inline json layout(json widget, const std::string& kind, const json& gap = 8, const json& pad = 8)
{
    if (!widget.is_object()) throw std::invalid_argument("Layout requires a widget");
    if (kind != "free" && kind != "row" && kind != "column" && kind != "grid") throw std::invalid_argument("Unknown layout kind");
    if (kind == "free") widget.erase("layout");
    else {
        json l = { { "gap", gap }, { "pad", pad } };
        if (kind == "grid") l["grid"] = { { "columns", { "1fr", "1fr" } }, { "rows", { "1fr" } } };
        else l["dir"] = kind;
        widget["layout"] = l;
    }
    if (widget.contains("children") && widget["children"].is_array())
        for (auto& c : widget["children"]) {
            if (!c.is_object()) continue;
            if (kind != "grid") c.erase("cell");
            if (kind != "free") {
                c.erase("x");
                c.erase("y");
            }
        }
    return widget;
}
namespace edit_detail {
inline void translateBox(json& b, double dx, double dy)
{
    if (!b.is_array() || b.size() != 4 || !b[0].is_number() || !b[1].is_number()) throw std::invalid_argument("An expression-positioned box cannot be aligned directly");
    b[0] = b[0].get<double>() + dx;
    b[1] = b[1].get<double>() + dy;
}
// (a far-edge anchor moves opposite to its near edge; a frame anchored on neither edge gains the near one)
inline void translateFrame(json& f, double dx, double dy)
{
    if (!f.is_object()) throw std::invalid_argument("A frame expression cannot be aligned directly");
    for (const char* k : { "l", "r", "t", "b" })
        if (f.contains(k) && !f[k].is_number()) throw std::invalid_argument("An anchored expression cannot be aligned directly");
    if (f.contains("l")) f["l"] = f["l"].get<double>() + dx;
    if (f.contains("r")) f["r"] = f["r"].get<double>() - dx;
    if (!f.contains("l") && !f.contains("r")) f["l"] = dx;
    if (f.contains("t")) f["t"] = f["t"].get<double>() + dy;
    if (f.contains("b")) f["b"] = f["b"].get<double>() - dy;
    if (!f.contains("t") && !f.contains("b")) f["t"] = dy;
}
inline void translatePosition(json& layer, double dx, double dy)
{
    for (const char* k : { "x", "y" })
        if (layer.contains(k) && !layer[k].is_number()) throw std::invalid_argument("An expression position cannot be aligned directly");
    layer["x"] = layer.value("x", 0.0) + dx;
    layer["y"] = layer.value("y", 0.0) + dy;
}
// (equal gaps between boxes ordered along the axis, the first and last staying in place)
inline void distributeBoxes(json& boxes, int axis)
{
    if (boxes.size() < 3) throw std::invalid_argument("Distribution needs at least three objects");
    std::vector<size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return boxes[a][axis].get<double>() < boxes[b][axis].get<double>(); });
    double total = 0;
    for (const auto& b : boxes) total += b[axis + 2].get<double>();
    const double start = boxes[order.front()][axis], end = boxes[order.back()][axis].get<double>() + boxes[order.back()][axis + 2].get<double>();
    const double gap = (end - start - total) / (boxes.size() - 1);
    double p = start;
    for (size_t i : order) {
        boxes[i][axis] = p;
        p += boxes[i][axis + 2].get<double>() + gap;
    }
}
// (each box against the bounds' near edge, far edge or centre along the axis)
inline void alignToBounds(json& boxes, const std::string& mode, const json& bounds, int axis)
{
    if (mode != "left" && mode != "right" && mode != "top" && mode != "bottom" && mode != "center_x" && mode != "center_y") throw std::invalid_argument("Unknown alignment mode");
    const double start = bounds[axis], span = bounds[axis + 2];
    for (auto& b : boxes)
        b[axis] = mode == "right" || mode == "bottom" ? start + span - b[axis + 2].get<double>() : mode == "center_x" || mode == "center_y" ? start + (span - b[axis + 2].get<double>()) / 2 : start;
}
}   // namespace edit_detail
inline json translate(json layer, double dx, double dy)
{
    using namespace edit_detail;
    if (!layer.is_object() || !std::isfinite(dx) || !std::isfinite(dy)) throw std::invalid_argument("Translation needs a layer and finite deltas");
    if (layer.contains("box")) translateBox(layer["box"], dx, dy);
    else if (layer.contains("frame")) translateFrame(layer["frame"], dx, dy);
    else translatePosition(layer, dx, dy);
    return layer;
}
// Boxes in design units, in the caller's order. Distribution preserves the outer extents.
inline json alignBoxes(json boxes, const std::string& mode, const json& bounds)
{
    using namespace edit_detail;
    if (!boxes.is_array() || boxes.empty() || !bounds.is_array() || bounds.size() != 4) throw std::invalid_argument("Alignment needs boxes and bounds");
    const bool distribute = mode == "distribute_x" || mode == "distribute_y";
    const int axis = mode == "top" || mode == "bottom" || mode == "center_y" || mode == "distribute_y" ? 1 : 0;
    for (const auto& b : boxes) requireFiniteBox(b, "Alignment requires four-number boxes", "Alignment coordinates must be finite");
    if (distribute) distributeBoxes(boxes, axis);
    else alignToBounds(boxes, mode, bounds, axis);
    return boxes;
}
}   // namespace ooidget_ui::authoring
