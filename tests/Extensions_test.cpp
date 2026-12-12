// Extensions.h: a document's extensions resolved against what the runtime provides (the spec's Extensions page) -
// versions, requires and enhances, features, and the legacy spellings of names read as the current ones.
#include <catch2/catch_test_macros.hpp>
#include "ComponentResolve.h"
#include "Core.h"
#include "Extensions.h"

using json = nlohmann::json;
namespace ext = ooidget::ext;

namespace {
const ext::Definitions defs = ext::definitionsFromJson(json::parse(R"J({
  "ACME_SOLID": { "legacy": ["ACME_solid"], "requires": [], "enhances": [], "features": {} },
  "ACME_BAKE": { "requires": [], "enhances": [{ "name": "ACME_SOLID", "version": "1.0" }], "features": { "ACME_BAKE.SOLID": ["ACME_SOLID"] } },
  "ACME_PAINT": { "requires": [{ "name": "ACME_SOLID", "version": "1.2" }], "enhances": [], "features": {} }
})J"));
}

TEST_CASE("extensions: a version satisfies a minimum of its major, at least its minor", "[extensions]")
{
    CHECK(ext::satisfies("1.3", "1.2"));
    CHECK(ext::satisfies("1.2", "1.2"));
    CHECK_FALSE(ext::satisfies("1.1", "1.2"));
    CHECK_FALSE(ext::satisfies("2.0", "1.0"));
    CHECK(ext::satisfies("7.4", ""));
    CHECK_FALSE(ext::satisfies("x", "1.0"));
}

TEST_CASE("extensions: declarations combine across aliases and required features form a set", "[extensions]")
{
    const json doc = json::parse(R"({
        "extensionsUsed": ["ACME_solid"],
        "extensionsRequired": [
            {"name":"ACME_SOLID","version":"1.2","features":["X","Y"]},
            {"name":"ACME_solid","version":"1.0","features":["Y","Z"]}
        ]
    })");
    CHECK(ext::resolve(defs, { { "ACME_SOLID", "1.1" } }, doc).missing == std::vector<std::string>{ "ACME_SOLID" });
    CHECK(ext::resolve(defs, { { "ACME_SOLID", "1.2" } }, doc).missing == std::vector<std::string>{ "X", "Y", "Z" });
}

TEST_CASE("extensions: conflicting explicit major versions have no common provider", "[extensions]")
{
    const json doc = json::parse(R"({
        "extensionsUsed": [{"name":"ACME_SOLID","version":"2.0"}],
        "extensionsRequired": [{"name":"ACME_solid","version":"1.0"}]
    })");
    for (const auto* v : { "1.2", "2.0" }) CHECK(ext::resolve(defs, { { "ACME_SOLID", v } }, doc).refused);
}

TEST_CASE("extensions: a stricter optional consumer cannot disable a compatible dependency", "[extensions]")
{
    auto shared = defs;
    shared["ACME_A"].needs.push_back({ "ACME_SOLID", "1.5" });
    const json doc = { { "extensionsUsed", { "ACME_A" } }, { "extensionsRequired", { "ACME_PAINT" } } };
    const auto result = ext::resolve(shared, { { "ACME_SOLID", "1.2" }, { "ACME_A", "1.0" }, { "ACME_PAINT", "1.0" } }, doc);
    CHECK_FALSE(result.refused);
    CHECK_FALSE(result.extensions.at("ACME_A").supported);
    CHECK(result.extensions.at("ACME_SOLID").supported);
}

TEST_CASE("extensions: Bake alone works, with Solid it gains its feature", "[extensions]")
{
    const json doc = { { "extensionsUsed", json::array({ "ACME_SOLID", "ACME_BAKE" }) } };
    const auto alone = ext::resolve(defs, { { "ACME_BAKE", "1.0" } }, doc);
    CHECK_FALSE(alone.refused);
    CHECK(alone.extensions.at("ACME_BAKE").supported);
    CHECK(alone.extensions.at("ACME_BAKE").features.empty());
    const auto both = ext::resolve(defs, { { "ACME_BAKE", "1.0" }, { "ACME_SOLID", "1.0" } }, doc);
    CHECK(both.extensions.at("ACME_BAKE").features == std::vector<std::string>{ "ACME_BAKE.SOLID" });
}

TEST_CASE("extensions: required propagates through requires, a missing one refuses", "[extensions]")
{
    const auto r = ext::resolve(defs, { { "ACME_PAINT", "1.0" } }, { { "extensionsRequired", json::array({ "ACME_PAINT" }) } });
    CHECK(r.refused);
    CHECK(r.missing == std::vector<std::string>{ "ACME_PAINT", "ACME_SOLID" });
    CHECK(r.extensions.at("ACME_SOLID").required);
}

TEST_CASE("extensions: a legacy spelling is the same extension", "[extensions]")
{
    CHECK(ext::spelling(defs, "ACME_solid") == "ACME_SOLID");
    CHECK(ext::spelling(defs, "ACME_OTHER") == "ACME_OTHER");
    const auto r = ext::resolve(defs, { { "ACME_SOLID", "1.0" } }, { { "extensionsRequired", json::array({ "ACME_solid" }) } });
    CHECK_FALSE(r.refused);
    CHECK(r.extensions.count("ACME_SOLID") == 1);
    CHECK(r.extensions.count("ACME_solid") == 0);
}

TEST_CASE("extensions: a document respelt - its lists and data keys in the current spelling, the current data kept", "[extensions]")
{
    const json doc = json::parse(R"J({
      "extensionsUsed": ["ACME_solid", { "name": "ACME_solid", "version": "1.0" }, "ACME_BAKE"],
      "extensionsRequired": [{ "name": "ACME_solid", "version": "1.0" }],
      "extensions": { "ACME_solid": { "old": true }, "ACME_BAKE": { "frames": "f" } },
      "widget": { "layers": [{ "extensions": { "ACME_solid": { "part": 1 } } }] }
    })J");
    const json out = ext::respell(defs, doc);
    CHECK(out["extensionsUsed"] == json::parse(R"J(["ACME_SOLID", { "name": "ACME_SOLID", "version": "1.0" }, "ACME_BAKE"])J"));
    CHECK(out["extensionsRequired"][0]["name"] == "ACME_SOLID");
    CHECK(out["extensions"] == json::parse(R"J({ "ACME_SOLID": { "old": true }, "ACME_BAKE": { "frames": "f" } })J"));
    CHECK(out["widget"]["layers"][0]["extensions"] == json::parse(R"J({ "ACME_SOLID": { "part": 1 } })J"));

    const json both = { { "extensions", { { "ACME_solid", { { "v", "old" } } }, { "ACME_SOLID", { { "v", "new" } } } } } };
    CHECK(ext::respell(defs, both)["extensions"] == json::parse(R"J({ "ACME_SOLID": { "v": "new" } })J"));
}

TEST_CASE("extensions: the open extensions' legacy spellings read as the new, on load", "[extensions]")
{
    CHECK(ext::spelling({}, "OOIDGET_variants") == "OOIDGET_VARIANTS");
    const json files = {
        { "a", { { "extensionsUsed", json::array({ "OOIDGET_app" }) }, { "extensions", { { "OOIDGET_variants", { { "compact", 1 } } } } }, { "widget", { { "layers", json::array() } } } } }
    };
    const json read = ooidget_ui::resolveComponents(files).components["a"];
    CHECK(read["extensionsUsed"] == json::array({ "OOIDGET_APP" }));
    CHECK(read["extensions"].contains("OOIDGET_VARIANTS"));
    CHECK_FALSE(read["extensions"].contains("OOIDGET_variants"));
}

namespace {
// a host as a runtime's plugins would be: one layer kind, one function
struct Host final : ooidget::ExtensionHost {
    int layers = 0;
    std::optional<json> layer(const std::string& kind, const json& l, float w, float h, const json&) override
    {
        ++layers;
        if (kind != "ACME_GAUGES.BAR") return std::nullopt;
        return json::array({ { { "shape", "rect" }, { "box", json::array({ 0, 0, w * l.value("value", 0.f), h }) }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ff0000" } } }) } } });
    }
    std::optional<json> function(const std::string& name, const json& args) override
    {
        if (name == "ACME_GAUGES.TWICE" && args.size() == 1) return json(args[0].get<double>() * 2);
        return std::nullopt;
    }
    std::vector<std::string> names() const override { return { "ACME_GAUGES" }; }
};
json opsOf(ooidget::Core& c, const json& widget)
{
    const ooidget::Core::Resolve none = [](const std::string&) -> const json* { return nullptr; };
    return ooidget::toJson(c.frame(widget, { 0, 0, 100, 20 }, none, 1, 1, 0))["ops"];
}
}

TEST_CASE("extensions: a layer of an extension's kind is drawn as the spec's layers its host gives", "[extensions][drawlist]")
{
    const json widget = json::parse(R"J({ "size": [100, 20], "layers": [ { "kind": "ACME_GAUGES.BAR", "value": 0.5, "box": [0, 0, 100, 20] } ] })J");
    Host host;
    ooidget::Core c;
    c.extensions = &host;
    const json ops = opsOf(c, widget);
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["op"] == "group");
    const json inner = ops[0]["ops"];
    REQUIRE(inner.size() == 1);
    CHECK(inner[0]["op"] == "shape");
    CHECK(inner[0]["effects"][0]["color"] == "#ff0000");
    CHECK(host.layers >= 1);
}

TEST_CASE("extensions: without its host, the layer draws its fallback, or nothing", "[extensions][drawlist]")
{
    const json with = json::parse(R"J({ "size": [100, 20], "layers": [ { "kind": "ACME_GAUGES.BAR", "fallback": { "image": "bar.png" } } ] })J");
    ooidget::Core c;
    const json ops = opsOf(c, with);
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]["op"] == "group");
    CHECK(ops[0]["ops"][0]["name"] == "bar.png");
    const json without = json::parse(R"J({ "size": [100, 20], "layers": [ { "kind": "ACME_GAUGES.BAR" } ] })J");
    ooidget::Core d;
    CHECK(opsOf(d, without).empty());
    Host host;
    ooidget::Core e;
    e.extensions = &host;   // (a host that has not this kind: the fallback too)
    const json other = json::parse(R"J({ "size": [100, 20], "layers": [ { "kind": "ACME_GAUGES.DIAL", "fallback": { "image": "dial.png" } } ] })J");
    CHECK(opsOf(e, other)[0]["ops"][0]["name"] == "dial.png");
}

TEST_CASE("extensions: an extension's function in an expression - its host's value; one it has not, null", "[extensions][expressions]")
{
    const json widget = json::parse(R"J({ "size": [100, 20], "state": { "v": 4 }, "layers": [
        { "shape": "rect", "boxExpr": "[0, 0, ACME_GAUGES.TWICE(s.v * 5), 10]", "effects": [ { "type": "fill", "color": "#ffffff" } ] },
        { "shape": "rect", "boxExpr": "ACME_GAUGES.NONE() === null ? [0, 0, 7, 7] : [0, 0, 1, 1]", "effects": [ { "type": "fill", "color": "#ffffff" } ] } ] })J");
    Host host;
    ooidget::Core c;
    c.extensions = &host;
    const json ops = opsOf(c, widget);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]["rect"] == json::array({ 0, 0, 40, 10 }));
    CHECK(ops[1]["rect"] == json::array({ 0, 0, 7, 7 }));
}
