// A script's own checks and its time ceiling; and (by hand, after the tests that drive real components) what the budget's
// number stands for and what they use of it:
//   ooidget_ui_kit_tests "[kit],[.shaper],[.script-peak]"          (Catch runs them in the order they link)
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include "ModuleCalls.h"
#include "WidgetScript.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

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

namespace {
constexpr std::chrono::milliseconds kShort{ 300 };   // (the ceiling these tests set)

std::string hog(const char* length = "100000") { return std::string("while (true) { new Array(") + length + ").fill(0) }"; }

// these tests' own time limit: a ceiling that did not hold would leave them looping for ever. Far past what they take on a
// busy machine in a debug build
class Watchdog {
public:
    Watchdog() = default;
    ~Watchdog()
    {
        {
            const std::lock_guard held(lock);
            done = true;
        }
        finished.notify_one();
        thread.join();
    }
    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

private:
    std::mutex lock;
    std::condition_variable finished;
    bool done = false;
    std::thread thread{ [this] {
        std::unique_lock held(lock);
        if (finished.wait_for(held, std::chrono::seconds(60), [this] { return done; })) return;
        std::fputs("a script was not stopped at its ceiling\n", stderr);
        std::_Exit(EXIT_FAILURE);
    } };
};
}

TEST_CASE("the script ceiling: a loop that allocates is stopped, its error named, the next call works", "[script][ceiling]")
{
    const Watchdog watchdog;
    Script script;
    script.ceiling = kShort;
    // (as it is; catching what its allocations throw, and going on or returning; in a toJSON; thrown, as its error's text is made)
    REQUIRE(script.load("t", "({ plain() { " + hog() + " }, stubborn() { while (true) { try { new Array(100000).fill(0) } catch (e) {} } }, caught() { try { " + hog() +
                                 " } catch (e) { return 'caught' } }, json() { return { toJSON() { " + hog() + " } } }, thrown() { throw { toString() { " + hog() + " } } }, one() { return 1 } })"));
    for (const char* fn : { "plain", "stubborn", "caught", "json", "thrown" }) {
        INFO(fn);
        CHECK(script.call("t", fn, "[]").empty());
        CHECK(script.lastError == kScriptCeilingError);
        CHECK(script.overBudget());
        CHECK(script.check("({})").message.empty());   // (the host's own use of the runtime before another call: given its memory)
        CHECK(script.call("t", "one", "[]") == "1");
        CHECK(script.lastError.empty());
        CHECK_FALSE(script.overBudget());
    }
}

TEST_CASE("the script ceiling: a script's top level, an expression's own source and an outline's formula are held to it", "[script][ceiling]")
{
    const Watchdog watchdog;
    Script script;
    script.ceiling = kShort;
    for (const std::string& source : { "(() => { " + hog() + " })()", "(() => { throw { toString() { " + hog() + " } } })()" }) {
        CHECK_FALSE(script.load("top", source));
        CHECK(script.lastError == kScriptCeilingError);
    }
    REQUIRE(script.load("t", "({ __edges() { " + hog() + " }, one() { return 1 } })"));
    std::vector<double> out;
    std::string deps;
    CHECK_FALSE(script.callEdges("t", 0, { 0, 0, 0, 0 }, "[{}, {}]", out, deps));
    CHECK(script.lastError == kScriptCeilingError);
    CHECK(script.callWith("t", "one", "s", "0), (() => { " + hog() + " })(", "[]").empty());   // (run as it is compiled)
    CHECK(script.lastError == kScriptCeilingError);
    CHECK(script.call("t", "one", "[]") == "1");
}

TEST_CASE("the script ceiling: a call that allocates much within its time keeps its result, and the budget still counts a plain loop", "[script][ceiling]")
{
    const Watchdog watchdog;
    Script script;
    REQUIRE(script.load("t", "({ heavy() { let n = 0; for (let i = 0; i < 50; ++i) n += new Array(100000).fill(1).length; return n }, forever() { for (;;) {} } })"));
    CHECK(script.call("t", "heavy", "[]") == "5000000");
    CHECK(script.call("t", "forever", "[]").empty());
    CHECK(script.lastError == kScriptBudgetError);
}

TEST_CASE("an application's call that loops while it allocates is stopped at its time, and the next call works", "[modules][ceiling]")
{
    const Watchdog watchdog;
    const auto module = [](const std::string& source) { return nlohmann::json{ { "module", source + "\nexport function one() { return 1 }" } }; };
    const nlohmann::json bundle{
        { "components",
          { { "m", module("export function plain() { " + hog() + " }\nexport function large() { " + hog("10000000") +
                          " }\nexport function stubborn() { while (true) { try { new Array(100000).fill(0) } catch (e) {} } }\nexport function caught() { try { " + hog() +
                          " } catch (e) { return 'caught' } }\nexport function swallow() { try { " + hog() + " } catch (e) {} }\nexport function thrown() { throw { toString() { " + hog() +
                          " } } }\nexport function deferred() { Promise.resolve().then(() => { " + hog() + " }); return 1 }") },
            { "top", module(hog()) } } }
    };
    ooidget::ModuleCalls calls(bundle, kShort);
    for (const auto& [name, fn] :
         { std::pair{ "m", "plain" }, { "m", "large" }, { "m", "stubborn" }, { "m", "caught" }, { "m", "swallow" }, { "m", "thrown" }, { "m", "deferred" }, { "top", "one" } }) {
        INFO(name << "#" << fn);
        CHECK_THROWS_WITH(calls.call(name, fn, "null"), Catch::Matchers::ContainsSubstring("stopped: it took over 300 ms"));
        CHECK(calls.call("m", "one", "null") == "1");
    }
}
