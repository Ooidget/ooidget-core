#include "DrawCostInventory.h"
#include "Core.h"
#include <fstream>
static unsigned checks = 0;
static void check(bool ok)
{
    ++checks;
    if (!ok) throw std::runtime_error("Inventory probe assertion failed");
}
#include <iostream>
#include <limits>
using namespace ooidget;
using namespace ooidget::diagnostics;
using json = nlohmann::json;
static DrawSegment segment(DrawOps ops, bool keep = false) { return { keep, false, 0, 0, ops.size(), std::make_shared<const DrawOps>(std::move(ops)) }; }
static DrawNode leaf(const std::string& path)
{
    DrawNode n;
    n.path = path;
    n.rect = { 0, 0, 20, 10 };
    ShapeOp shape;
    shape.outline = { 0, 0, 20, 0, 20, 10, 0, 10 };
    shape.effects = json::array({ { { "type", "fill" } }, { { "type", "stroke" } } });
    DrawOp a;
    a.rect = n.rect;
    a.as = shape;
    n.body = std::make_shared<const DrawSegments>(DrawSegments{ segment({ a }, true) });
    return n;
}

// the sample frame: an isolated, clipped root of two leaves, a layer use of a third and a host painter
static Frame sampleFrame()
{
    Frame frame;
    DrawNode root;
    root.path = "";
    root.isolated = true;
    root.kidsGroup = true;
    root.kids.push_back(leaf("a"));
    root.kids.push_back(leaf("b"));
    DrawOp group;
    group.as = GroupOp{ "dial", std::make_shared<DrawNode>(leaf("layerUse")) };
    DrawOp host;
    host.rect = { 0, 0, 5, 5 };
    host.as = HostOp{};
    root.body = std::make_shared<const DrawSegments>(DrawSegments{ segment({ group, host }) });
    frame.roots.push_back(root);
    return frame;
}

// the sample's inventory: its counts, exclusive work conserved in the inclusive, definitions, coverage and no timing
static void checkSampleReport(const json& report)
{
    check(report["instances"].size() == 4 && report["totalWork"]["evaluatedNodes"] == 4);
    check(report["totalWork"]["operations"] == 5 && report["totalWork"]["effects"] == 6);
    check(report["totalWork"]["shapeVertices"] == 12 && report["totalWork"]["shapeCoordinateScalars"] == 24);
    check(report["totalWork"]["closedShapeOperations"] == 3 && report["totalWork"]["openShapeOperations"] == 0);
    check(report["instances"][0]["exclusiveWork"]["shapeVertices"] == 0 && report["instances"][0]["inclusiveWork"]["shapeVertices"] == 12);
    uint64_t ownVertices = 0;
    for (const auto& row : report["instances"]) ownVertices += row["exclusiveWork"]["shapeVertices"].get<uint64_t>();
    check(ownVertices == report["totalWork"]["shapeVertices"].get<uint64_t>());
    uint64_t definitionVertices = 0;
    for (const auto& row : report["byDefinition"]) definitionVertices += row["summedExclusiveWork"]["shapeVertices"].get<uint64_t>();
    check(definitionVertices == 12);
    check(report["totalWork"]["sumLeafOpBoxAreaCanvasUnitsSquared"] == 625);
    check(report["totalWork"]["sumLeafOpBoxAreaPixelsSquared"] == 2500);
    check(report["instances"][0]["exclusiveWork"]["operations"] == 2);
    check(report["instances"][0]["inclusiveWork"]["operations"] == 5);
    check(report["instances"][0]["inclusiveWork"]["hostPainterUnknownContributions"] == 1);
    check(report["instances"][1]["definition"] == "dial");   // GroupOp identity without Core map
    check(report["byDefinition"].size() == 2 && report["unknownDefinitionInstances"] == 1);
    uint64_t summed = 0;
    for (const auto& row : report["instances"]) summed += row["exclusiveWork"]["operations"].get<uint64_t>();
    check(summed == report["totalWork"]["operations"]);
    const auto& a = report["instances"][2];
    check(a["rendererCoverage"]["cacheHit"] == true);
    check(a["exclusiveWork"]["operations"] == 1);   // logical inventory stays structural when renderer covers it
    check(a["measuredCpuMs"].is_null() && a["measuredGpuMs"].is_null() && a["calibratedEstimateMs"].is_null());
}

// without options: unknown coverage and pixels; with too few nodes or a negative scale: refused
static void checkUnknownAndBounds(const Frame& frame, InventoryOptions& options)
{
    const auto unknown = drawCostInventory(frame);
    check(unknown["rendererCoverageStatus"] == "unknown");
    check(unknown["totalWork"]["sumLeafOpBoxAreaPixelsSquared"].is_null());
    options.maxNodes = 2;
    bool bounded = false;
    try {
        drawCostInventory(frame, options);
    } catch (const std::length_error&) {
        bounded = true;
    }
    check(bounded);
    options.maxNodes = 100;
    options.deviceScale = -1;
    bool invalid = false;
    try {
        drawCostInventory(frame, options);
    } catch (const std::invalid_argument&) {
        invalid = true;
    }
    check(invalid);
}

// a draw tree whose layer use contains itself: refused
static void checkCycle()
{
    auto cycle = std::make_shared<DrawNode>();
    cycle->path = "cycle";
    DrawOp loop;
    loop.as = GroupOp{ "loop", cycle };
    cycle->body = std::make_shared<const DrawSegments>(DrawSegments{ segment({ loop }) });
    Frame cyclic;
    cyclic.roots.push_back(*cycle);
    bool rejected = false;
    try {
        drawCostInventory(cyclic);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected);
    cycle->body.reset();
}

// every op kind, an invalid box and a segment whose ops are unavailable, counted; that frame returned
static Frame checkKinds()
{
    Frame kinds;
    DrawNode mixed;
    mixed.path = "mixed";
    DrawOp text;
    text.as = TextOp{ {}, L"abc" };
    RunsOp runs;
    runs.glyphs.resize(2);
    DrawOp run;
    run.as = runs;
    DrawOp image;
    image.as = ImageOp{};
    DrawOp svg;
    svg.as = SvgOp{};
    DrawOp invalidBox;
    invalidBox.rect.w = std::numeric_limits<float>::quiet_NaN();
    invalidBox.as = ShapeOp{};
    mixed.body = std::make_shared<const DrawSegments>(DrawSegments{ segment({ text, run, image, svg, invalidBox }), DrawSegment{ true, false, 0, 0, 3, nullptr } });
    kinds.roots.push_back(mixed);
    const auto types = drawCostInventory(kinds);
    check(types["totalWork"]["operations"] == 5 && types["totalWork"]["textCodeUnits"] == 3);
    check(types["totalWork"]["positionedGlyphs"] == 2 && types["totalWork"]["svgContentsUnknownContributions"] == 1);
    check(types["totalWork"]["invalidBounds"] == 1 && types["totalWork"]["unavailableSegmentOperations"] == 3);
    check(types["totalWork"]["operationsByKind"]["image"] == 1);
    return kinds;
}

// open, compound and odd outlines: their stored geometry counted as it is
static void checkGeometry()
{
    ShapeOp open;
    open.closed = false;
    open.outline = { 0, 0, 4, 2, 8, 0 };
    ShapeOp compound;
    compound.outline = { 0, 0, 2, 0, 2, 2, 6, 0, 8, 0, 8, 2 };
    compound.contours = { 6 };
    ShapeOp malformed;
    malformed.closed = false;
    malformed.outline = { 0, 0, 1 };
    DrawOps geometryOps;
    for (const auto& shape : { open, compound, malformed }) {
        DrawOp op;
        op.as = shape;
        geometryOps.push_back(std::move(op));
    }
    Frame geometry;
    DrawNode geometryNode;
    geometryNode.path = "geometry";
    geometryNode.body = std::make_shared<const DrawSegments>(DrawSegments{ segment(std::move(geometryOps)) });
    geometry.roots.push_back(std::move(geometryNode));
    const auto geometryReport = drawCostInventory(geometry);
    check(geometryReport["totalWork"]["shapeCoordinateScalars"] == 21 && geometryReport["totalWork"]["shapeVertices"] == 9);
    check(geometryReport["totalWork"]["shapeContourBreaks"] == 1 && geometryReport["totalWork"]["oddShapeOutlines"] == 1);
    check(geometryReport["totalWork"]["openShapeOperations"] == 2 && geometryReport["totalWork"]["closedShapeOperations"] == 1);
    check(geometryReport["instances"][0]["measuredCpuMs"].is_null());
}

// identities that are not a path-keyed object, and operation and effect bounds: refused
static void checkOptionErrors(const Frame& kinds, const Frame& frame)
{
    InventoryOptions badIdentity;
    const json array = json::array();
    badIdentity.identities = &array;
    bool wrongMap = false;
    try {
        drawCostInventory(kinds, badIdentity);
    } catch (const std::invalid_argument&) {
        wrongMap = true;
    }
    check(wrongMap);
    InventoryOptions opBound;
    opBound.maxOperations = 1;
    bool opLimited = false;
    try {
        drawCostInventory(frame, opBound);
    } catch (const std::length_error&) {
        opLimited = true;
    }
    check(opLimited);
    InventoryOptions effectBound;
    effectBound.maxEffects = 1;
    bool effectLimited = false;
    try {
        drawCostInventory(frame, effectBound);
    } catch (const std::length_error&) {
        effectLimited = true;
    }
    check(effectLimited);
}

// a real Core frame of repeated instances, with the core's own identities, written out as actual-core-inventory.json
static void checkActualCore()
{
    Core core;
    json child = { { "size", { 20, 10 } }, { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    json document = { { "size", { 100, 40 } },
                      { "children", json::array({ { { "id", "first" }, { "use", "dial" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 20 }, { "h", 10 } } } },
                                                  { { "id", "second" }, { "use", "dial" }, { "frame", { { "l", 30 }, { "t", 0 }, { "w", 20 }, { "h", 10 } } } } }) } };
    const auto resolve = [&](const std::string& name) -> const json* { return name == "dial" ? &child : nullptr; };
    const auto actualFrame = core.frame(document, { 0, 0, 100, 40 }, resolve, 1, 1, 0);
    const auto actualIds = core.nodes();
    InventoryOptions actualOptions;
    actualOptions.identities = &actualIds;
    const auto actualReport = drawCostInventory(actualFrame, actualOptions);
    check(actualReport["instances"].size() == 3 && actualReport["totalWork"]["operations"] == 2);
    check(actualReport["totalWork"]["shapeVertices"] == 8 && actualReport["totalWork"]["oddShapeOutlines"] == 0);
    size_t actualDials = 0;
    for (const auto& d : actualReport["byDefinition"])
        if (d["definition"] == "dial") actualDials += d["instances"].get<size_t>();
    check(actualDials == 2);
    // Diagnostics consume the existing evaluated frame; they do not change Core state or its drawing.
    const auto beforeState = core.state;
    drawCostInventory(actualFrame, actualOptions);
    check(core.state == beforeState);
    std::ofstream("actual-core-inventory.json") << actualReport.dump(2);
}

int main()
{
    const Frame frame = sampleFrame();
    json ids = { { "a", { { "use", "dial" }, { "visualVariant", "silver" } } }, { "b", { { "use", "dial" }, { "visualVariant", "silver" } } } };
    json coverage = { { "a", { { "coveredByCache", "" }, { "cacheHit", true } } } };
    InventoryOptions options;
    options.identities = &ids;
    options.rendererCoverage = &coverage;
    options.deviceScale = 2;
    checkSampleReport(drawCostInventory(frame, options));
    checkUnknownAndBounds(frame, options);
    checkCycle();
    const Frame kinds = checkKinds();
    checkGeometry();
    checkOptionErrors(kinds, frame);
    checkActualCore();
    std::cout
        << checks
        << " checks passed. Actual Core repeated-instance fixture; nested layer use/children, exclusive/inclusive conservation, variants, unknowns, coverage, no invented timing, scale, bounds and cycles.\n";
}
