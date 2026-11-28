#include "VectorPathSet.h"
#include <catch2/catch_test_macros.hpp>
#include <type_traits>
#include <limits>
using nlohmann::json;
using Paths = ooidget::vector_path::PathSet<8>;
using PreparedPaths = ooidget::vector_path::PreparedPathSet<8>;
static_assert(std::is_trivially_copyable_v<PreparedPaths>);
static_assert(noexcept(std::declval<const PreparedPaths&>().evaluate(0, .5)));
static json pathModel()
{
    return { { "version", 1 },
             { "closed", false },
             { "selectedId", "a" },
             { "dragId", "a" },
             { "nodes", json::array({ { { "id", "a" }, { "x", .25 }, { "y", 0 }, { "inX", 0 }, { "inY", 0 }, { "outX", 0 }, { "outY", .2 }, { "hover", true } },
                                      { { "id", "b" }, { "x", .25 }, { "y", 1 }, { "inX", 0 }, { "inY", -.2 }, { "outX", 0 }, { "outY", 0 } } }) } };
}
TEST_CASE("Vector path metadata roundtrips geometry without transient editing state", "[vector-path-set]")
{
    Paths paths;
    CHECK(paths.empty());
    REQUIRE(paths.set(3, pathModel()));
    CHECK_FALSE(paths.empty());
    const auto document = paths.document();
    CHECK(document["slots"].size() == 8);
    CHECK(document["slots"][0].is_null());
    CHECK_FALSE(document["slots"][3].contains("dragId"));
    CHECK_FALSE(document["slots"][3]["nodes"][0].contains("hover"));
    Paths restored;
    REQUIRE(restored.restore(json::parse(document.dump())));
    CHECK(restored.document() == document);
}
TEST_CASE("Invalid vector path collection never partially replaces preset metadata", "[vector-path-set]")
{
    Paths paths;
    REQUIRE(paths.set(0, pathModel()));
    const auto before = paths.document();
    auto invalid = before;
    invalid["slots"][1] = pathModel();
    invalid["slots"][7] = pathModel();
    invalid["slots"][7]["nodes"][0]["x"] = 3;
    CHECK_FALSE(paths.restore(invalid));
    CHECK(paths.document() == before);
    invalid = before;
    invalid["version"] = 2;
    CHECK_FALSE(paths.restore(invalid));
    CHECK(paths.document() == before);
    invalid = before;
    invalid["slots"].push_back(nullptr);
    CHECK_FALSE(paths.restore(invalid));
    CHECK(paths.document() == before);
    CHECK_FALSE(paths.set(8, pathModel()));
    CHECK(paths.document() == before);
}
TEST_CASE("Absent legacy path metadata and explicit slot removal clear only intended geometry", "[vector-path-set]")
{
    Paths paths;
    REQUIRE(paths.set(0, pathModel()));
    REQUIRE(paths.set(7, pathModel()));
    REQUIRE(paths.set(0, nullptr));
    CHECK(paths.document()["slots"][0].is_null());
    CHECK(paths.document()["slots"][7].is_object());
    REQUIRE(paths.restore(nullptr));
    CHECK(paths.empty());
}

TEST_CASE("Prepared path collections own geometry after source documents change", "[vector-path-set]")
{
    Paths source;
    REQUIRE(source.set(0, pathModel()));
    auto closed = pathModel();
    closed["closed"] = true;
    REQUIRE(source.set(7, closed));
    auto document = source.document();
    const auto prepared = PreparedPaths::prepare(document);
    REQUIRE(prepared);
    document = nullptr;
    REQUIRE(source.restore(nullptr));
    CHECK_FALSE(prepared->empty());
    CHECK(prepared->capacity() == 8);
    REQUIRE(prepared->get(0));
    REQUIRE(prepared->get(7));
    CHECK_FALSE(prepared->get(0)->closed());
    CHECK(prepared->get(7)->closed());
    const auto open = ooidget::vector_path::PreparedPath::prepare(pathModel());
    const auto loop = ooidget::vector_path::PreparedPath::prepare(closed);
    REQUIRE(open);
    REQUIRE(loop);
    for (int i = 0; i <= 1000; i++) {
        const double position = i / 1000.;
        const auto a = prepared->evaluate(0, position), b = prepared->evaluate(7, position);
        REQUIRE(a);
        REQUIRE(b);
        CHECK(a->position.x == open->evaluate(position)->position.x);
        CHECK(a->position.y == open->evaluate(position)->position.y);
        CHECK(b->position.y == loop->evaluate(position)->position.y);
        CHECK(b->derivative.y == loop->evaluate(position)->derivative.y);
    }
}

TEST_CASE("Prepared collections reject entire malformed documents and retain empty slots", "[vector-path-set]")
{
    std::string error = "stale";
    const auto legacy = PreparedPaths::prepare(nullptr, &error);
    REQUIRE(legacy);
    CHECK(legacy->empty());
    CHECK(error.empty());
    Paths source;
    REQUIRE(source.set(0, pathModel()));
    auto document = source.document();
    document["slots"][7] = pathModel();
    document["slots"][7]["nodes"][1]["outX"] = 3;
    CHECK_FALSE(PreparedPaths::prepare(document, &error));
    CHECK_FALSE(error.empty());
    const auto valid = PreparedPaths::prepare(source.document(), &error);
    REQUIRE(valid);
    CHECK(error.empty());
    CHECK(valid->get(1) == nullptr);
    CHECK(valid->get(8) == nullptr);
    CHECK_FALSE(valid->evaluate(8, .5));
    CHECK_FALSE(valid->evaluate(0, std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(valid->evaluate(0, std::numeric_limits<double>::infinity()));
}
