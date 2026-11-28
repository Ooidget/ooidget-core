#include "Core.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
using json = nlohmann::json;
TEST_CASE("fallback geometry sees named reads and conservative complete scopes", "[core][scope-projection]")
{
    const json state = { { "a", 7 },
                         { "b", 19 },
                         { "hidden", 9 },
                         { "flag", false },
                         { "nullable", nullptr },
                         { "key", "a" },
                         { "nested", { { "n", 3 } } },
                         { "items", { 2, 4 } },
                         { "unrelated", std::string(100000, 'x') } };
    const std::vector<std::pair<std::string, double>> cases = { { "s.a", 7 },
                                                                { "s.nested.n+s.items[1]", 7 },
                                                                { "s.absent===undefined?11:2", 11 },
                                                                { "s.nullable===null?13:2", 13 },
                                                                { "s[s.key]", 7 },
                                                                { "s['hidden']", 9 },
                                                                { "s?.hidden", 9 },
                                                                { R"(\u0073.hidden)", 9 },
                                                                { "s.hasOwnProperty('hidden')?s.hidden:0", 9 },
                                                                { "s.propertyIsEnumerable('hidden')?s.hidden:0", 9 },
                                                                { "s.valueOf().hidden", 9 },
                                                                { "Object.getOwnPropertyDescriptor(s,'hidden').value", 9 },
                                                                { "Object.keys(s).length", double(state.size()) },
                                                                { "({...s}).hidden", 9 },
                                                                { "(function(alias){return alias.hidden})(s)", 9 },
                                                                { "Number(`${s.hidden}`)", 9 },
                                                                { "(function(){const alias=s;return alias.hidden})()", 9 } };
    const json leaf = { { "size", { 10, 10 } },
                        { "layers", json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    for (const auto& [expression, expected] : cases) {
        INFO(expression);
        json widget = { { "size", { 200, 50 } },
                        { "state", json::object() },
                        { "children", json::array({ { { "use", "leaf" }, { "frame", { { "l", "(function(value){return value})(" + expression + ")" }, { "t", 0 }, { "w", 10 }, { "h", 10 } } } } }) } };
        ooidget::Core core;
        core.state = state;
        auto resolve = [&](const std::string&) -> const json* { return &leaf; };
        auto frame = [&] { core.frame(widget, { 0, 0, 200, 50 }, resolve, 1, 1, 0); };
        frame();
        REQUIRE(core.boxes().contains("0"));
        CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(expected));
        core.state["unrelated"] = std::string(100000, 'y');
        frame();
        CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(expected));
    }
}
TEST_CASE("fallback conditions and selectors track changes and missing versus null", "[core][scope-projection]")
{
    json leaf = { { "size", { 10, 10 } },
                  { "state", { { "part", "scope-target" } } },
                  { "layers", json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    json widget = { { "size", { 200, 50 } },
                    { "state", json::object() },
                    { "children", json::array({ { { "use", "leaf" },
                                                  { "when", "(function(value){return Boolean(value)})(s.flag)" },
                                                  { "frame", { { "l", "(function(value){return value})(s.flag?s.a:s.b)" }, { "t", 0 }, { "w", 10 }, { "h", 10 } } } } }) } };
    ooidget::Core core;
    core.state = { { "flag", false }, { "a", 7 }, { "b", 19 }, { "unrelated", std::string(100000, 'x') } };
    auto resolve = [&](const std::string&) -> const json* { return &leaf; };
    auto frame = [&] { core.frame(widget, { 0, 0, 200, 50 }, resolve, 1, 1, 0); };
    frame();
    CHECK_FALSE(core.boxes().contains("0"));
    core.state["flag"] = true;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(7));
    core.state["a"] = 13;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(13));
    widget["children"][0]["frame"]["l"] = "(function(value){return value})(s.absent===undefined?23:s.absent===null?29:31)";
    core.forget();
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(23));
    core.state["absent"] = nullptr;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(29));
    core.state["absent"] = 4;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(31));
    core.state.erase("absent");
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(23));
    core.layoutAt(widget, { 0, 0, 200, 50 }, resolve, 1, 1, 0);
    core.state["a"] = 37;
    core.evaluate();
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(23));
}

TEST_CASE("fallback scope retains inherited getters and byte-budget pressure semantics", "[core][scope-projection]")
{
    const json leaf = { { "size", { 10, 10 } },
                        { "layers", json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    json widget = { { "size", { 100, 50 } },
                    { "state", { { "hidden", 7 } } },
                    { "__modules", json::array({ "Object.defineProperty(Object.prototype,'derived',{configurable:true,get(){return this.hidden*2}});" }) },
                    { "children", json::array({ { { "use", "leaf" },
                                                  { "when", "(function(value){return Boolean(value)})(s.derived)" },
                                                  { "frame", { { "l", "(function(value){return value})(s.derived)" }, { "t", 0 }, { "w", 10 }, { "h", 10 } } } } }) } };
    ooidget::Core core;
    auto resolve = [&](const std::string&) -> const json* { return &leaf; };
    auto frame = [&] { core.frame(widget, { 0, 0, 100, 50 }, resolve, 1, 1, 0); };
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(14));
    core.state["hidden"] = 9;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(18));
    core.state["derived"] = 4;
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(4));
    core.state.erase("derived");
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(18));
    core.state["derived"] = 3;
    widget["children"][0]["frame"]["l"] = "(function(){delete s.derived;return s.derived})()";
    widget["children"][0]["when"] = "(function(){delete s.derived;return Boolean(s.derived)})()";
    core.forget();
    frame();
    REQUIRE(core.boxes().contains("0"));
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(18));
    widget.erase("__modules");
    widget["children"][0].erase("when");
    for (int i = 0; i < 270; ++i) {
        widget["children"][0]["frame"]["l"] = "(function(value){return value})(s.hidden)+0*(" + std::to_string(i) + ")" + std::string(4096, ' ');
        core.forget();
        frame();
        REQUIRE(core.boxes()["0"][0].get<double>() == Catch::Approx(9));
    }
    widget["children"][0]["frame"]["l"] = "(function(value){return value})(s.hidden)" + std::string(80000, ' ');
    core.forget();
    frame();
    CHECK(core.boxes()["0"][0].get<double>() == Catch::Approx(9));
}
