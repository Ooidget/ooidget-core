#include "VectorPath.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <fstream>
#include <limits>
#include <type_traits>

using nlohmann::json;
using ooidget::vector_path::PreparedPath;
static_assert(std::is_trivially_copyable_v<PreparedPath>);

static json node(const char* id, double x, double y, double ix = 0, double iy = 0, double ox = 0, double oy = 0)
{ return { { "id", id }, { "x", x }, { "y", y }, { "inX", ix }, { "inY", iy }, { "outX", ox }, { "outY", oy } }; }

TEST_CASE("Prepared cubic paths preserve independent XY anchors and explicit closure", "[vector-path]")
{
    json model = { { "version", 1 }, { "closed", false }, { "nodes", json::array({ node("a", .5, 0), node("b", .5, 1) }) } };
    const auto before = model;
    std::string error;
    const auto open = PreparedPath::prepare(model, &error);
    REQUIRE(open);
    CHECK(error.empty());
    CHECK(model == before);
    CHECK(open->segmentCount() == 1);
    CHECK_FALSE(open->closed());
    const auto middle = open->evaluate(.5);
    REQUIRE(middle);
    CHECK(middle->position.x == .5);
    CHECK(middle->position.y == .5);
    CHECK(open->evaluate(-1)->position.y == 0);
    CHECK(open->evaluate(2)->position.y == 1);
    model["closed"] = true;
    const auto closed = PreparedPath::prepare(model);
    REQUIRE(closed);
    CHECK(closed->segmentCount() == 2);
    CHECK(closed->evaluate(.5)->position.y == 1);
    CHECK(closed->evaluate(1)->position.y == 0);
}

TEST_CASE("Prepared cubic geometry and derivative match an analytic parabola", "[vector-path]")
{
    // Bézier P0=(0,0),P1=(1/3,0),P2=(2/3,1/3),P3=(1,1): x=t,y=t².
    const auto path = PreparedPath::prepare({ { "version", 1 }, { "closed", false }, { "nodes", json::array({ node("a", 0, 0, 0, 0, 1.0 / 3, 0), node("b", 1, 1, -1.0 / 3, -2.0 / 3) }) } });
    REQUIRE(path);
    for (int i = 0; i <= 1000; ++i) {
        const double t = i / 1000.0;
        const auto value = path->evaluate(t);
        REQUIRE(value);
        CHECK(value->position.x == Catch::Approx(t).margin(1e-14));
        CHECK(value->position.y == Catch::Approx(t * t).margin(1e-14));
        CHECK(value->derivative.x == Catch::Approx(1).margin(1e-14));
        CHECK(value->derivative.y == Catch::Approx(2 * t).margin(1e-14));
    }
}

TEST_CASE("Prepared path rejects malformed models and invalid sample positions", "[vector-path]")
{
    const json valid = { { "version", 1 }, { "closed", true }, { "nodes", json::array({ node("a", 0, 0), node("b", 1, 1) }) } };
    for (const auto& key : { "version", "closed", "nodes" }) {
        auto bad = valid;
        bad.erase(key);
        CHECK_FALSE(PreparedPath::prepare(bad));
    }
    auto bad = valid;
    bad["nodes"][1]["id"] = "a";
    CHECK_FALSE(PreparedPath::prepare(bad));
    bad = valid;
    bad["nodes"][0]["outX"] = 3;
    CHECK_FALSE(PreparedPath::prepare(bad));
    bad = valid;
    bad["nodes"][0]["x"] = -.1;
    CHECK_FALSE(PreparedPath::prepare(bad));
    bad = valid;
    bad["nodes"][0]["id"] = std::string(65, 'a');
    CHECK_FALSE(PreparedPath::prepare(bad));
    bad = valid;
    bad["nodes"][0]["y"] = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(PreparedPath::prepare(bad));
    const auto path = PreparedPath::prepare(valid);
    REQUIRE(path);
    CHECK_FALSE(path->evaluate(std::numeric_limits<double>::infinity()));
    CHECK_FALSE(path->evaluate(std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(PreparedPath{}.evaluate(.5));
}

TEST_CASE("Native path evaluates a portable four-quarter cubic fixture", "[vector-path]")
{
    const double k = .1932996624407777;
    const json model = { { "version", 1 },
                         { "closed", true },
                         { "nodes",
                           json::array({ node("left", .15, .5, 0, -k, 0, k), node("top", .5, .85, -k, 0, k, 0), node("right", .85, .5, 0, k, 0, -k), node("bottom", .5, .15, k, 0, -k, 0) }) } };
    const auto path = PreparedPath::prepare(model);
    REQUIRE(path);
    CHECK(path->segmentCount() == 4);
    // The independent four-quarter cubic circle starts left, then top, right,
    // bottom. Its extrema remain the authored points with repeated X values.
    for (int i = 0; i < 4; ++i) {
        const auto sample = path->evaluate(i / 4.0);
        REQUIRE(sample);
        CHECK(sample->position.x == Catch::Approx(model["nodes"][i]["x"].get<double>()));
        CHECK(sample->position.y == Catch::Approx(model["nodes"][i]["y"].get<double>()));
    }
}
