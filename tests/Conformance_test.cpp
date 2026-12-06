// The spec's conformance suite run against the C++ core, headless, with a ratchet: tests/conformance.known.json lists what
// differs today, each with its reason. An unlisted failure fails; a listed case that passes fails until it is taken off.
// The suite is at OOIDGET_CONFORMANCE (its folder with tests/); absent, the case says so loudly and is skipped, or fails when
// OOIDGET_CONFORMANCE_REQUIRED is on (the CMake option; CI sets it).
#include <catch2/catch_test_macros.hpp>
#include "ConformanceCases.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

using json = nlohmann::json;
namespace fs = std::filesystem;

using ooidget_conformance::runCase;

TEST_CASE("conformance: the spec's suite, its differences on the ratchet", "[conformance]")
{
    const char* at = std::getenv("OOIDGET_CONFORMANCE");
    const fs::path suite = at ? fs::path(at) : fs::path(OOIDGET_CORE_SOURCE) / ".." / "ooidget-spec" / "conformance";
    if (!fs::exists(suite / "tests")) {
        const std::string why = "NO CONFORMANCE SUITE at " + suite.string() + ": check out ooidget-spec beside this repository or set OOIDGET_CONFORMANCE";
        std::fprintf(stderr, "\n*** %s: the spec's cases did NOT run ***\n", why.c_str());
#if OOIDGET_CONFORMANCE_REQUIRED
        FAIL(why);
#else
        SKIP(why);   // (configure with -DOOIDGET_CONFORMANCE_REQUIRED=ON to fail instead)
#endif
    }
    std::ifstream kf(fs::path(OOIDGET_CORE_SOURCE) / "tests" / "conformance.known.json");
    const json known = json::parse(kf);
    const json& kinds = known["kinds"];
    const json& cases = known["cases"];
    const json& prefixes = known["filesLeft"];
    size_t passed = 0, listed = 0, unsupported = 0;
    std::string unlisted, stale;
    std::set<std::string> seen;
    json results = json::object();
    for (const auto& e : fs::directory_iterator(suite / "tests")) {
        std::ifstream i(e.path());
        const json file = json::parse(i);
        const std::string stem = e.path().stem().string();
        for (const auto& c : file["cases"]) {
            const std::string kind = c.value("kind", std::string()), id = stem + "/" + c.value("name", std::string());
            if (kinds.contains(kind)) {
                ++unsupported;
                continue;
            }
            const std::string err = runCase(c);
            results[id] = err;
            const bool isListed = cases.contains(id) || prefixes.contains(stem);
            seen.insert(id);
            if (err.empty()) {
                ++passed;
                if (cases.contains(id)) stale += id + "\n";
            } else if (isListed) ++listed;
            else unlisted += id + ": " + err.substr(0, 300) + "\n";
        }
    }
    for (const auto& [id, why] : cases.items())
        if (!seen.count(id)) stale += id + " (no such case)\n";
    if (const char* to = std::getenv("OOIDGET_CONFORMANCE_OUT")) std::ofstream(to) << results.dump(1, ' ', false, json::error_handler_t::replace);   // (each case's result, for wasm/tests to compare)
    std::printf("conformance: %zu passed, %zu on the ratchet, %zu of kinds not supported\n", passed, listed, unsupported);
    INFO("unlisted:\n" << unlisted << "\nlisted but passing:\n" << stale);
    if (std::getenv("OOIDGET_CONFORMANCE_SHOW")) std::printf("UNLISTED\n%s\nSTALE\n%s", unlisted.c_str(), stale.c_str());
    CHECK(unlisted.empty());
    CHECK(stale.empty());
}
