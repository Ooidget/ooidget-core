#pragma once
#include "DrawList.h"
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace ooidget::diagnostics {
// Explicit, off-hot-path structural inventory. No clocks, renderer, cache or
// platform dependencies; no fields added to Frame/DrawNode/Core. Op counts are
// evaluated logical work, NOT draw calls, durations or an FPS prediction.
struct InventoryOptions {
    const nlohmann::json* identities = nullptr;   // Core::nodes(), keyed by path
    const nlohmann::json* rendererCoverage = nullptr;   // actual renderer evidence
    double deviceScale = 0;   // unknown unless supplied; not inferred from zoom
    size_t maxNodes = 100000, maxDepth = 256, maxOperations = 1000000, maxEffects = 1000000;
};

namespace inventory_detail {
using json = nlohmann::json;
struct Work {
    uint64_t nodes = 0, ops = 0, effects = 0, hostUnknown = 0, svgUnknown = 0, keepSegments = 0, liveSegments = 0, textCodeUnits = 0, positionedGlyphs = 0, invalidBounds = 0,
             unavailableOperations = 0, shapeCoordinateScalars = 0, shapeVertices = 0, shapeContourBreaks = 0, oddShapeOutlines = 0, openShapeOperations = 0, closedShapeOperations = 0;
    double area = 0;
    std::map<std::string, uint64_t> kinds, effectKinds, boundaries;
    void add(const Work& w)
    {
        nodes += w.nodes;
        ops += w.ops;
        effects += w.effects;
        hostUnknown += w.hostUnknown;
        svgUnknown += w.svgUnknown;
        keepSegments += w.keepSegments;
        liveSegments += w.liveSegments;
        textCodeUnits += w.textCodeUnits;
        positionedGlyphs += w.positionedGlyphs;
        invalidBounds += w.invalidBounds;
        unavailableOperations += w.unavailableOperations;
        area += w.area;
        shapeCoordinateScalars += w.shapeCoordinateScalars;
        shapeVertices += w.shapeVertices;
        shapeContourBreaks += w.shapeContourBreaks;
        oddShapeOutlines += w.oddShapeOutlines;
        openShapeOperations += w.openShapeOperations;
        closedShapeOperations += w.closedShapeOperations;
        for (const auto& [k, v] : w.kinds) kinds[k] += v;
        for (const auto& [k, v] : w.effectKinds) effectKinds[k] += v;
        for (const auto& [k, v] : w.boundaries) boundaries[k] += v;
    }
    json report(double scale) const
    {
        return { { "evaluatedNodes", nodes },
                 { "operations", ops },
                 { "operationsByKind", kinds },
                 { "effects", effects },
                 { "effectsByKind", effectKinds },
                 { "compositingBoundaries", boundaries },
                 { "hostPainterUnknownContributions", hostUnknown },
                 { "svgContentsUnknownContributions", svgUnknown },
                 { "cacheEligibleSegments", keepSegments },
                 { "liveSegments", liveSegments },
                 { "textCodeUnits", textCodeUnits },
                 { "positionedGlyphs", positionedGlyphs },
                 { "shapeCoordinateScalars", shapeCoordinateScalars },
                 { "shapeVertices", shapeVertices },
                 { "shapeContourBreaks", shapeContourBreaks },
                 { "oddShapeOutlines", oddShapeOutlines },
                 { "openShapeOperations", openShapeOperations },
                 { "closedShapeOperations", closedShapeOperations },
                 { "sumLeafOpBoxAreaCanvasUnitsSquared", area },
                 { "invalidBounds", invalidBounds },
                 { "unavailableSegmentOperations", unavailableOperations },
                 { "sumLeafOpBoxAreaPixelsSquared", scale > 0 ? json(area * scale * scale) : json(nullptr) } };
    }
};
struct Aggregate {
    Work work;
    size_t instances = 0;
    json definition, variant;
};
struct Walker {
    const InventoryOptions& options;
    json rows = json::array();
    std::map<std::string, Aggregate> definitions;
    std::set<const DrawNode*> active;
    std::map<std::string, size_t> paths;
    size_t unknownDefinitions = 0, operationBudgetUsed = 0, effectBudgetUsed = 0;
    std::pair<json, json> identity(const DrawNode& n, const std::string& fallback) const
    {
        json definition = fallback.empty() ? json(nullptr) : json(fallback), variant = nullptr;
        if (options.identities && options.identities->is_object()) {
            const auto it = options.identities->find(n.path);
            if (it != options.identities->end() && it->is_object()) {
                if (it->contains("use") && (*it)["use"].is_string()) definition = (*it)["use"];
                if (it->contains("visualVariant") && (*it)["visualVariant"].is_string()) variant = (*it)["visualVariant"];
            }
        }
        return { definition, variant };
    }
    // the renderer's coverage of a node, as the host supplied it by path; null when unknown
    json coverageOf(const DrawNode& n) const
    {
        json coverage = nullptr;
        if (options.rendererCoverage && options.rendererCoverage->is_object()) {
            const auto it = options.rendererCoverage->find(n.path);
            if (it != options.rendererCoverage->end()) coverage = *it;
        }
        return coverage;
    }
    // the compositing boundaries a node itself makes
    static void instanceBoundaries(const DrawNode& n, Work& own)
    {
        if (n.isolated) ++own.boundaries["isolatedInstance"];
        if (n.blend) ++own.boundaries["instanceBlend"];
        if (n.kidsGroup) ++own.boundaries["clippedChildrenGroup"];
        if (n.opacity < 1) ++own.boundaries["instanceOpacity"];
    }
    // a component a group op uses, walked after its node's own ops
    struct Nested {
        const DrawNode* node;
        std::string component;
    };
    // a shape op's stored geometry and effects
    void shapeWork(const ShapeOp& shape, Work& own)
    {
        // Stored outline geometry, not tessellated GPU work. Odd
        // outlines have no inferred vertex count; expose them.
        own.shapeCoordinateScalars += shape.outline.size();
        if (shape.outline.size() % 2) ++own.oddShapeOutlines;
        else own.shapeVertices += shape.outline.size() / 2;
        own.shapeContourBreaks += shape.contours.size();
        if (shape.closed) ++own.closedShapeOperations;
        else ++own.openShapeOperations;
        if (shape.effects.is_array())
            for (const auto& effect : shape.effects) {
                if (effectBudgetUsed >= options.maxEffects) throw std::length_error("Render inventory effect bound exceeded");
                ++effectBudgetUsed;
                ++own.effects;
                const auto type = effect.is_object() ? effect.find("type") : effect.end();
                ++own.effectKinds[type != effect.end() && type->is_string() ? type->get<std::string>() : "unknown"];
            }
    }
    // an op's kind, its kind's own work counted (a group's used component kept in nested); null for an unknown op
    const char* opKind(const DrawOp& op, Work& own, std::vector<Nested>& nested)
    {
        if (const auto* s = std::get_if<ShapeOp>(&op.as)) {
            shapeWork(*s, own);
            return "shape";
        }
        if (const auto* text = std::get_if<TextOp>(&op.as)) {
            own.textCodeUnits += text->text.size();
            return "text";
        }
        if (const auto* runs = std::get_if<RunsOp>(&op.as)) {
            own.positionedGlyphs += runs->glyphs.size();
            return "runs";
        }
        if (std::holds_alternative<ImageOp>(op.as)) return "image";
        if (std::holds_alternative<SvgOp>(op.as)) {
            ++own.svgUnknown;
            return "svg";
        }
        if (std::holds_alternative<HostOp>(op.as)) {
            ++own.hostUnknown;
            return "host";
        }
        if (const auto* group = std::get_if<GroupOp>(&op.as)) {
            if (group->node) nested.push_back({ group->node.get(), group->component });
            return "groupUse";
        }
        return nullptr;
    }
    // one op's work, within the operation budget
    void opWork(const DrawOp& op, Work& own, std::vector<Nested>& nested)
    {
        if (operationBudgetUsed >= options.maxOperations) throw std::length_error("Render inventory operation bound exceeded");
        ++operationBudgetUsed;
        ++own.ops;
        if (op.blend) ++own.boundaries["layerBlend"];
        const char* kind = opKind(op, own, nested);
        ++own.kinds[kind ? kind : "unknown"];
        if (!std::holds_alternative<GroupOp>(op.as)) {
            if (std::isfinite(op.rect.w) && std::isfinite(op.rect.h)) own.area += std::max(0.f, op.rect.w) * double(std::max(0.f, op.rect.h));
            else ++own.invalidBounds;
        }
    }
    // a segment list's work: each segment's ops, or the count of those not available
    void segments(const DrawSegments& list, Work& own, std::vector<Nested>& nested)
    {
        for (const auto& segment : list) {
            if (segment.keep) ++own.keepSegments;
            else ++own.liveSegments;
            if (!segment.ops) {
                if (segment.count > options.maxOperations - operationBudgetUsed) throw std::length_error("Render inventory operation bound exceeded");
                operationBudgetUsed += segment.count;
                own.unavailableOperations += segment.count;
                continue;
            }
            for (const auto& op : *segment.ops) opWork(op, own, nested);
        }
    }
    // a node's instance counted in its definition's aggregate (by definition and variant), or as of unknown definition
    void tally(const json& definition, const json& variant, const Work& own)
    {
        if (definition.is_null()) ++unknownDefinitions;
        else {
            const std::string key = json::array({ definition, variant }).dump();
            auto& a = definitions[key];
            a.definition = definition;
            a.variant = variant;
            ++a.instances;
            a.work.add(own);
        }
    }
    // a node's row (rows[index], reserved before its descendants'), its own work and with its descendants'; that returned
    Work node(const DrawNode& n, json parent, size_t depth, const std::string& fallback = {})
    {
        if (rows.size() >= options.maxNodes || depth > options.maxDepth) throw std::length_error("Render inventory bound exceeded");
        if (!active.insert(&n).second) throw std::invalid_argument("Cyclic draw tree in render inventory");
        const size_t index = rows.size(), occurrence = paths[n.path]++;
        rows.push_back(json::object());
        Work own;
        own.nodes = 1;
        instanceBoundaries(n, own);
        std::vector<Nested> nested;
        if (n.body) segments(*n.body, own, nested);
        segments(n.text, own, nested);
        Work all = own;
        for (const auto& child : nested) all.add(node(*child.node, index, depth + 1, child.component));
        for (const auto& child : n.kids) all.add(node(child, index, depth + 1));
        const auto [definition, variant] = identity(n, fallback);
        rows[index] = { { "index", index },
                        { "path", n.path },
                        { "pathOccurrence", occurrence },
                        { "parentIndex", parent },
                        { "definition", definition },
                        { "visualVariant", variant },
                        { "exclusiveWork", own.report(options.deviceScale) },
                        { "inclusiveWork", all.report(options.deviceScale) },
                        { "cachePlan", { { "keep", n.keep }, { "keepable", n.keepable } } },
                        { "rendererCoverage", coverageOf(n) },
                        { "measuredCpuMs", nullptr },
                        { "measuredGpuMs", nullptr },
                        { "calibratedEstimateMs", nullptr },
                        { "actualAffectedPixels", nullptr } };
        tally(definition, variant, own);
        active.erase(&n);
        return all;
    }
};
}

inline nlohmann::json drawCostInventory(const Frame& frame, const InventoryOptions& options = {})
{
    using namespace inventory_detail;
    if (!std::isfinite(options.deviceScale) || options.deviceScale < 0) throw std::invalid_argument("Invalid inventory device scale");
    if ((options.identities && !options.identities->is_object()) || (options.rendererCoverage && !options.rendererCoverage->is_object()))
        throw std::invalid_argument("Inventory identities/coverage must be path-keyed objects");
    Walker walker{ options };
    Work total;
    for (const auto& root : frame.roots) total.add(walker.node(root, nullptr, 0));
    json definitions = json::array();
    for (const auto& [key, a] : walker.definitions)
        definitions.push_back({ { "definition", a.definition }, { "visualVariant", a.variant }, { "instances", a.instances }, { "summedExclusiveWork", a.work.report(options.deviceScale) } });
    return { { "schema", "ooidget.render-cost-inventory/1" },
             { "complete", true },
             { "scope", "Structural evaluated logical work, including cached descendants; not renderer submissions or timing." },
             { "areaScope", "Sum of leaf operation boxes, overlaps counted, blur/clip/occlusion not resolved; not actual affected pixels." },
             { "timingStatus", "unknown" },
             { "predictionStatus", "uncalibrated" },
             { "rendererCoverageStatus", options.rendererCoverage ? "host-supplied" : "unknown" },
             { "instances", std::move(walker.rows) },
             { "byDefinition", std::move(definitions) },
             { "unknownDefinitionInstances", walker.unknownDefinitions },
             { "totalWork", total.report(options.deviceScale) } };
}
}
