// plugin/Plugins.h: plugins found, resolved by their extensions' dependencies, initialised in order, called - and the
// checks that keep each to its own names. TEST_SOLID and TEST_BAKE are tests/plugins/*.c, built as shared libraries.
#include <catch2/catch_test_macros.hpp>
#include "Plugins.h"
#include "ooidget_plugin.hpp"
#include <cstring>
#include <filesystem>

using json = nlohmann::json;
namespace fs = std::filesystem;
using ooidget::plugins::Package;
using ooidget::plugins::Plugins;

namespace {
fs::path lib(const char* name) { return fs::path(OOIDGET_TEST_PLUGINS) / name; }
#ifdef _WIN32
const char* const kSolid = "test_solid.dll";
const char* const kBake = "test_bake.dll";
#elif defined(__APPLE__)
const char* const kSolid = "libtest_solid.dylib";
const char* const kBake = "libtest_bake.dylib";
#else
const char* const kSolid = "libtest_solid.so";
const char* const kBake = "libtest_bake.so";
#endif
const Package& package(const Plugins& p, const std::string& id)
{
    for (const auto& k : p.packages())
        if (k.id == id) return k;
    FAIL("no package " << id);
    return p.packages().front();
}
}

TEST_CASE("plugins: Bake alone loads, its Solid feature off, its contribution refused for want of the point", "[plugins]")
{
    Plugins p;
    REQUIRE(p.addLibrary(lib(kBake)));
    p.start();
    const auto& bake = package(p, "org.ooidget.test.bake");
    CHECK(bake.state == Package::State::Loaded);
    REQUIRE(bake.inactive.size() == 1);
    CHECK(bake.inactive[0].rfind("TEST_BAKE.SOLID", 0) == 0);
    const auto f = p.function("TEST_BAKE.FRAMES", json::array());
    REQUIRE(f);
    CHECK((*f)["contributed"] == OO_UNSUPPORTED);
    CHECK((*f)["peers"] == "");
    CHECK((*f)["solid"] == "");
    const auto r = p.resolve({ { "extensionsUsed", json::array({ "TEST_BAKE", "TEST_SOLID" }) } });
    CHECK(r.extensions.at("TEST_BAKE").supported);
    CHECK(r.extensions.at("TEST_BAKE").features.empty());
    CHECK_FALSE(r.extensions.at("TEST_SOLID").supported);
}

TEST_CASE("plugins: with Solid, Solid first whatever the order found, Bake contributes to its point and is told", "[plugins]")
{
    Plugins p;
    REQUIRE(p.addLibrary(lib(kBake)));
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(OO_CAP_DRAW | OO_CAP_COMMANDS); });
    CHECK(p.order() == std::vector<std::string>{ "TEST_SOLID", "TEST_BAKE" });
    CHECK(package(p, "org.ooidget.test.bake").inactive.empty());
    const auto f = p.function("TEST_BAKE.FRAMES", json::array());
    REQUIRE(f);
    CHECK((*f)["contributed"] == OO_OK);
    CHECK((*f)["peers"] == "TEST_SOLID,");
    CHECK((*f)["solid"] == "1.2");
    CHECK(p.contributions("TEST_SOLID.TARGET", json::object()) == std::vector<json>{ "baked" });
    const auto t = p.command("TEST_SOLID.TARGETS", json::object());
    REQUIRE(t);
    CHECK((*t)["targets"] == 1);
    CHECK((*t)["denied"] == OO_DENIED);   // (a name not its extension's)
    CHECK(p.function("OTHER_NAME", json::array()) == std::nullopt);
    const auto r = p.resolve({ { "extensionsRequired", json::array({ { { "name", "TEST_BAKE" }, { "features", json::array({ "TEST_BAKE.SOLID" }) } } }) } });
    CHECK_FALSE(r.refused);
}

TEST_CASE("plugins: a layer kind draws as the spec's layers; an expression function computes", "[plugins]")
{
    Plugins p;
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    const auto l = p.layer("TEST_SOLID.BOX", { { "kind", "TEST_SOLID.BOX" } }, 20, 10, json::object());
    REQUIRE(l);
    CHECK((*l)[0]["box"] == json::array({ 0, 0, 20, 10 }));
    CHECK(p.function("TEST_SOLID.VOLUME", json::array({ 2, 3, 4 })) == json(24));
    CHECK(p.layer("TEST_SOLID.NONE", json::object(), 1, 1, json::object()) == std::nullopt);
    CHECK(p.layerKinds() == std::vector<std::string>{ "TEST_SOLID.BOX" });
}

TEST_CASE("plugins: a capability not granted is refused - Solid's command without OO_CAP_COMMANDS fails its registration", "[plugins]")
{
    Plugins p;
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(0); });
    const auto& solid = package(p, "org.ooidget.test.solid");
    CHECK(solid.state == Package::State::Failed);
    CHECK(solid.granted == OO_CAP_DRAW);
    CHECK(p.provided().empty());
}

TEST_CASE("plugins: what is not a plugin fails with its reason, and the rest go on", "[plugins]")
{
    Plugins p;
    CHECK_FALSE(p.addLibrary(lib("no-such-plugin.dll")));
    REQUIRE(p.addLibrary(lib(kBake)));
    p.start();
    CHECK(p.packages()[0].state == Package::State::Failed);
    CHECK_FALSE(p.packages()[0].reason.empty());
    CHECK(p.packages()[1].state == Package::State::Loaded);
}

namespace {
// a plugin linked in: TEST_PAINT requires TEST_SOLID 1.3, which the test library (1.2) does not satisfy
const OoDependency paintNeeds[] = { { "TEST_SOLID", "1.3", OO_REQUIRES } };
const OoExtensionInfo paintExt[] = { { sizeof(OoExtensionInfo), "TEST_PAINT", "1.0", paintNeeds, 1, nullptr, 0 } };
const OoPluginInfo paintInfo = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.paint", "1.0.0", paintExt, 1, OO_CAP_DRAW, OO_THREADS_ANY };
bool paintInitialised = false;
const OoPluginInfo* paintQuery(uint32_t major) { return major == OO_PLUGIN_ABI_MAJOR ? &paintInfo : nullptr; }
OoStatus paintInit(const OoHost*, const OoRegistry*, const OoPoints*)
{
    paintInitialised = true;
    return OO_OK;
}
}

TEST_CASE("plugins: a static plugin whose requirement is below its minimum is missing it, and never initialised", "[plugins]")
{
    Plugins p;
    p.addStatic(paintQuery, paintInit);
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    const auto& paint = package(p, "org.ooidget.test.paint");
    CHECK(paint.state == Package::State::Missing);
    CHECK(paint.reason == "TEST_PAINT requires TEST_SOLID 1.3");
    CHECK_FALSE(paintInitialised);
    CHECK(package(p, "org.ooidget.test.solid").state == Package::State::Loaded);
}

TEST_CASE("plugins: two providers of one extension - the higher version is used, the other superseded", "[plugins]")
{
    static const OoExtensionInfo e[] = { { sizeof(OoExtensionInfo), "TEST_SOLID", "1.5", nullptr, 0, nullptr, 0 } };
    static const OoPluginInfo info = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.solid2", "1.5.0", e, 1, OO_CAP_DRAW, OO_THREADS_MAIN };
    Plugins p;
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.addStatic([](uint32_t) { return &info; }, [](const OoHost*, const OoRegistry*, const OoPoints*) { return OoStatus(OO_OK); });
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    CHECK(package(p, "org.ooidget.test.solid").state == Package::State::Superseded);
    CHECK(p.provided().at("TEST_SOLID") == "1.5");
}

namespace {
// a plugin in C++ through ooidget_plugin.hpp: TEST_CPP 1.0, enhancing TEST_SOLID - its point read back, its peer's version
std::unique_ptr<ooidget::plugin::Registry> cpp;
const OoDependency cppDeps[] = { { "TEST_SOLID", "1.0", OO_ENHANCES } };
const OoExtensionInfo cppExt[] = { { sizeof(OoExtensionInfo), "TEST_CPP", "1.0", cppDeps, 1, nullptr, 0 } };
const OoPluginInfo cppInfo = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.cpp", "1.0.0", cppExt, 1, OO_CAP_DRAW, OO_THREADS_MAIN };
OoStatus cppInit(const OoHost* h, const OoRegistry* r, const OoPoints* p)
{
    cpp = std::make_unique<ooidget::plugin::Registry>(h, r, p);
    cpp->point("TEST_CPP", "TEST_CPP.SINK");
    cpp->contribute("TEST_CPP", "TEST_CPP.SINK", [](const json&) { return json("own"); });   // (its own point: denied - it neither requires nor enhances itself)
    cpp->function("TEST_CPP", "TEST_CPP.INFO", [](const json& args) -> ooidget::plugin::Answer {
        if (!args.is_array()) return std::nullopt;
        return json{ { "solid", cpp->peer("TEST_SOLID").value_or("") }, { "sink", cpp->contributions("TEST_CPP.SINK", json::object()).size() } };
    });
    cpp->function("TEST_CPP", "TEST_CPP.THROW", [](const json&) -> ooidget::plugin::Answer { throw std::runtime_error("no"); });
    return OO_OK;
}
}

TEST_CASE("plugins: a C++ plugin through ooidget_plugin.hpp - lambdas, its peer read through a buffer of its own, a throw a failed call", "[plugins]")
{
    Plugins p;
    p.addStatic([](uint32_t) { return &cppInfo; }, cppInit);
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    CHECK(p.function("TEST_CPP.INFO", json::array()) == json{ { "solid", "1.2" }, { "sink", 0 } });
    CHECK(p.function("TEST_CPP.THROW", json::array()) == std::nullopt);
    p.stop();
    cpp.reset();
}

TEST_CASE("plugins: started again with more - one requiring what is loaded already loads, the first kept", "[plugins]")
{
    static const OoDependency needs[] = { { "TEST_SOLID", "1.0", OO_REQUIRES } };
    static const OoExtensionInfo e[] = { { sizeof(OoExtensionInfo), "TEST_LATE", "1.0", needs, 1, nullptr, 0 } };
    static const OoPluginInfo info = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.late", "1.0.0", e, 1, OO_CAP_DRAW, OO_THREADS_MAIN };
    Plugins p;
    REQUIRE(p.addLibrary(lib(kSolid)));
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    p.addStatic([](uint32_t) { return &info; }, [](const OoHost*, const OoRegistry*, const OoPoints*) { return OoStatus(OO_OK); });
    p.start([](const Package&) { return uint32_t(OO_CAP_COMMANDS); });
    CHECK(package(p, "org.ooidget.test.late").state == Package::State::Loaded);
    CHECK(p.order() == std::vector<std::string>{ "TEST_SOLID", "TEST_LATE" });
    CHECK(p.function("TEST_SOLID.VOLUME", json::array({ 1, 2, 3 })) == json(6));
}
