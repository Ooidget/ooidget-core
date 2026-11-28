#include "Dither.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <limits>
using nlohmann::json;
TEST_CASE("gradient stops preserve native reference pixel bytes", "[core][dither][borrowed-stops]")
{
    {
        const json effect = json::parse(R"GOLDEN({"linear":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 245, 203, 199, 128, 255, 253, 251, 128, 116, 134, 148, 57,  156, 171, 189, 85,  239, 173, 165, 127, 249, 221, 219, 127,
                                                64,  77,  96,  40,  131, 154, 169, 68,  235, 143, 131, 128, 243, 189, 185, 128, 251, 239, 237, 128, 97,  112, 128, 50 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }) == expected);
        CHECK(effect == original);
    }
    {
        const json effect = json::parse(R"GOLDEN({"radial":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 119, 136, 153, 60, 245, 205, 199, 128, 229, 112, 98, 127, 151, 167, 186, 81, 241, 179, 173, 127, 170, 188, 205, 102,
                                                79,  85,  109, 42, 241, 179, 173, 128, 223, 80,  64, 128, 59,  72,  85,  39, 235, 149, 137, 128, 155, 173, 188, 84 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }) == expected);
        CHECK(effect == original);
    }
    {
        const json effect = json::parse(R"GOLDEN({"conic":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 221, 68, 52, 128, 223, 80, 62, 128, 227, 92,  76,  127, 227, 108, 96,  128, 162, 178, 195, 93, 167, 185, 203, 98,
                                                223, 72, 56, 127, 223, 90, 74, 128, 155, 171, 187, 82,  158, 173, 191, 87,  161, 180, 194, 92, 167, 185, 201, 99 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }) == expected);
        CHECK(effect == original);
    }
}
TEST_CASE("gradient stop absence and malformed input retain behavior", "[core][dither][borrowed-stops]")
{
    for (const std::string kind : { "linear", "radial", "conic" }) {
        for (const json stops : { json(), json(false), json(7), json("stops"), json::object(), json::array(), json::array({ json::array({ 0 }), json::array({ 1, 9 }) }) }) {
            const json effect = { { kind, { { "stops", stops } } } };
            const auto original = effect;
            CHECK(ooidget_ui::dither::pixels(effect, 0, 0, 8, 8, 0, 0, 2, 2, 1, { 0, 0 }) == std::vector<uint8_t>(16, 0));
            CHECK(effect == original);
        }
        const json absent = { { kind, json::object() } };
        CHECK(ooidget_ui::dither::pixels(absent, 0, 0, 8, 8, 0, 0, 2, 2, 1, { 0, 0 }) == std::vector<uint8_t>(16, 0));
        for (const auto& entry : std::vector<std::pair<json, std::string>>{ { nullptr, "null" }, { false, "boolean" }, { 7, "number" }, { "bad", "string" }, { json::array(), "array" } }) {
            const json effect = { { kind, entry.first } };
            CHECK_THROWS_WITH(ooidget_ui::dither::pixels(effect, 0, 0, 8, 8, 0, 0, 2, 2, 1, { 0, 0 }), "[json.exception.type_error.306] cannot use value() with " + entry.second);
        }
        const json wrongFrom = { { kind, { { "from", "wrong" } } } };
        CHECK_THROWS_WITH(ooidget_ui::dither::pixels(wrongFrom, 0, 0, 8, 8, 0, 0, 2, 2, 1, { 0, 0 }), "[json.exception.type_error.302] type must be number, but is string");
        for (double nonfinite : { std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN() }) {
            const json effect = { { kind, { { "from", nonfinite }, { "stops", json::array() } } } };
            CHECK(ooidget_ui::dither::pixels(effect, 0, 0, 8, 8, 0, 0, 0, 0, 1, { 0, 0 }).empty());
        }
    }
}

TEST_CASE("borrowed gradient stops preserve opaque-under reference bytes", "[core][dither][borrowed-stops]")
{
    const float under[3] = { .2f, .4f, .6f };
    {
        const json effect = json::parse(R"GOLDEN({"linear":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 148, 153, 176, 255, 153, 178, 202, 255, 66,  109, 151, 255, 85,  125, 165, 255, 145, 137, 159, 255, 150, 162, 186, 255,
                                                53,  98,  144, 255, 72,  115, 157, 255, 143, 122, 143, 255, 147, 146, 169, 255, 151, 171, 195, 255, 60,  104, 148, 255 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }, under) == expected);
        CHECK(effect == original);
    }
    {
        const json effect = json::parse(R"GOLDEN({"radial":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 67, 110, 153, 255, 149, 153, 176, 255, 140, 107, 125, 255, 83, 123, 163, 255, 146, 141, 162, 255, 98, 136, 174, 255,
                                                55, 100, 145, 255, 145, 141, 163, 255, 137, 91,  108, 255, 52, 97,  143, 255, 143, 126, 146, 255, 86, 125, 165, 255 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }, under) == expected);
        CHECK(effect == original);
    }
    {
        const json effect = json::parse(R"GOLDEN({"conic":{"angle":57.5,"from":13.25,"repeat":3,"stops":[[0,"#10203080",0.5],[0.4,"#aabbcc",0.8],[0.4,"#dd4433",1],[1,"#ffffff"]]}})GOLDEN");
        const auto original = effect;
        const std::vector<uint8_t> expected = { 136, 85, 102, 255, 137, 91, 108, 255, 139, 97,  114, 255, 140, 105, 124, 255, 91, 130, 168, 255, 95, 133, 172, 255,
                                                137, 87, 105, 255, 137, 96, 114, 255, 84,  124, 164, 255, 87,  126, 166, 255, 91, 130, 168, 255, 97, 134, 172, 255 };
        CHECK(ooidget_ui::dither::pixels(effect, -.25, 1.125, 13.5, 9.25, -1, 1, 4, 3, .5f, { 1, 7 }, under) == expected);
        CHECK(effect == original);
    }
}
