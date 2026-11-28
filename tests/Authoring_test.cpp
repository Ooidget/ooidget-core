#include <catch2/catch_test_macros.hpp>
#include "Authoring.h"
#include "PathOperations.h"
#include "ProfileAuthoring.h"
using namespace ooidget_ui::authoring;
TEST_CASE("profile topology edits split curves and closing edges without changing their shape", "[authoring][profile]")
{
    const json body = {
        { "shape", "path" }, { "axis", "x" }, { "d", "M0 0 C0 10 10 10 10 0 L10 -10 L0 -10 Z" }, { "from", -2 }, { "to", 3 }, { "tilt", { { "y", 25 } } }, { "material", { { "colour", "#aabbcc" } } }
    };
    const auto split = editProfilePathPoint(body, "p0", "split");
    CHECK(split["selected"] == "p1");
    auto changed = split["profile"], expected = body;
    expected["d"] = changed["d"];
    CHECK(changed == expected);
    CHECK(body["d"] == "M0 0 C0 10 10 10 10 0 L10 -10 L0 -10 Z");
    const auto original = parsePath(body["d"]), parts = parsePath(changed["d"]);
    const auto point = [](const PathSegment& segment, float ax, float ay, double t) {
        const double u = 1 - t;
        return std::array<double, 2>{ u * u * u * ax + 3 * u * u * t * segment.p[0] + 3 * u * t * t * segment.p[2] + t * t * t * segment.p[4],
                                      u * u * u * ay + 3 * u * u * t * segment.p[1] + 3 * u * t * t * segment.p[3] + t * t * t * segment.p[5] };
    };
    for (const double t : { 0., .1, .25, .5, .7, .9, 1. }) {
        const auto a = point(original[1], 0, 0, t), b = t <= .5 ? point(parts[1], 0, 0, t * 2) : point(parts[2], parts[1].p[4], parts[1].p[5], t * 2 - 1);
        CHECK(std::abs(a[0] - b[0]) < 1e-6);
        CHECK(std::abs(a[1] - b[1]) < 1e-6);
    }
    const auto closing = editProfilePathPoint(body, "p3", "split");
    CHECK(closing["selected"] == "p4");
    const auto nodes = profilePathNodes(closing["profile"]);
    bool midpoint = false;
    for (const auto& n : nodes)
        if (n["id"] == "p4") {
            CHECK(n["x"] == 0);
            CHECK(n["y"] == -5);
            midpoint = true;
        }
    CHECK(midpoint);
    CHECK(closing["profile"]["axis"] == "x");
    auto open = body;
    open["d"] = "M0 0 C0 10 10 10 10 0";
    CHECK_THROWS(editProfilePathPoint(open, "p0", "split"));
    CHECK(editProfilePathPoint(open, "p0", "split", false)["selected"] == "p1");
    CHECK_THROWS(editProfilePathPoint(open, "p1", "split", false));
    CHECK_THROWS(editProfilePathPoint(body, "p0.out", "split"));
    CHECK_THROWS(editProfilePathPoint(body, "p999", "split"));
}
TEST_CASE("profile anchor removal rebases closed seams and handles remain independent", "[authoring][profile]")
{
    for (const std::string d : { "M0 0 L10 0 L10 10 L0 10 Z", "M0 0 L10 0 L10 10 L0 10 L0 0 Z", "M0 0 C2 -2 8 -2 10 0 L10 10 L0 10 C-2 8 -2 2 0 0 Z" }) {
        const json body = { { "shape", "path" }, { "d", d }, { "to", 5 }, { "material", { { "colour", "#aabbcc" } } } };
        const auto removed = editProfilePathPoint(body, "p0", "delete");
        CHECK(removed["selected"] == "p0");
        const auto segs = parsePath(removed["profile"]["d"]);
        CHECK(segs[0].p[0] == 10);
        CHECK(segs[0].p[1] == 0);
        size_t count = 0;
        for (const auto& n : profilePathNodes(removed["profile"]))
            if (!n["control"].get<bool>()) {
                ++count;
                CHECK_FALSE((n["x"] == 0 && n["y"] == 0));
            }
        CHECK(count == 3);
        CHECK(removed["profile"]["material"] == body["material"]);
        CHECK(removed["profile"]["to"] == 5);
        CHECK(segs.back().cmd == 'Z');
    }
    const json open = { { "shape", "path" }, { "d", "M0 0 C0 10 10 10 10 0 L20 0" } };
    const auto first = editProfilePathPoint(open, "p0", "delete", false);
    CHECK(first["selected"] == "p0");
    CHECK(first["profile"]["d"] == "M10 0 L20 0");
    CHECK_THROWS(editProfilePathPoint(first["profile"], "p0", "delete", false));
    const auto last = editProfilePathPoint(open, "p2", "delete", false);
    CHECK(last["selected"] == "p1");
    CHECK(last["profile"]["d"] == "M0 0 C0 10 10 10 10 0");
    const auto collapsed = editProfilePathPoint(open, "p1.in", "collapse_control", false);
    CHECK(collapsed["profile"]["d"] == "M0 0 C0 10 10 0 10 0 L20 0");
    CHECK(collapsed["selected"] == "p1.in");
    CHECK(editProfilePathPoint(collapsed["profile"], "p1.in", "collapse_control", false)["profile"] == collapsed["profile"]);
    CHECK_THROWS(editProfilePathPoint(open, "p1.in", "delete", false));
    CHECK_THROWS(editProfilePathPoint(open, "p0", "collapse_control", false));
    auto unsupported = open;
    unsupported["rotate"] = 15;
    CHECK_THROWS(editProfilePathPoint(unsupported, "p0", "split", false));
}
TEST_CASE("profile points follow operand XYZ rotation and a fixed pivot", "[authoring]")
{
    const json body = { { "tilt", { { "x", 90 }, { "y", 90 }, { "z", 90 }, { "about", { 1, 2, 3 } } } } };
    const auto before = body;
    const auto p = profilePoint3d(body, { 2, 4, 6 });
    CHECK(std::abs(p[0] - 4) < 1e-8);
    CHECK(std::abs(p[1] - 4) < 1e-8);
    CHECK(std::abs(p[2] - 2) < 1e-8);
    const auto normal = profilePoint3d(body, { 0, 0, 1 }, true);
    CHECK(std::abs(normal[0] - 1) < 1e-8);
    CHECK(std::abs(normal[1]) < 1e-8);
    CHECK(std::abs(normal[2]) < 1e-8);
    CHECK(body == before);
    const std::array<double, 3> identity{ 1, 2, 3 };
    CHECK(profilePoint3d(json::object(), { 1, 2, 3 }) == identity);
    auto invalid = body;
    invalid["tilt"]["x"] = "s.angle";
    CHECK_THROWS(profilePoint3d(invalid, { 1, 2, 3 }));
    invalid = body;
    invalid["tilt"]["about"] = { 1, 2 };
    CHECK_THROWS(profilePoint3d(invalid, { 1, 2, 3 }));
}
TEST_CASE("path data movement preserves no-op formatting and rejects nonfinite movement", "[authoring]")
{
    const std::string d = "M 0.1234567,0.7654321  L 30.1234567,0.7654321 L 30.1234567,30.7654321 Z";
    CHECK(movePathData(d, "p0", 0, 0) == d);
    CHECK(movePathData(d, "p999", 1, 1) == d);
    CHECK(movePathData(d, "p0", 1, 2) != d);
    CHECK_THROWS(movePathData(d, "p0", std::numeric_limits<float>::infinity(), 0));
}
TEST_CASE("explicit path closure and opening retain geometry and layer metadata", "[authoring]")
{
    const json layer = { { "shape", "path" },           { "name", "Outline" }, { "d", "M0 0 L20 0 L0 10" },
                         { "box", { 10, 20, 20, 10 } }, { "rotate", 30 },      { "effects", json::array({ { { "type", "fill" }, { "color", "#abcdef" } } }) } };
    const auto closed = pathClosure(layer, true);
    CHECK(closed["d"] == "M0 0 L20 0 L0 10 Z");
    CHECK(pathClosure(closed, true) == closed);
    CHECK(pathClosure(layer, false) == layer);
    const auto opened = pathClosure(closed, false);
    CHECK(opened["d"] == "M0 0 L20 0 L0 10 L0 0");
    auto rest = opened;
    rest["d"] = layer["d"];
    CHECK(rest == layer);
    auto curve = layer;
    curve["d"] = "M0 0 C0 10 10 0 0 0 Z";
    CHECK(pathClosure(curve, false)["d"] == "M0 0 C0 10 10 0 0 0");
    auto compound = layer;
    compound["d"] = "M0 0 L10 0 M20 20 L30 20";
    CHECK_THROWS(pathClosure(compound, true));
    auto bound = layer;
    bound["dExpr"] = "s.path";
    CHECK_THROWS(pathClosure(bound, true));
}
TEST_CASE("open vector endpoints keep independent one-sided tangent handles", "[authoring]")
{
    const json open = { { "shape", "path" }, { "d", "M0 0 L10 0 L20 10" } };
    CHECK_THROWS(profilePathNodes(open));
    CHECK(profilePathNodes(open, false).size() == 3);
    const auto first = profileTangents(open, "p0", "create", false), last = profileTangents(open, "p2", "create", false);
    const auto a = parsePath(first["d"]), b = parsePath(last["d"]);
    CHECK(a.size() == 3);
    CHECK(a[1].cmd == 'C');
    CHECK(a[2].cmd == 'L');
    CHECK(b[1].cmd == 'L');
    CHECK(b[2].cmd == 'C');
    CHECK_THROWS(profileTangents(first, "p0", "align", false));
    const auto collapsed = parsePath(profileTangents(first, "p0.out", "collapse", false)["d"]);
    CHECK(collapsed[1].p[0] == 0);
    CHECK(collapsed[1].p[1] == 0);
    CHECK(collapsed[2].p[0] == 20);
    const json coincident = { { "shape", "path" }, { "d", "M0 0 C0 10 10 0 0 0" } };
    const auto nodes = profilePathNodes(coincident, false);
    CHECK(nodes.size() == 4);
    CHECK(nodes[2]["id"] == "p1");
    CHECK(nodes[3]["id"] == "p1.in");
}
TEST_CASE("profile tangent actions align, equalize and collapse controls without moving anchors", "[authoring]")
{
    const json body = { { "shape", "path" }, { "d", "M0 0 C0 8 10 8 10 10 C8 10 -4 0 0 0 Z" }, { "from", 2 }, { "to", 9 }, { "material", { { "colour", "#abcdef" } } } };
    const auto aligned = profileTangents(body, "p0.in", "align"), symmetric = profileTangents(body, "p0", "symmetric"), collapsed = profileTangents(body, "p0", "collapse");
    const auto a = parsePath(aligned["d"]), s = parsePath(symmetric["d"]), c = parsePath(collapsed["d"]);
    CHECK(std::abs(std::hypot(a[1].p[0], a[1].p[1]) - 8) < 1e-4);
    CHECK(std::abs(std::hypot(a[2].p[2], a[2].p[3]) - 4) < 1e-4);
    CHECK(std::abs(a[1].p[0] * a[2].p[3] - a[1].p[1] * a[2].p[2]) < 1e-3);
    CHECK(std::abs(s[1].p[0] + s[2].p[2]) < 1e-5);
    CHECK(std::abs(s[1].p[1] + s[2].p[3]) < 1e-5);
    CHECK(std::abs(std::hypot(s[1].p[0], s[1].p[1]) - 6) < 1e-4);
    CHECK(c[1].p[0] == 0);
    CHECK(c[1].p[1] == 0);
    CHECK(c[2].p[2] == 0);
    CHECK(c[2].p[3] == 0);
    for (const auto& changed : { aligned, symmetric, collapsed }) {
        auto rest = changed;
        rest["d"] = body["d"];
        CHECK(rest == body);
        const auto segs = parsePath(changed["d"]);
        CHECK(segs[0].p[0] == 0);
        CHECK(segs[1].p[4] == 10);
        CHECK(segs[2].p[4] == 0);
    }
    CHECK_THROWS(profileTangents(body, "p99", "align"));
    CHECK_THROWS(profileTangents(body, "p0", "unknown"));
    const json corner = { { "shape", "path" }, { "d", "M0 0 L10 0 L0 10 Z" } };
    CHECK_THROWS(profileTangents(corner, "p0", "align"));
    const auto created = profileTangents(corner, "p0", "create");
    const auto curves = parsePath(created["d"]);
    CHECK(curves[1].cmd == 'C');
    CHECK(curves[2].cmd == 'L');
    CHECK(curves[3].cmd == 'C');
    CHECK(curves[3].p[4] == 0);
    CHECK(curves[3].p[5] == 0);
    CHECK(std::abs(curves[1].p[0] - 10.f / 3) < 1e-4);
    CHECK(std::abs(curves[3].p[3] - 10.f / 3) < 1e-4);
    CHECK(profilePathNodes(created).size() == 7);
    CHECK_THROWS(profileTangents(created, "p0", "create"));
    const auto last = profileTangents(corner, "p2", "create");
    CHECK(parsePath(last["d"])[2].cmd == 'C');
    CHECK(parsePath(last["d"])[3].cmd == 'C');
    CHECK(profileTangents(created, "p0", "align")["shape"] == "path");
}
TEST_CASE("path reversal preserves curves, contour closure and surrounding layer data", "[authoring]")
{
    const auto open = parsePath("M0 0 C2 3 8 4 10 0 L20 10");
    CHECK(writePath(reversePath(open)) == "M20 10 L10 0 C8 4 2 3 0 0");
    CHECK(writePath(reversePath(reversePath(open))) == writePath(open));
    const auto triangle = parsePath("M0 0 L20 0 L0 10 Z");
    CHECK(writePath(reversePath(triangle)) == "M0 0 L0 10 L20 0 Z");
    CHECK(writePath(reversePath(reversePath(triangle))) == writePath(triangle));
    const auto curves = parsePath("M0 0 C2 3 8 4 10 0 C8 -4 2 -3 0 0 Z");
    CHECK(writePath(reversePath(reversePath(curves))) == writePath(curves));
    const auto multi = parsePath("M0 0 L10 0 L0 10 Z M2 2 L3 2 L2 3 Z");
    CHECK(writePath(reversePath(reversePath(multi))) == writePath(multi));
    const json layer = { { "name", "Contour" },        { "shape", "path" }, { "d", writePath(curves) },
                         { "box", { 5, 10, 20, 20 } }, { "rotate", 30 },    { "effects", json::array({ { { "type", "fill" }, { "linear", { { "angle", 45 } } } } }) } };
    auto reversed = reversePathLayer(layer);
    reversed["d"] = layer["d"];
    CHECK(reversed == layer);
    auto bound = layer;
    bound["dExpr"] = "s.path";
    CHECK_THROWS(reversePathLayer(bound));
    CHECK_THROWS(reversePath(parsePath("L1 2")));
}
TEST_CASE("primitive conversion produces closed editable paths and retains layer properties", "[authoring]")
{
    const json rect = { { "name", "Plate" }, { "shape", "rect" }, { "box", { 10, 20, 30, 40 } }, { "rotate", 45 }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } };
    const auto converted = shapeToPath(rect);
    CHECK(converted["d"] == "M0 0 L30 0 L30 40 L0 40 Z");
    CHECK(converted["rotate"] == 45);
    CHECK(converted["box"] == rect["box"]);
    CHECK(converted["effects"] == rect["effects"]);
    CHECK(rect["shape"] == "rect");
    for (const auto size : std::vector<json>{ { 20, 10 }, { 10, 20 }, { 10, 10 } }) {
        auto capsule = rect;
        capsule["box"] = { 0, 0, size[0], size[1] };
        capsule["radius"] = 100;
        const auto segments = parsePath(shapeToPath(capsule)["d"]);
        int lines = 0, curves = 0;
        for (size_t i = 1; i < segments.size(); ++i) {
            const auto& s = segments[i];
            curves += s.cmd == 'C';
            if (s.cmd == 'L') {
                ++lines;
                float x, y;
                pathEnd(segments[i - 1], x, y);
                CHECK((x != s.p[0] || y != s.p[1]));
            }
        }
        CHECK(curves == 4);
        CHECK(lines == (size[0] == size[1] ? 0 : 2));
    }
    for (const auto shape : { "rect", "ellipse" }) {
        auto rounded = rect;
        rounded["shape"] = shape;
        rounded["radius"] = 5;
        const auto path = shapeToPath(rounded);
        CHECK_FALSE(path.contains("radius"));
        const auto segs = parsePath(path["d"]);
        CHECK(segs.front().cmd == 'M');
        CHECK(segs.back().cmd == 'Z');
        int curves = 0;
        for (const auto& seg : segs) {
            curves += seg.cmd == 'C';
            for (int i = 0; i < (seg.cmd == 'C' ? 6 : seg.cmd == 'Z' ? 0 : 2); i += 2) {
                CHECK(seg.p[i] >= 0);
                CHECK(seg.p[i] <= 30);
                CHECK(seg.p[i + 1] >= 0);
                CHECK(seg.p[i + 1] <= 40);
            }
        }
        CHECK(curves == 4);
    }
    for (const auto key : { "boxExpr", "radiusExpr", "frame", "corner", "ops" }) {
        auto invalid = rect;
        invalid[key] = "s.bound";
        CHECK_THROWS(shapeToPath(invalid));
    }
    auto invalid = rect;
    invalid["box"][2] = 0;
    CHECK_THROWS(shapeToPath(invalid));
    invalid = rect;
    invalid["radius"] = -1;
    CHECK_THROWS(shapeToPath(invalid));
}
TEST_CASE("applying path rotation transforms anchors and controls without changing paint or placement", "[authoring]")
{
    const json path = { { "name", "Triangle" }, { "shape", "path" },        { "box", { 40, 30, 20, 10 } },
                        { "rotate", 90 },       { "d", "M0 0L20 0L0 10Z" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } };
    const auto applied = applyPathRotation(path);
    CHECK(applied["d"] == "M15 -5 L15 15 L5 -5 Z");
    CHECK_FALSE(applied.contains("rotate"));
    CHECK(applied["box"] == path["box"]);
    CHECK(applied["effects"] == path["effects"]);
    CHECK(path["rotate"] == 90);
    auto curve = path;
    curve["d"] = "M0 0 C5 0 10 5 20 10";
    const auto controls = parsePath(applyPathRotation(curve)["d"]);
    CHECK(controls[1].cmd == 'C');
    CHECK(std::abs(controls[1].p[1]) < 1e-6f);
    CHECK(controls[1].p[0] == 15);
    CHECK(controls[1].p[2] == 10);
    CHECK(controls[1].p[3] == 5);
    CHECK(controls[1].p[4] == 5);
    CHECK(controls[1].p[5] == 15);
    auto zero = path;
    zero["rotate"] = 0;
    CHECK(applyPathRotation(zero) == zero);
    for (const auto key : { "rotateExpr", "boxExpr", "frame", "ops" }) {
        auto invalid = path;
        invalid[key] = "s.bound";
        CHECK_THROWS(applyPathRotation(invalid));
    }
    auto gradient = path;
    gradient["effects"][0]["linear"] = { { "angle", 45 } };
    CHECK_THROWS(applyPathRotation(gradient));
    auto invalid = path;
    invalid["rotate"] = "s.angle";
    CHECK_THROWS(applyPathRotation(invalid));
}
TEST_CASE("layer rotation preserves artwork and replaces competing expression aliases", "[authoring]")
{
    for (const auto layer :
         std::vector<json>{ { { "shape", "path" }, { "d", "M0 0L20 0L10 20Z" }, { "rotateExpr", "s.old" } },
                            { { "svg", "<svg><defs/><path d='M0 0L10 10'/></svg>" }, { "frame", { { "l", 0 }, { "r", 0 }, { "t", 0 }, { "b", 0 } } }, { "rotateExpr", "s.old" } } }) {
        const auto numeric = layerRotation(layer, -45);
        CHECK(numeric["rotate"] == -45);
        CHECK_FALSE(numeric.contains("rotateExpr"));
        const auto formula = layerRotation(layer, "s.angle*2");
        CHECK(formula["rotate"] == "s.angle*2");
        CHECK_FALSE(formula.contains("rotateExpr"));
        const auto bound = layerRotation(layer, "{angle.default}");
        CHECK(bound["rotate"] == "{angle.default}");
        CHECK_FALSE(bound.contains("rotateExpr"));
        auto original = layer, changed = numeric;
        original.erase("rotateExpr");
        changed.erase("rotate");
        CHECK(original == changed);
        CHECK(layer["rotateExpr"] == "s.old");
        CHECK_THROWS(layerRotation(layer, nullptr));
        CHECK_THROWS(layerRotation(layer, "   "));
        CHECK_THROWS(layerRotation(layer, std::numeric_limits<double>::infinity()));
    }
    CHECK_THROWS(layerRotation({ { "text", "'Title'" } }, 15));
    CHECK_THROWS(layerRotation({ { "use", "button" } }, 15));
}
TEST_CASE("layer opacity replacements preserve artwork and remove competing values", "[authoring]")
{
    for (const json layer : std::vector<json>{
             { { "shape", "rect" }, { "box", { 1, 2, 30, 40 } }, { "opacity", .9 }, { "opacityExpr", "s.alpha" }, { "effects", json::array({ { { "type", "fill" }, { "color", "#336699" } } }) } },
             { { "text", "'Title'" }, { "opacityExpr", "s.alpha" } },
             { { "svg", "<path d='M0 0L10 10'/>" }, { "opacityExpr", "s.alpha" } },
             { { "image", "texture.png" }, { "opacityExpr", "s.alpha" } } }) {
        auto expected = layer;
        expected.erase("opacity");
        expected.erase("opacityExpr");
        const auto original = layer;
        for (const double value : { 0., .5, 1. }) {
            auto out = layerOpacity(layer, value);
            CHECK(out["opacity"] == value);
            CHECK_FALSE(out.contains("opacityExpr"));
            out.erase("opacity");
            CHECK(out == expected);
        }
        for (const std::string expression : { "s.alpha * .5", "{opacity.default}" }) {
            auto out = layerOpacity(layer, expression);
            CHECK(out["opacityExpr"] == expression);
            CHECK_FALSE(out.contains("opacity"));
            out.erase("opacityExpr");
            CHECK(out == expected);
        }
        CHECK(layer == original);
        for (const json bad : std::vector<json>{ -.1, 1.1, nullptr, true, json::array(), "", " \t", std::numeric_limits<double>::infinity() }) CHECK_THROWS(layerOpacity(layer, bad));
    }
    CHECK_THROWS(layerOpacity(json::array(), .5));
}

TEST_CASE("structured design operations preserve references and escape property names", "[authoring]")
{
    const json doc = { { "widget",
                         { { "extends", "base" }, { "state", { { "a/b~c", "{color.ink}" } } }, { "children", json::array({ { { "use", "button" }, { "props", { { "label", "Save" } } } } }) } } } };
    const auto edited = property(doc, "/widget/state/a~1b~0c", "{color.text}");
    CHECK(edited["widget"]["state"]["a/b~c"] == "{color.text}");
    CHECK(edited["widget"]["extends"] == "base");
    CHECK(doc["widget"]["state"]["a/b~c"] == "{color.ink}");
    auto added = insertProperty(doc, "/widget/children", "", doc["widget"]["children"][0]);
    CHECK(added["widget"]["children"].size() == 2);
    CHECK(removeProperty(added, "/widget/children/0") == doc);
    CHECK_THROWS(insertProperty(doc, "/widget", "extends", "other"));
    CHECK_THROWS(property(doc, "/missing", 1));
    CHECK(property(doc, "/widget/state/a~1b~0c", "")["widget"]["state"]["a/b~c"] == "");
}
TEST_CASE("vector operations move nodes and split cubic curves without changing shape", "[authoring]")
{
    const auto path = parsePath("M0 0 C0 10 10 10 10 0");
    const auto split = splitPath(path, 1, .5f);
    REQUIRE(split.size() == 3);
    CHECK(split[1].p[4] == 5);
    CHECK(split[1].p[5] == 7.5f);
    CHECK(split[2].p[4] == 10);
    CHECK(split[2].p[5] == 0);
    const auto moved = movePathPoint(path, "p1", 2, 3);
    CHECK(moved[1].p[4] == 12);
    CHECK(moved[1].p[5] == 3);
    CHECK(moved[1].p[2] == 12);
    CHECK(writePath(parsePath("m1 2 h3 v4 q3 3 6 0 z")).find('Q') == std::string::npos);
    CHECK_THROWS(parsePath("M0 0 C1 2"));
    CHECK_THROWS(parsePath("M0 0 A1 1 0 0 0 2 2"));
}
TEST_CASE("closed cubic seams move as one anchor with both attached controls", "[authoring]")
{
    const auto path = parsePath("M0 0 C5 0 10 5 10 10 C10 15 -5 0 0 0 Z");
    const auto moved = movePathPoint(path, "p0", 2, 3);
    CHECK(moved[0].p[0] == 2);
    CHECK(moved[0].p[1] == 3);
    CHECK(moved[2].p[4] == 2);
    CHECK(moved[2].p[5] == 3);
    CHECK(moved[2].p[2] == -3);
    CHECK(moved[2].p[3] == 3);
    CHECK(moved[1].p[0] == 7);
    CHECK(moved[1].p[1] == 3);
    CHECK(moved[1].p[4] == 10);
    CHECK(writePath(movePathPoint(path, "p2", 2, 3)) == writePath(moved));
    const auto incoming = movePathPoint(path, "p0.in", 2, 3);
    CHECK(incoming[2].p[2] == -3);
    CHECK(incoming[2].p[3] == 3);
    CHECK(incoming[0].p[0] == 0);
    CHECK(incoming[2].p[4] == 0);
    CHECK(incoming[1].p[0] == 5);
    CHECK(writePath(incoming) == writePath(movePathPoint(path, "p2.in", 2, 3)));
    const auto outgoing = movePathPoint(path, "p2.out", 2, 3);
    CHECK(outgoing[1].p[0] == 7);
    CHECK(outgoing[1].p[1] == 3);
    CHECK(outgoing[2].p[2] == -5);
    auto open = path;
    open.pop_back();
    const auto unjoined = movePathPoint(open, "p0", 2, 3);
    CHECK(unjoined[2].p[4] == 0);
    CHECK(unjoined[2].p[2] == -5);
    auto two = parsePath("M50 50 L60 50 Z M0 0 C5 0 10 5 10 10 C10 15 -5 0 0 0 Z");
    const auto scoped = movePathPoint(two, "p2", 2, 3);
    CHECK(scoped[0].p[0] == 50);
    CHECK(scoped[3].p[0] == 2);
    CHECK(scoped[5].p[4] == 2);
    const auto d = writePath(path);
    CHECK(setPathCoordinate(d, 0, 2) == writePath(movePathPoint(path, "p0", 2, 0)));
    CHECK(setPathCoordinate(d, 13, 3) == writePath(movePathPoint(path, "p0", 0, 3)));
    CHECK(setPathCoordinate(d, 2, 7) == writePath(movePathPoint(path, "p0.out", 2, 0)));
    CHECK(setPathCoordinate(d, 10, -3) == writePath(movePathPoint(path, "p2.in", 2, 0)));
    CHECK(setPathCoordinate(d, 0, 0) == d);
    CHECK_THROWS(setPathCoordinate(d, 99, 1));
    CHECK_THROWS(setPathCoordinate("m0 0 l10 10", 0, 2));
    const json body = { { "shape", "path" }, { "d", d } };
    const auto nodes = profilePathNodes(body);
    int anchors = 0;
    bool incomingFound = false;
    for (const auto& node : nodes) {
        anchors += !node["control"].get<bool>();
        if (node["id"] == "p0.in") {
            incomingFound = true;
            CHECK(node["coordinate"] == 10);
            CHECK(node["label"] == "A1 in");
        }
    }
    CHECK(anchors == 2);
    CHECK(incomingFound);
    CHECK(nodes.size() == 6);
    CHECK(moveProfilePathPoint(body, "p0.in", 2, 3)["d"] == writePath(incoming));
}
TEST_CASE("authoring operations produce standard primitives and preserve paint", "[authoring]")
{
    const auto triangle = primitive("triangle", "Triangle", { 10, 20, 100, 80 });
    CHECK(triangle["shape"] == "path");
    CHECK(triangle["d"].get<std::string>().ends_with(" Z"));
    CHECK(primitive("rounded_rectangle", "Box", { 0, 0, 100, 80 })["radius"] == 12.0);
    auto layer = primitive("rectangle", "Panel", { 0, 0, 100, 80 });
    layer["effects"].push_back({ { "type", "stroke" }, { "width", 2 }, { "color", "#112233" } });
    const auto gradient = linearFill(layer, -90);
    CHECK(gradient["effects"][0]["linear"]["angle"] == 270.0);
    CHECK(gradient["effects"][1] == layer["effects"][1]);
    const auto faded = linearFill(gradient, 90, true);
    CHECK(faded["effects"][0]["linear"]["stops"][0][2] == 1.0);
    CHECK(faded["effects"][0]["linear"]["stops"][1][2] == 0.0);
    CHECK(faded["effects"][0]["linear"]["stops"][0][1] == gradient["effects"][0]["linear"]["stops"][0][1]);
    CHECK_THROWS(primitive("unknown", "", { 0, 0, 10, 10 }));
}
TEST_CASE("authoring layout and alignment preserve document semantics", "[authoring]")
{
    const json widget = { { "state", { { "value", 7 } } }, { "children", json::array({ { { "use", "button" }, { "x", 12 }, { "y", 24 }, { "cell", { { "column", 1 } } } } }) } };
    const auto row = layout(widget, "row", 12, 6);
    CHECK(row["layout"]["dir"] == "row");
    CHECK(row["layout"]["gap"] == 12);
    CHECK(row["state"] == widget["state"]);
    CHECK_FALSE(row["children"][0].contains("cell"));
    CHECK_FALSE(layout(row, "free").contains("layout"));
    CHECK_THROWS(layout(widget, "unknown"));
    const auto aligned = alignBoxes({ { 10, 20, 30, 40 }, { 90, 60, 30, 40 } }, "left", { 0, 0, 200, 100 });
    CHECK(aligned[0][0] == 0);
    CHECK(aligned[1][0] == 0);
    CHECK(aligned[1][1] == 60);
    const auto spaced = alignBoxes({ { 0, 0, 10, 10 }, { 20, 0, 10, 10 }, { 100, 0, 10, 10 } }, "distribute_x", { 0, 0, 110, 10 });
    CHECK(spaced[1][0] == 50.0);
    CHECK(translate({ { "frame", { { "r", 8 }, { "t", 12 }, { "w", 30 }, { "h", 20 } } } }, 10, 20)["frame"]["r"] == -2.0);
    CHECK_THROWS(translate({ { "frame", { { "l", "s.x" } } } }, 10, 20));
}

TEST_CASE("gradient context edits preserve stops, alpha, references and other effects", "[authoring]")
{
    const json stops = json::array({ json::array({ 0, "{color.first}", .2 }), json::array({ .25, "#ffaa00", .7 }), json::array({ 1, "{color.last}", 0 }) });
    const json original = { { "shape", "rect" },
                            { "box", { 0, 0, 40, 30 } },
                            { "effects", json::array({ { { "type", "fill" }, { "opacity", .8 }, { "linear", { { "angle", 315 }, { "stops", stops } } } },
                                                       { { "type", "stroke" }, { "color", "{color.edge}" }, { "width", 2 } } }) } };
    const auto reversed = gradientEdit(original, "reverse");
    const auto& rs = reversed["effects"][0]["linear"]["stops"];
    CHECK(rs[0] == json::array({ 0.0, "{color.last}", 0 }));
    CHECK(rs[1] == json::array({ .75, "#ffaa00", .7 }));
    CHECK(rs[2] == json::array({ 1.0, "{color.first}", .2 }));
    CHECK(gradientEdit(reversed, "reverse") == original);
    CHECK(reversed["effects"][1] == original["effects"][1]);
    CHECK(reversed["effects"][0]["opacity"] == .8);
    const auto rotated = gradientEdit(original, "rotate", 90);
    CHECK(rotated["effects"][0]["linear"]["angle"] == 45);
    CHECK(rotated["effects"][0]["linear"]["stops"] == stops);
    CHECK(rotated["box"] == original["box"]);
    auto bound = original;
    bound["effects"][0]["linear"]["angle"] = "s.angle";
    CHECK_THROWS(gradientEdit(bound, "rotate"));
    CHECK_NOTHROW(gradientEdit(bound, "reverse"));
    bound = original;
    bound["effects"][0]["linear"]["stops"][1][0] = "s.offset";
    CHECK_THROWS(gradientEdit(bound, "reverse"));
    CHECK(bound["effects"][0]["linear"]["stops"][1][0] == "s.offset");
    auto radial = original;
    radial["effects"][0]["radial"] = radial["effects"][0]["linear"];
    radial["effects"][0].erase("linear");
    CHECK_NOTHROW(gradientEdit(radial, "reverse"));
    CHECK_THROWS(gradientEdit(radial, "rotate"));
    CHECK_THROWS(gradientEdit(json::object(), "reverse"));
    CHECK_THROWS(gradientEdit(original, "unknown"));
}

TEST_CASE("gradient stop operations preserve bindings and track reordered selection", "[authoring]")
{
    const json g = { { "angle", 35 },
                     { "stops", json::array({ json::array({ 0, "{color.a}", .4 }), json::array({ .25, "#00ff00", .8 }), json::array({ .5, "#ff0000" }), json::array({ 1, "{color.b}" }) }) } };
    const auto copy = gradientStopEdit(g, "duplicate", 1);
    CHECK(copy["index"] == 2);
    CHECK(copy["gradient"]["stops"][1] == copy["gradient"]["stops"][2]);
    CHECK(copy["gradient"]["angle"] == 35);
    CHECK(gradientStopEdit(copy["gradient"], "remove", 2)["gradient"] == g);
    const auto moved = gradientStopEdit(g, "position", 1, .8);
    CHECK(moved["index"] == 2);
    CHECK(moved["gradient"]["stops"][2] == json::array({ .8, "#00ff00", .8 }));
    CHECK(moved["gradient"]["stops"][0] == g["stops"][0]);
    CHECK(gradientStopEdit(g, "position", 1, .25)["gradient"] == g);
    const auto alpha = gradientStopEdit(g, "alpha", 2, .3);
    CHECK(alpha["gradient"]["stops"][2] == json::array({ .5, "#ff0000", .3 }));
    CHECK(alpha["gradient"]["stops"][0] == g["stops"][0]);
    auto bound = g;
    bound["stops"][1][0] = "s.offset";
    CHECK_THROWS(gradientStopEdit(bound, "position", 0, .2));
    CHECK(gradientStopEdit(bound, "duplicate", 1)["gradient"]["stops"][2][0] == "s.offset");
    bound = g;
    bound["stops"][1][2] = "s.alpha";
    CHECK_THROWS(gradientStopEdit(bound, "alpha", 1, .5));
    CHECK(bound["stops"][1][2] == "s.alpha");
    CHECK_THROWS(gradientStopEdit(g, "position", 0, 1.1));
    CHECK_THROWS(gradientStopEdit(g, "alpha", 0, -.1));
    CHECK_THROWS(gradientStopEdit(g, "duplicate", 99));
    const json two = { { "stops", json::array({ json::array({ 0, "#000000" }), json::array({ 1, "#ffffff" }) }) } };
    CHECK_THROWS(gradientStopEdit(two, "remove", 0));
}

TEST_CASE("vector profiles preserve outline geometry without renderer or solid dependencies", "[authoring]")
{
    const json fill = json::array({ { { "type", "fill" }, { "color", "{color.body}" } } });
    const json rect = { { "shape", "rect" }, { "box", { 10, 20, 30, 40 } }, { "radius", 5 }, { "effects", fill } };
    const auto r = profile2d(rect);
    CHECK(r["x"] == 0);
    CHECK(r["y"] == 0);
    CHECK(r["w"] == 30);
    CHECK(r["h"] == 40);
    CHECK(r["round"] == 5);
    CHECK(profile2d(rect, true)["x"] == 15);
    CHECK(rect["box"][0] == 10);
    auto ellipse = rect;
    ellipse["shape"] = "ellipse";
    CHECK(profile2d(ellipse)["rx"] == 15);
    CHECK(profile2d(ellipse)["ry"] == 20);
    const json path = { { "shape", "path" }, { "box", { 50, 60, 30, 20 } }, { "d", "M0 20 L30 20 L0 0 Z" }, { "effects", fill } };
    const auto outline = profile2d(path);
    CHECK(outline["d"] == "M-15 -10 L15 -10 L-15 10 Z");
    CHECK(profile2d(path, true)["d"] == "M0 0 L30 0 L0 20 Z");
    auto invalid = path;
    invalid["d"] = "M0 0 L10 0 L0 10";
    CHECK_THROWS(profile2d(invalid));
    invalid["d"] = "M0 0 C1 2 Z";
    CHECK_THROWS(profile2d(invalid));
    invalid["d"] = "M0 0L10 0L0 10Z M2 2L3 2L2 3Z";
    CHECK_THROWS(profile2d(invalid));
    invalid = rect;
    invalid["box"][2] = "s.width";
    CHECK_THROWS(profile2d(invalid));
    invalid = rect;
    invalid["rotate"] = 30;
    CHECK_THROWS(profile2d(invalid));
    invalid = rect;
    invalid["effects"] = json::array({ { { "type", "stroke" }, { "color", "#ffffff" } } });
    CHECK_THROWS(profile2d(invalid));
    for (const char* key : { "boxExpr", "shapeExpr", "radiusExpr", "rotateExpr", "dExpr", "frame", "corner" }) {
        auto bound = rect;
        bound[key] = key == std::string("frame") ? json{ { "l", 0 }, { "r", 0 } } : key == std::string("corner") ? json{ { "smoothing", .5 } } : json("s.geometry");
        const auto before = bound;
        CHECK_THROWS(profile2d(bound));
        CHECK_THROWS(profile2d(bound, true));
        CHECK(bound == before);
        CHECK_THROWS(replaceProfile2d(r, bound));
    }
}

TEST_CASE("profile refresh replaces geometry and preserves modelling parameters", "[authoring][profile]")
{
    const json body = { { "shape", "rect" },
                        { "x", 0 },
                        { "y", 0 },
                        { "w", 30 },
                        { "h", 40 },
                        { "round", 4 },
                        { "from", "s.bottom" },
                        { "to", 24 },
                        { "material", { { "colour", "{color.metal}" } } },
                        { "taper", 2 },
                        { "mirror", { { "x", true } } } };
    const json layer = { { "shape", "ellipse" }, { "box", { 10, 20, 60, 40 } }, { "effects", json::array({ { { "type", "fill" }, { "color", "#123456" } } }) } };
    const auto replaced = replaceProfile2d(body, layer);
    CHECK(replaced["shape"] == "ellipse");
    CHECK(replaced["rx"] == 30);
    CHECK(replaced["ry"] == 20);
    CHECK_FALSE(replaced.contains("w"));
    CHECK_FALSE(replaced.contains("h"));
    CHECK_FALSE(replaced.contains("round"));
    for (const char* key : { "from", "to", "material", "taper", "mirror" }) CHECK(replaced[key] == body[key]);
    CHECK(body["shape"] == "rect");
    CHECK(layer["box"][2] == 60);
    auto turned = body;
    turned["axis"] = "turn";
    const auto radial = replaceProfile2d(turned, layer, true);
    CHECK(radial["x"] == 30);
    CHECK(radial["y"] == 20);
    CHECK(radial["axis"] == "turn");
    CHECK_THROWS(replaceProfile2d(turned, layer));
    CHECK_THROWS(replaceProfile2d(body, layer, true));
    auto bound = body;
    bound["x"] = "s.offset";
    CHECK_THROWS(replaceProfile2d(bound, layer));
    auto sketch = body;
    sketch["sketch"] = json::object();
    CHECK_THROWS(replaceProfile2d(sketch, layer));
    auto boundAxis = body;
    boundAxis["axis"] = "s.axis";
    CHECK_THROWS(replaceProfile2d(boundAxis, layer));
    auto invalid = layer;
    invalid["box"][2] = "s.width";
    CHECK_THROWS(replaceProfile2d(body, invalid));
    CHECK(profileGeometry2d(body) == json({ { "shape", "rect" }, { "x", 0 }, { "y", 0 }, { "w", 30 }, { "h", 40 }, { "round", 4 } }));
}

TEST_CASE("profile path handles move anchors with tangents and controls independently", "[authoring][profile]")
{
    const json body = { { "shape", "path" }, { "d", "M-20 -20 L20 -20 C30 -20 30 20 20 20 L-20 20 Z" }, { "x", 5 }, { "y", 2 }, { "from", 0 },
                        { "to", 8 },         { "material", { { "colour", "{color.metal}" } } } };
    const auto nodes = profilePathNodes(body);
    REQUIRE(nodes.size() == 6);
    CHECK(nodes[2]["coordinate"] == 4);
    CHECK(nodes[3]["coordinate"] == 8);
    CHECK(nodes[4]["coordinate"] == 6);
    CHECK(nodes[2]["label"] == "A2 out");
    CHECK(nodes[2]["title"] == "Anchor 2 outgoing control");
    CHECK(nodes[0]["id"] == "p0");
    CHECK(nodes[0]["x"] == -20);
    CHECK(nodes[0]["y"] == -20);
    const auto moved = moveProfilePathPoint(body, "p1", 2, 3);
    const auto segs = parsePath(moved["d"]);
    CHECK(segs[1].p[0] == 22);
    CHECK(segs[1].p[1] == -17);
    CHECK(segs[2].p[0] == 32);
    CHECK(segs[2].p[1] == -17);
    CHECK(segs[2].p[2] == 30);
    CHECK(moved["to"] == 8);
    CHECK(moved["material"] == body["material"]);
    CHECK(moveProfilePathPoint(body, "p1", 0, 0) == body);
    const auto control = parsePath(moveProfilePathPoint(body, "p1.out", 2, 3)["d"]);
    CHECK(control[1].p[0] == 20);
    CHECK(control[2].p[0] == 32);
    CHECK(control[2].p[1] == -17);
    CHECK(control[2].p[2] == 30);
    auto boundDepth = body;
    boundDepth["to"] = "${depth}";
    CHECK(profilePathNodes(boundDepth).size() == 6);
    CHECK(moveProfilePathPoint(boundDepth, "p1", 1, 1)["to"] == "${depth}");
    CHECK_THROWS(moveProfilePathPoint(body, "p9", 1, 1));
    CHECK_THROWS(moveProfilePathPoint(body, "p1", 1e8f, 0));
    for (const auto& patch : std::vector<json>{ { { "rotate", 10 } },
                                                { { "taper", 2 } },
                                                { { "x", "s.x" } },
                                                { { "axis", "turn" } },
                                                { { "d", "M0 0 H10 V10 Z" } },
                                                { { "d", "M0 0 L10 0 L0 10" } },
                                                { { "d", "M0 0 L10 0 L0 10 Z M20 20 L30 20 L20 30 Z" } } }) {
        auto invalid = body;
        invalid.update(patch);
        CHECK_THROWS(profilePathNodes(invalid));
    }
}

TEST_CASE("extruded profile planes map source coordinates before operand rotation", "[authoring][profile]")
{
    const json base = { { "shape", "path" }, { "d", "M0 0 L10 0 L10 8 L0 8 Z" }, { "x", 2 }, { "y", 3 }, { "from", -2 }, { "to", 5 } };
    for (const std::string axis : { "x", "y", "z" }) {
        auto body = base;
        body["axis"] = axis;
        const auto before = body;
        const auto nodes = profilePathNodes(body);
        REQUIRE(nodes.size() == 4);
        CHECK(nodes[0]["x"] == 0);
        CHECK(nodes[0]["y"] == 0);
        const std::array<double, 3> expected = axis == "x" ? std::array<double, 3>{ 5, 2, 3 } : axis == "y" ? std::array<double, 3>{ 2, 5, 3 } : std::array<double, 3>{ 2, 3, 5 };
        CHECK(profilePlanePoint3d(body, 2, 3, 5) == expected);
        body["tilt"] = { { "x", 31 }, { "y", -22 }, { "z", 47 }, { "about", { 3, -2, 5 } } };
        CHECK(profilePlanePoint3d(body, 2, 3, 5) == profilePoint3d(body, expected));
        const auto moved = moveProfilePathPoint(body, "p0", 1, -2);
        CHECK(moved["axis"] == axis);
        CHECK(moved["tilt"] == body["tilt"]);
        CHECK(moved["from"] == -2);
        CHECK(moved["to"] == 5);
        const auto curves = profileTangents(body, "p0", "create");
        CHECK(curves["axis"] == axis);
        CHECK(curves["tilt"] == body["tilt"]);
        CHECK(profilePathNodes(curves).size() > nodes.size());
        body.erase("tilt");
        CHECK(body == before);
    }
    for (const std::string axis : { "turn", "invalid" }) {
        auto body = base;
        body["axis"] = axis;
        CHECK_THROWS(profilePathNodes(body));
        CHECK_THROWS(profilePlanePoint3d(body, 1, 2, 3));
    }
    CHECK_THROWS(profilePlanePoint3d(base, INFINITY, 2, 3));
}

TEST_CASE("selected gradient strokes retain geometry, paint metadata and neighboring fills", "[authoring]")
{
    const json layer = {
        { "shape", "path" },
        { "d", "M0 0 L100 0" },
        { "effects", json::array({ { { "type", "fill" }, { "color", "#112233" } },
                                   { { "type", "stroke" },
                                     { "width", "$strokeWidth" },
                                     { "position", "center" },
                                     { "opacity", .6 },
                                     { "linear", { { "angle", 90 }, { "relative", true }, { "repeat", 2 }, { "stops", json::array({ { 0, "{color.start}", 1 }, { 1, "#abcdef", .4 } }) } } } } }) }
    };
    const auto original = layer["effects"][1];
    const auto rotated = gradientEdit(layer, "rotate", 90, 1);
    CHECK(rotated["effects"][1]["linear"]["angle"] == 180);
    CHECK(rotated["effects"][0] == layer["effects"][0]);
    CHECK(rotated["d"] == layer["d"]);
    CHECK(rotated["effects"][1]["width"] == "$strokeWidth");
    const auto reversed = gradientEdit(layer, "reverse", 90, 1);
    CHECK(reversed["effects"][1]["linear"]["stops"][0][1] == "#abcdef");
    CHECK(reversed["effects"][1]["linear"]["stops"][0][2] == .4);
    const auto paint = linearPaint(layer, 45, false, 1);
    CHECK(paint["effects"].size() == 2);
    CHECK(paint["effects"][0] == layer["effects"][0]);
    CHECK(paint["effects"][1]["linear"]["repeat"] == 2);
    CHECK(paint["effects"][1]["linear"]["relative"] == true);
    CHECK(paint["effects"][1]["linear"]["stops"] == original["linear"]["stops"]);
    const auto faded = linearPaint(layer, 45, true, 1);
    CHECK(faded["effects"][1]["linear"]["stops"][1][2] == 0);
    CHECK(faded["effects"][1]["width"] == "$strokeWidth");
    CHECK_THROWS(gradientEdit(layer, "reverse"));
    CHECK_THROWS(linearPaint(layer, 0, false, 7));
    CHECK_THROWS(gradientEdit(layer, "rotate", 90, 7));
    auto bound = layer;
    bound["effects"][1]["linear"]["angle"] = "s.angle";
    CHECK_THROWS(linearPaint(bound, 30, false, 1));
    CHECK_THROWS(gradientEdit(bound, "rotate", 90, 1));
    auto generated = layer;
    generated["effects"][1]["linear"]["fn"] = "u => u";
    CHECK_THROWS(linearPaint(generated, 0, false, 1));
    CHECK_THROWS(gradientEdit(generated, "reverse", 90, 1));
    CHECK(gradientEdit(generated, "rotate", 90, 1)["effects"][1]["linear"]["fn"] == "u => u");
    const json conic = { { "effects", json::array({ { { "type", "fill" }, { "conic", { { "from", 25 }, { "stops", json::array({ { 0, "#ff0000" }, { 1, "#0000ff" } }) } } } } }) } };
    CHECK(gradientEdit(conic, "rotate")["effects"][0]["conic"]["from"] == 115);
    CHECK_FALSE(gradientEdit(conic, "rotate")["effects"][0]["conic"].contains("angle"));
    auto boundConic = conic;
    boundConic["effects"][0]["conic"]["from"] = "s.start";
    CHECK_THROWS(gradientEdit(boundConic, "rotate"));
    auto alpha = layer;
    alpha["effects"][1]["linear"]["stops"][1][2] = "s.alpha";
    CHECK_THROWS(linearPaint(alpha, 0, true, 1));
    CHECK(layer["effects"][1] == original);
}
