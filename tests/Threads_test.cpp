// Cores on different threads at once are the intended use (Core.h, "Threads"): what they share across the process locks inside.
// Core::uncompiled() is such a shared diagnostic - a set every Core adds to - so it is written and read from several threads
// here; a ThreadSanitizer build (-DCMAKE_CXX_FLAGS=-fsanitize=thread) reports an unlocked set.
#include "Core.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <string>
#include <thread>
#include <vector>
using json = nlohmann::json;

namespace {
// a layer whose "when" the expression compiler leaves to the script (a statement list), its text unique to the caller
std::string scriptOnlySource(int thread, int round)
{
    const std::string v = "v" + std::to_string(thread) + "_" + std::to_string(round);
    return "const " + v + " = s.show; " + v;
}
void frameWith(const std::string& when)
{
    const json leaf = { { "size", { 10, 10 } },
                        { "layers",
                          json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "when", when }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    const json widget = { { "size", { 20, 20 } },
                          { "state", { { "show", true } } },
                          { "children", json::array({ { { "use", "leaf" }, { "frame", { { "l", 0 }, { "t", 0 }, { "w", 10 }, { "h", 10 } } } } }) } };
    ooidget::Core core;
    core.state = widget["state"];
    core.frame(widget, { 0, 0, 20, 20 }, [&](const std::string&) -> const json* { return &leaf; }, 1, 1, 0);
}
}   // namespace

TEST_CASE("uncompiled(): Cores on several threads add to it and read it at once, and keep every source", "[core][threads]")
{
    constexpr int threads = 8, rounds = 12;
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([t] {
            for (int r = 0; r < rounds; ++r) {
                frameWith(scriptOnlySource(t, r));
                (void)ooidget::Core::uncompiled();   // (a reader while the others write)
            }
        });
    for (auto& th : pool) th.join();
    const auto seen = ooidget::Core::uncompiled();
    for (int t = 0; t < threads; ++t)
        for (int r = 0; r < rounds; ++r) CHECK(std::find(seen.begin(), seen.end(), scriptOnlySource(t, r)) != seen.end());
}
