#pragma once
// A whole page for the frame benches: a project bundle ({ tokens, components }, as the authoring tool's projects bundle it) by its root
// component, every child's state bound through to the root's, as an app that drives a page from its own state does.
//   OOIDGET_BENCH_BUNDLE=<bundle.json> OOIDGET_BENCH_ROOT=<component> [OOIDGET_BENCH_SETS=<token set>] [OOIDGET_BENCH_KEY=<a child's state key>]
//   [OOIDGET_BENCH_STATE=<a JSON object into the root's state>] [OOIDGET_BENCH_FRAMES=<n, 300>] [OOIDGET_BENCH_ONLY=still|moving]
#include "Core.h"
#include "TokenResolve.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace bench {

struct Page {
    nlohmann::json components, tokens, root;
    ooidget::Rect area;
    std::string moving, only;   // (the state key that moves; still or moving alone, for a profiler)
    int frames = 300;
    ooidget::Core::Resolve resolve() const
    {
        return [this](const std::string& n) -> const nlohmann::json* {
            const auto it = components.find(n);
            return it != components.end() && it->contains("widget") ? &(*it)["widget"] : nullptr;
        };
    }
};

inline const char* env(const char* name) { return std::getenv(name); }

// each child's own state the root's, bound through to it (the host moves any of it); then patch's keys too, bound to every child
inline void bindThrough(nlohmann::json& root, const nlohmann::json& components, const nlohmann::json& patch)
{
    using json = nlohmann::json;
    for (auto& entry : root["children"]) {
        const std::string use = entry.value("use", std::string());
        if (!components.contains(use) || !components[use].contains("widget")) continue;
        const json kidState = components[use]["widget"].value("state", json::object());   // (kept: items() of a temporary dangles)
        for (const auto& [k, v] : kidState.items())
            if (!root["state"].contains(k)) {
                root["state"][k] = v;
                entry["bind"][k] = k;
            }
    }
    for (const auto& [k, v] : patch.items()) {   // (the page as the app shows it)
        root["state"][k] = v;
        for (auto& entry : root["children"]) entry["bind"][k] = k;
    }
}

// the page the environment names; none when OOIDGET_BENCH_BUNDLE or OOIDGET_BENCH_ROOT is unset
inline std::optional<Page> loadPage()
{
    using json = nlohmann::json;
    const char* path = env("OOIDGET_BENCH_BUNDLE");
    const char* rootName = env("OOIDGET_BENCH_ROOT");
    if (!path || !rootName) return std::nullopt;
    std::ifstream f(path);
    std::string text((std::istreambuf_iterator<char>(f)), {});
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    const json bundle = json::parse(text);
    Page p;
    p.components = bundle.value("components", json::object());
    p.tokens = ooidget_ui::resolveTokens(bundle.value("tokens", json::object()), { env("OOIDGET_BENCH_SETS") ? env("OOIDGET_BENCH_SETS") : "" }).values;
    p.root = p.components.at(rootName).at("widget");
    bindThrough(p.root, p.components, env("OOIDGET_BENCH_STATE") ? json::parse(env("OOIDGET_BENCH_STATE")) : json::object());
    const json size = p.root.value("size", json::array({ 1000, 700 }));
    p.area = { 0, 0, size[0].get<float>(), size[1].get<float>() };
    p.moving = env("OOIDGET_BENCH_KEY") ? env("OOIDGET_BENCH_KEY") : "";
    p.only = env("OOIDGET_BENCH_ONLY") ? env("OOIDGET_BENCH_ONLY") : "";
    if (env("OOIDGET_BENCH_FRAMES")) p.frames = std::atoi(env("OOIDGET_BENCH_FRAMES"));
    return p;
}

using Clock = std::chrono::steady_clock;
inline double ms(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
inline double median(std::vector<double> v)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

// still, then with the moving key changing every frame: frame(i, moving) draws one and gives its parts' times
template <typename Frame> void runStillAndMoving(const Page& p, ooidget::Core& core, Frame&& frame)
{
    const auto run = [&](const char* name, bool move) {
        std::vector<std::vector<double>> parts;
        for (int i = 0; i < p.frames; ++i) {
            if (move) core.state[p.moving] = (i % 100) / 100.0;
            const std::vector<double> t = frame(i == p.frames - 1);
            if (parts.size() < t.size()) parts.resize(t.size());
            for (size_t k = 0; k < t.size(); ++k) parts[k].push_back(t[k]);
        }
        std::printf("%-7s", name);
        for (size_t k = 0; k < parts.size(); ++k) std::printf("%s%.3f", k ? " / " : " ", median(parts[k]));
        std::printf(" ms (median of %d)\n", p.frames);
    };
    if (p.only != "moving") run("still", false);
    if (!p.moving.empty() && p.only != "still") run("moving", true);
}

}
