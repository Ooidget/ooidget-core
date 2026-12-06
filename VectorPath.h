#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <nlohmann/json.hpp>

namespace ooidget::vector_path {
struct Point { double x = 0, y = 0; };
struct Sample { Point position, derivative; };
struct Cubic { std::array<Point, 4> points{}; };

// Prepared geometry contains no strings, JSON or heap ownership. Prepare on a
// control thread; evaluate is bounded and allocation-free. This is an explicit
// cubic model, not another tool's proprietary bend-scalar interpretation.
class PreparedPath {
    std::array<Cubic, 64> segments_{};
    size_t count_ = 0;
    bool closed_ = false;

    // a model node: its point, and its in and out tangents relative to it
    struct Node { Point p, in, out; };
    // what is wrong with the model's version, closure or node count; null when nothing is
    static const char* modelError(const nlohmann::json& model)
    {
        if (!model.is_object() || !model.contains("version") || !model["version"].is_number_integer() || model["version"] != 1) return "Unsupported vector path model version";
        if (!model.contains("closed") || !model["closed"].is_boolean()) return "Path closure must be boolean";
        if (!model.contains("nodes") || !model["nodes"].is_array() || model["nodes"].size() < 2 || model["nodes"].size() > 64) return "Path requires 2 to 64 nodes";
        return nullptr;
    }
    // a node's number member key into value: false unless it is a finite number within +-limit
    static bool number(const nlohmann::json& node, const char* key, double limit, double& value)
    {
        if (!node.contains(key) || !node[key].is_number()) return false;
        value = node[key].get<double>();
        return std::isfinite(value) && std::abs(value) <= limit;
    }
    // what is wrong with a model node's ID (missing, invalid or already in ids), or null, the ID then in ids
    static const char* nodeIdError(const nlohmann::json& source, std::set<std::string>& ids)
    {
        if (!source.is_object() || !source.contains("id") || !source["id"].is_string()) return "Missing path node ID";
        const auto id = source["id"].get<std::string>();
        if (id.empty() || id.size() > 64 || !ids.insert(id).second) return "Invalid or duplicate path node ID";
        return nullptr;
    }
    // a model node's point (0..1, not negative) and tangents (within +-2) into node: false when one is invalid
    static bool readNode(const nlohmann::json& source, Node& node)
    {
        return number(source, "x", 1, node.p.x) && number(source, "y", 1, node.p.y) && !(node.p.x < 0) && !(node.p.y < 0) && number(source, "inX", 2, node.in.x) &&
               number(source, "inY", 2, node.in.y) && number(source, "outX", 2, node.out.x) && number(source, "outY", 2, node.out.y);
    }

public:
    size_t segmentCount() const noexcept { return count_; }
    bool closed() const noexcept { return closed_; }
    static std::optional<PreparedPath> prepare(const nlohmann::json& model, std::string* error = nullptr)
    {
        const auto fail = [&](const char* reason) -> std::optional<PreparedPath> {
            if (error) *error = reason;
            return std::nullopt;
        };
        if (error) error->clear();
        if (const char* reason = modelError(model)) return fail(reason);
        std::array<Node, 64> nodes{};
        std::set<std::string> ids;
        size_t index = 0;
        for (const auto& source : model["nodes"]) {
            if (const char* reason = nodeIdError(source, ids)) return fail(reason);
            if (!readNode(source, nodes[index++])) return fail("Invalid path coordinate or tangent");
        }
        PreparedPath result;
        result.closed_ = model["closed"].get<bool>();
        result.count_ = index - (result.closed_ ? 0 : 1);
        for (size_t i = 0; i < result.count_; ++i) {
            const auto& a = nodes[i];
            const auto& b = nodes[(i + 1) % index];
            result.segments_[i].points = { a.p, Point{ a.p.x + a.out.x, a.p.y + a.out.y }, Point{ b.p.x + b.in.x, b.p.y + b.in.y }, b.p };
        }
        return result;
    }

    // Explicit equal-duration-per-segment traversal, clamped position [0,1].
    // Hosts own looping/rate/direction and may add another timing policy. No
    // constant-speed, bandlimiting or other-product playback equivalence is implied.
    std::optional<Sample> evaluate(double position) const noexcept
    {
        if (!count_ || !std::isfinite(position)) return std::nullopt;
        const double scaled = std::clamp(position, 0.0, 1.0) * count_;
        const size_t i = std::min(count_ - 1, static_cast<size_t>(scaled));
        const double t = scaled - i, u = 1 - t;
        const auto& p = segments_[i].points;
        const auto lerp = [](Point a, Point b, double v) { return Point{ a.x + (b.x - a.x) * v, a.y + (b.y - a.y) * v }; };
        const auto a = lerp(p[0], p[1], t), b = lerp(p[1], p[2], t), c = lerp(p[2], p[3], t);
        const auto d = lerp(a, b, t), e = lerp(b, c, t);
        Sample sample;
        sample.position = lerp(d, e, t);
        const double factor = 3 * count_;
        sample.derivative = { factor * (u * u * (p[1].x - p[0].x) + 2 * u * t * (p[2].x - p[1].x) + t * t * (p[3].x - p[2].x)),
                              factor * (u * u * (p[1].y - p[0].y) + 2 * u * t * (p[2].y - p[1].y) + t * t * (p[3].y - p[2].y)) };
        return sample;
    }
};
}   // namespace ooidget::vector_path
