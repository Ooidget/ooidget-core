// layout.arrange: the break search, place and group, presentations, orientation and the hold while resizing
#include <catch2/catch_test_macros.hpp>
#include "Core.h"
#include "Layout.h"
#include "ComponentResolve.h"
#include "TokenResolve.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

using json = nlohmann::json;
namespace layout = ooidget::layout;

namespace {
struct Result {
    layout::Arranged a;
    std::vector<layout::Item> items;
};

Result arrange(const json& L, double w, double h, const json& items)
{
    Result r;
    for (const auto& i : items) r.items.push_back(layout::itemOf(i));
    auto C = layout::containerOf(L);
    C.arrange.orientation = layout::orientationOf(w / h, 0, false);   // (the frame's, as the host gives it)
    r.a = layout::arrangeBoxes(C, w, h, r.items);
    return r;
}
// lines as ids: "a b / c"
std::string linesOf(const Result& r)
{
    std::string s;
    for (const auto& line : r.a.lines) {
        if (!s.empty()) s += " / ";
        for (size_t k = 0; k < line.size(); ++k) s += (k ? " " : "") + r.items[line[k]].id;
    }
    return s;
}

}

TEST_CASE("arrange: the least-cost breaks, not the greedy ones", "[arrange]")
{
    // greedy: [a b] / [c d e] leaves 30 at the end of the first line; balanced lines leave none
    const json L = { { "wrap", true }, { "align", "start" }, { "arrange", { { "target", { { "weight", 0 } } } } } };
    const json items = json::array({ { { "id", "a" }, { "size", { 40, 10 } }, { "flex", 1 }, { "max", 60 } },
                                     { { "id", "b" }, { "size", { 30, 10 } } },
                                     { { "id", "c" }, { "size", { 40, 10 } }, { "flex", 1 }, { "max", 60 } },
                                     { { "id", "d" }, { "size", { 50, 10 } } },
                                     { { "id", "e" }, { "size", { 10, 10 } } } });
    const auto r = arrange(L, 100, 20, items);
    CHECK(linesOf(r) == "a b / c d e");
    CHECK(r.a.boxes[0].rect == std::array<double, 4>{ 0, 0, 60, 10 });
    CHECK(r.a.boxes[2].rect == std::array<double, 4>{ 0, 10, 40, 10 });
}

TEST_CASE("arrange: a group stays on one line; pin end; before moves a block", "[arrange]")
{
    const json L = { { "wrap", true }, { "align", "start" }, { "arrange", { { "target", { { "weight", 0 } } } } } };
    const json items = json::array({ { { "id", "a" }, { "size", { 50, 10 } } },
                                     { { "id", "b" }, { "size", { 40, 10 } }, { "group", "g" } },
                                     { { "id", "c" }, { "size", { 40, 10 } }, { "group", "g" } },
                                     { { "id", "z" }, { "size", { 10, 10 } }, { "place", { { "pin", "end" } } } },
                                     { { "id", "d" }, { "size", { 50, 10 } }, { "place", { { "before", "b" } } } } });
    const auto r = arrange(L, 100, 40, items);
    CHECK(linesOf(r) == "a d / b c z");
}

TEST_CASE("arrange: break wishes - always, avoid and costs", "[arrange]")
{
    const json L = { { "wrap", true }, { "align", "start" }, { "arrange", { { "target", { { "weight", 0 } } } } } };
    json items = json::array({ { { "id", "a" }, { "size", { 30, 10 } } }, { { "id", "b" }, { "size", { 30, 10 } } }, { { "id", "c" }, { "size", { 30, 10 } } } });
    CHECK(linesOf(arrange(L, 100, 30, items)) == "a b c");
    items[0]["place"] = { { "breakAfter", "always" } };
    CHECK(linesOf(arrange(L, 100, 30, items)) == "a / b c");
    items[0]["place"] = json::object();
    items[1]["size"] = { 60, 10 };   // (three no longer fit: the tie goes to the earlier break)
    CHECK(linesOf(arrange(L, 100, 30, items)) == "a / b c");
    items[0]["place"] = { { "breakAfter", "avoid" } };
    CHECK(linesOf(arrange(L, 100, 30, items)) == "a b / c");
}

namespace {
std::string shownOf(const Result& r)
{
    std::string s;
    for (size_t k = 0; k < r.items.size(); ++k)
        if (r.a.shown[k] > 0) s += (s.empty() ? "" : " ") + r.items[k].id + ":" + r.items[k].presentations[(size_t)r.a.shown[k]].id;
    for (size_t k = 0; k < r.items.size(); ++k)
        if (r.a.boxes[k].fade == 0) s += (s.empty() ? "" : " ") + r.items[k].id + ":removed";
    for (size_t k = 0; k < r.a.placed.size(); ++k)
        if (r.a.placed[k] > 0) s += (s.empty() ? "" : " ") + r.items[k].id + "@" + r.items[k].placements[(size_t)r.a.placed[k]].id;
    return s;
}
}

TEST_CASE("arrange: presentations chosen by cost - info against empty area, least important first", "[arrange]")
{
    const json L = { { "wrap", true }, { "align", "start" }, { "arrange", { { "target", { { "weight", 0 } } } } } };
    const auto two = [](double info) {
        return json::array({ { { "id", "full" }, { "min", { 60, 40 } }, { "prefer", { 60, 40 } } }, { { "id", "small" }, { "info", info }, { "min", { 40, 20 } }, { "prefer", { 40, 20 } } } });
    };
    // in a 100 x 40 box only one full panel fits a line: the less important gives way to its small presentation
    json items = json::array({ { { "id", "a" }, { "size", { 60, 40 } }, { "importance", 2 }, { "presentations", two(0.9) } },
                               { { "id", "b" }, { "size", { 60, 40 } }, { "importance", 1 }, { "presentations", two(0.9) } } });
    auto r = arrange(L, 100, 40, items);
    CHECK(linesOf(r) == "a b");
    CHECK(shownOf(r) == "b:small");
    // losing most of its information costs more than a second line's overflow: both full, on two lines
    items[1]["presentations"] = two(0.1);
    items[0]["presentations"] = two(0.1);
    r = arrange(L, 100, 80, items);
    CHECK(linesOf(r) == "a / b");
    CHECK(shownOf(r).empty());
}

TEST_CASE("arrange: orientation - thresholds, and the hold only while resizing", "[arrange]")
{
    using layout::orientationOf;
    CHECK(orientationOf(390.0 / 844, 0, false) == layout::Portrait);
    CHECK(orientationOf(1.0, 0, false) == layout::Square);
    CHECK(orientationOf(1.16, 0, false) == layout::Landscape);
    CHECK(orientationOf(1.16, layout::Square, true) == layout::Square);   // (not yet past 1.15 x 1.05)
    CHECK(orientationOf(1.21, layout::Square, true) == layout::Landscape);
    CHECK(orientationOf(1.12, layout::Landscape, true) == layout::Landscape);   // (not yet below 1.15 x 0.95)
    CHECK(orientationOf(1.12, layout::Landscape, false) == layout::Square);   // (no resize: no history)
}

TEST_CASE("arrange: in the core - a presentation draws its own content; ui.presentation; orientation", "[arrange]")
{
    const json leaf = { { "size", { 10, 10 } }, { "role", "button" }, { "layers", json::array() } };
    const json panel = {
        { "size", { 60, 40 } },
        { "role", "group" },
        { "layers", json::array() },
        { "children", json::array({ { { "use", "leaf" }, { "when", "ui.presentation == 'small'" } } }) },
        { "presentations",
          json::array({ { { "id", "full" }, { "min", { 60, 40 } } },
                        { { "id", "small" }, { "info", 0.9 }, { "min", { 40, 20 } } },
                        { { "id", "tall" }, { "info", 0.95 }, { "min", { 20, 40 } }, { "orientation", "portrait" }, { "children", json::array({ { { "use", "leaf" } }, { { "use", "leaf" } } }) } } }) }
    };
    const std::map<std::string, json> defs = { { "leaf", leaf }, { "panel", panel } };
    const ooidget::Core::Resolve r = [&](const std::string& n) -> const json* {
        const auto f = defs.find(n);
        return f == defs.end() ? nullptr : &f->second;
    };
    const auto kidsAt = [&](float W, float H) {
        const json root = { { "size", { W, H } },
                            { "layout", { { "wrap", true }, { "align", "start" }, { "arrange", { { "target", { { "weight", 0 } } } } } } },
                            { "children", json::array({ { { "use", "panel" }, { "importance", 2 } }, { { "use", "panel" }, { "importance", 1 } } }) } };
        ooidget::Core core;
        core.fillArea = true;
        core.stepHeadless(root, { 0, 0, W, H }, r, 0, 1, 0);
        const json tree = core.accessibility();
        std::vector<size_t> out;
        for (const auto& k : tree["children"]) out.push_back(k.value("children", json::array()).size());
        return out;
    };
    CHECK(kidsAt(100, 40) == std::vector<size_t>{ 0, 1 });   // (the second small: its own content, one leaf by ui.presentation)
    CHECK(kidsAt(40, 60) == std::vector<size_t>{ 2, 2 });   // (portrait: the tall presentation, its own children)
}

