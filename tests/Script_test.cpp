// What the budget's number stands for, and what real components use of it. Run by hand, after the tests that drive them:
//   ooidget_ui_kit_tests "[kit],[.shaper],[.script-peak]"          (Catch runs them in the order they link)
#include <catch2/catch_test_macros.hpp>
#include "WidgetScript.h"
#include <chrono>
#include <cstdio>

using namespace ooidget_ui;

TEST_CASE("script: a behaviour checked - its first problem at its line and column, none when it is an object of functions", "[script]")
{
    ooidget_ui::Script script;
    CHECK(script.check("({ click(s) { return { on: !s.on } } })").message.empty());
    const auto bad = script.check("({\n  click(s) {\n    return { on: !s.on \n  }\n})");
    CHECK_FALSE(bad.message.empty());
    CHECK(bad.line >= 4);
    CHECK(bad.line <= 5);
    const auto first = script.check("({ click(s) { return @ } })");
    CHECK(first.line == 1);
    CHECK(first.column == 22);
    CHECK(script.check("42").message == "a script must be an object of functions");
}

TEST_CASE("script: the interrupts in 50 ms of script, and the most any call has used", "[.script-peak]")
{
    const auto rate = [](const char* label, const char* body) {
        const std::string src = std::string("({ spin() { ") + body + " } })";
        const auto t0 = std::chrono::steady_clock::now();
        Script s;
        REQUIRE(s.load("k", src));
        CHECK(s.call("k", "spin", "[]").empty());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s: the budget's %u interrupts took %.1f ms: %.0f interrupts in 50 ms\n", label, kScriptBudget, ms, kScriptBudget * 50 / ms);
    };
    const unsigned peak = Script::peakInterrupts();   // (before the runaways below raise it)
    rate("an empty loop", "for (;;) {}");
    rate("objects made and summed", "for (;;) { const a = []; for (let i = 0; i < 100; ++i) a.push({ x: i, y: Math.sin(i) }); a.reduce((t, v) => t + v.x, 0) }");
    std::printf("the most interrupts of any call before them: %u of %u\n", peak, kScriptBudget);
}
