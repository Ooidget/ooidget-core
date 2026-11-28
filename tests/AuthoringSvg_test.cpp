#include "AuthoringSvg.h"
#include "Authoring.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <filesystem>
#include <fstream>
#include <cstdlib>

using nlohmann::json;
TEST_CASE("SVG paths remain editable without losing compound fills, dashes or gradients", "[authoring-svg]")
{
    const std::string source = "<g transform=\"translate(3 4) scale(2)\"><path fill=\"url(#paint)\" fill-rule=\"evenodd\" stroke-dasharray=\"2 3\" d=\"M0 0L10 0L10 10ZM2 2L2 4L4 4Z\"/></g>";
    auto paths = ooidget_ui::authoring::svgPaths(source);
    REQUIRE(paths.size() == 1);
    CHECK(paths[0]["d"].get<std::string>().find("M3 4") != std::string::npos);
    auto edited = ooidget_ui::authoring::svgPath(source, 0, "M5 6L23 4L23 24ZM7 8L7 12L11 12Z");
    CHECK(edited.find("fill-rule=\"evenodd\"") != std::string::npos);
    CHECK(edited.find("stroke-dasharray=\"2 3\"") != std::string::npos);
    CHECK(edited.find("fill=\"url(#paint)\"") != std::string::npos);
    CHECK(ooidget_ui::authoring::svgPaths(edited)[0]["d"].get<std::string>().find("M5 6") != std::string::npos);
    CHECK_THROWS(ooidget_ui::authoring::svgPath(source, 1, "M0 0L1 1"));
    CHECK_THROWS(ooidget_ui::authoring::svgPaths("<g transform=\"rotate(10)\"><path d=\"M0 0L1 1\"/></g>"));
}
using ooidget_ui::authoring::importSvg;
using ooidget_ui::authoring::exportSvg;

TEST_CASE("SVG authoring imports editable shapes with nested style and transforms", "[authoring-svg]")
{
    const auto r = importSvg(
        R"S(<svg viewBox="0 0 24 24"><g transform="translate(2 3) scale(2)" fill="#f00"><rect id="box" x="1" y="2" width="3" height="4" rx="1"/><circle cx="4" cy="5" r="2"/><path d="m1 1h3v2z"/></g></svg>)S");
    REQUIRE_FALSE(r.contains("error"));
    const auto& w = r["widget"];
    CHECK(w["size"] == json::array({ 24, 24 }));
    REQUIRE(w["layers"].size() == 3);
    CHECK(w["layers"][0]["box"] == json::array({ 4, 7, 6, 8 }));
    CHECK(w["layers"][0]["radius"] == 2);
    CHECK(w["layers"][0]["name"] == "box");
    CHECK(w["layers"][1]["shape"] == "ellipse");
    CHECK(w["layers"][2]["d"] == "M0 0 L6 0 L6 4 Z");
    CHECK(w["layers"][2]["box"] == json::array({ 4, 5, 6, 4 }));
    const auto out = exportSvg(w);
    REQUIRE_FALSE(out.contains("error"));
    const auto again = importSvg(out["svg"]);
    REQUIRE_FALSE(again.contains("error"));
    CHECK(again["widget"]["layers"].size() == 3);
}

TEST_CASE("SVG authoring converts open icon strokes into editable filled outlines", "[authoring-svg]")
{
    const std::string svg =
        R"S(<svg width="24" height="24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3 3 L12 3 L12 12"/><line x1="2" y1="20" x2="20" y2="20"/><path d="M2 10 a5 5 0 0 1 10 0"/></svg>)S";
    const auto r = importSvg(svg);
    REQUIRE_FALSE(r.contains("error"));
    CHECK(r["source"] == svg);
    REQUIRE(r["widget"]["layers"].size() == 3);
    for (const auto& l : r["widget"]["layers"]) {
        CHECK(l["shape"] == "path");
        const auto d = l["d"].get<std::string>();
        CHECK(d.back() == 'Z');
        CHECK(d.find('A') == std::string::npos);
        CHECK(l["effects"].size() == 1);
        CHECK(l["effects"][0]["type"] == "fill");
        CHECK(l["effects"][0]["colorExpr"] == "s.ink");
    }
}

TEST_CASE("SVG authoring splits mixed closed and open opaque stroke contours", "[authoring-svg]")
{
    const std::string svg =
        R"S(<svg viewBox="0 0 24 24"><g fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3 20 L7 20 L20 7 L17 4 Z M15 6 L18 9"/></g></svg>)S";
    const auto r = importSvg(svg);
    INFO(r.dump());
    REQUIRE_FALSE(r.contains("error"));
    REQUIRE(r["widget"]["layers"].size() == 2);
    const auto& closed = r["widget"]["layers"][0];
    const auto& open = r["widget"]["layers"][1];
    CHECK(closed["effects"][0]["type"] == "stroke");
    CHECK(closed["effects"][0]["width"] == 2);
    CHECK(closed["effects"][0]["position"] == "center");
    CHECK(open["effects"][0]["type"] == "fill");
    CHECK(closed["effects"][0]["colorExpr"] == "s.ink");
    CHECK(open["effects"][0]["colorExpr"] == "s.ink");
    CHECK(closed["name"] != open["name"]);
    const auto saved = exportSvg(r["widget"]);
    REQUIRE_FALSE(saved.contains("error"));
    REQUIRE_FALSE(importSvg(saved["svg"]).contains("error"));
    std::string translucent = svg;
    translucent.insert(translucent.find("stroke-width="), "stroke-opacity=\"0.5\" ");
    const auto rejected = importSvg(translucent);
    CHECK(rejected.contains("error"));
    CHECK_FALSE(rejected.contains("widget"));
    CHECK(rejected["source"] == translucent);
}

TEST_CASE("SVG authoring rejects unsupported semantics without returning a partial widget", "[authoring-svg]")
{
    for (const auto& svg : { R"S(<svg width="24" height="24"><rect width="4" height="4"/><text>lost</text></svg>)S", R"S(<svg viewBox="0 0 24 24"><path d="M0 0L2 0L2 2Z" fill="url(#g)"/></svg>)S",
                             R"S(<svg width="24" height="24"><g opacity=".5"><rect width="4" height="4"/></g></svg>)S",
                             R"S(<svg width="24" height="24"><g transform="rotate(20)"><rect width="4" height="4"/></g></svg>)S", R"S(<!DOCTYPE svg><svg width="24" height="24"/>)S" }) {
        const auto r = importSvg(svg);
        CHECK(r.contains("error"));
        CHECK_FALSE(r.contains("widget"));
        CHECK(r["source"] == svg);
        CHECK_FALSE(r["issues"].empty());
    }
}

TEST_CASE("SVG authoring normalizes smooth curves and arcs to core path commands", "[authoring-svg]")
{
    const auto r = importSvg(R"S(<svg width="100" height="100"><path fill="#abc" d="M0 0 Q10 20 20 0 T40 0 C50 10 50 20 60 0 S80 10 80 0 A10 10 0 0 1 100 0 Z"/></svg>)S");
    REQUIRE_FALSE(r.contains("error"));
    const auto d = r["widget"]["layers"][0]["d"].get<std::string>();
    CHECK(d.find('T') == std::string::npos);
    CHECK(d.find('S') == std::string::npos);
    CHECK(d.find('A') == std::string::npos);
    bool closed;
    CHECK(ooidget_ui::authoring::svg_detail::path("M0 0 Q10 20 20 0 T40 0", {}, closed).find("Q30 -20 40 0") != std::string::npos);
    CHECK(exportSvg({ { "size", { 24, 24 } }, { "layers", json::array({ { { "shape", "rect" }, { "effects", json::array({ { { "type", "fill" }, { "linear", { { "angle", 0 } } } } }) } } }) } })
              .contains("error"));
}

TEST_CASE("SVG authoring roundtrips standard linear and transparency gradients", "[authoring-svg]")
{
    const auto source = importSvg(R"S(<svg viewBox="0 0 24 24"><rect x="2" y="4" width="20" height="16" fill="#f00"/></svg>)S");
    REQUIRE_FALSE(source.contains("error"));
    for (bool transparency : { false, true }) {
        json w = source["widget"];
        w["layers"][0] = ooidget_ui::authoring::linearFill(w["layers"][0], 90, transparency);
        const auto out = exportSvg(w);
        REQUIRE_FALSE(out.contains("error"));
        const auto back = importSvg(out["svg"]);
        REQUIRE_FALSE(back.contains("error"));
        const auto& g = back["widget"]["layers"][0]["effects"][0]["linear"];
        CHECK(g["angle"].get<double>() == Catch::Approx(90));
        CHECK(g["stops"].size() == 2);
        CHECK(g["stops"][1][2] == (transparency ? 0 : 1));
    }
}

TEST_CASE("SVG authoring provides isolated source and converted icon fixtures", "[authoring-svg]")
{
    const std::string svg =
        R"S(<svg viewBox="0 0 24 24"><g fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M5 19 C9 7 15 7 19 5"/><circle cx="5" cy="19" r="2"/><circle cx="19" cy="5" r="2"/></g></svg>)S";
    const auto r = importSvg(svg);
    REQUIRE_FALSE(r.contains("error"));
    REQUIRE(r["widget"]["layers"].size() == 3);
    const auto saved = exportSvg(r["widget"]);
    REQUIRE_FALSE(saved.contains("error"));
    REQUIRE_FALSE(importSvg(saved["svg"]).contains("error"));
    if (const char* into = std::getenv("OOIDGET_SVG_FIXTURES")) {
        std::filesystem::create_directories(into);
        json fixture = { { "source", svg }, { "widget", r["widget"] }, { "exported", saved["svg"] } };
        std::ofstream(std::filesystem::path(into) / "pen-icon.json") << fixture.dump(2);
    }
}

TEST_CASE("SVG authoring reports a caller-selected icon corpus without partial imports", "[authoring-svg][corpus]")
{
    const char* corpus = std::getenv("OOIDGET_SVG_CORPUS");
    if (!corpus) return;
    json report = json::array();
    for (const auto& file : std::filesystem::directory_iterator(corpus)) {
        if (file.path().extension() != ".svg") continue;
        std::ifstream stream(file.path());
        const std::string source((std::istreambuf_iterator<char>(stream)), {});
        const auto r = importSvg(source);
        json item = { { "name", file.path().filename().string() }, { "source", source } };
        if (r.contains("error")) {
            CHECK_FALSE(r.contains("widget"));
            item["error"] = r["error"];
        } else {
            const auto saved = exportSvg(r["widget"]);
            INFO(file.path().string());
            REQUIRE_FALSE(saved.contains("error"));
            const auto again = importSvg(saved["svg"]);
            REQUIRE_FALSE(again.contains("error"));
            item["widget"] = r["widget"];
            item["exported"] = saved["svg"];
        }
        report.push_back(std::move(item));
    }
    if (const char* into = std::getenv("OOIDGET_SVG_FIXTURES")) {
        std::filesystem::create_directories(into);
        std::ofstream(std::filesystem::path(into) / "corpus.json") << report.dump(2);
    }
    REQUIRE_FALSE(report.empty());
}

TEST_CASE("SVG elements expose geometry, gradient stops and clipping without flattening", "[core][authoring-svg]")
{
    const std::string original =
        "<svg width='100' height='80' viewBox='-50 -40 100 80'><defs><radialGradient id='paint'><stop offset='0' stop-color='#fff'/><stop offset='1' stop-color='#000'/></radialGradient><clipPath id='clip'><circle r='30'/></clipPath></defs><g clip-path='url(#clip)'><circle r='40' fill='url(#paint)'/><path d='M0 0L10 20' stroke-dasharray='2 1'/></g></svg>";
    const auto nodes = ooidget_ui::authoring::svgElements(original);
    REQUIRE(nodes.size() == 10);
    CHECK(nodes[2]["kind"] == "radialGradient");
    CHECK(nodes[6]["kind"] == "circle");
    auto edited = ooidget_ui::authoring::svgAttribute(original, 6, "r", 35);
    CHECK(edited.find("r=\"35\"") != std::string::npos);
    CHECK(edited.find("stroke-dasharray='2 1'") != std::string::npos);
    CHECK(edited.find("url(#paint)") != std::string::npos);
    edited = ooidget_ui::authoring::svgAddElement(edited, 2, "stop", { { "offset", .5 }, { "stop-color", "#fa8020" } });
    CHECK(ooidget_ui::authoring::svgElements(edited).size() == 11);
    auto added = ooidget_ui::authoring::svgAddElement("<svg width=\"20\" height=\"20\"/>", 0, "defs");
    CHECK(ooidget_ui::authoring::svgElements(added).size() == 2);
    added = ooidget_ui::authoring::svgAddElement(added, 1, "radialGradient", { { "id", "paint" } });
    CHECK(ooidget_ui::authoring::svgElements(added)[2]["attrs"]["id"] == "paint");
    CHECK(ooidget_ui::authoring::svgElements(ooidget_ui::authoring::svgAttribute(original, 6, "r", nullptr))[6]["attrs"].empty());
    CHECK_THROWS(ooidget_ui::authoring::svgAddElement(original, 0, "stop"));
    CHECK_THROWS(ooidget_ui::authoring::svgAddElement(original, 2, "circle"));
    CHECK(ooidget_ui::authoring::svgElements(ooidget_ui::authoring::svgRemoveElement(edited, 3)).size() == 10);
    CHECK_THROWS(ooidget_ui::authoring::svgRemoveElement(original, 0));
    CHECK_THROWS(ooidget_ui::authoring::svgAddElement(original, 6, "circle"));
    CHECK_THROWS(ooidget_ui::authoring::svgElements("<svg><g></svg>"));
}

TEST_CASE("authoring repeated lists grows from one item without rewriting other properties", "[core][authoring]")
{
    const json original = { { "widget", { { "state", { { "dots", json::array({ { { "on", false }, { "ink", "{color.dot}" } } }) } } }, { "interaction", "keep" } } } };
    const auto grown = ooidget_ui::authoring::resizeList(original, "/widget/state/dots", 1120);
    REQUIRE(grown["widget"]["state"]["dots"].size() == 1120);
    CHECK(grown["widget"]["state"]["dots"].back() == original["widget"]["state"]["dots"][0]);
    CHECK(grown["widget"]["interaction"] == "keep");
    CHECK(ooidget_ui::authoring::resizeList(grown, "/widget/state/dots", 0)["widget"]["state"]["dots"].empty());
    CHECK_THROWS(ooidget_ui::authoring::resizeList(original, "/widget/state/dots", 8193));
    CHECK(original["widget"]["state"]["dots"].size() == 1);
}
