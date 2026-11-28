#pragma once
#include "Trace.h"
#include <cmath>
#include <charconv>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace ooidget_ui::trace {
// Post-capture CPU submission accounting. Only nested scopes of the selected
// name are subtracted: internal rendering/effect scopes remain in own cost.
// Percentiles describe measured invocations, not display frames or GPU work.
struct CostDistribution {
    size_t samples = 0;
    double totalMs = 0, p50Ms = 0, p95Ms = 0, p99Ms = 0, maxMs = 0;
};
struct InstanceCost {
    std::string host;
    std::string path;
    CostDistribution exclusive, inclusive;
};
struct InstanceCosts {
    std::vector<InstanceCost> rows;
    size_t missingContext = 0;
    const char* domain = "CPU submission, per captured invocation; not GPU execution or displayed frame latency";
};

inline std::string instanceCostContext(const std::string& host, const std::string& path) { return "ooidget-instance:" + std::to_string(host.size()) + ":" + host + path; }
namespace instance_cost_detail {
using Identity = std::pair<std::string, std::string>;   // (host, path)
// a measured scope and the time its nested scopes of the same name took
struct Sample {
    const Event* event;
    int64_t children = 0;
};
// one instance's measured invocations, in ms: their own time and with their nested instances'
struct Values { std::vector<double> own, subtree; };

// the host and path instanceCostContext wrote into a scope's context; false for any other context
inline bool identity(const std::string& context, Identity& out)
{
    constexpr std::string_view prefix = "ooidget-instance:";
    if (!context.starts_with(prefix)) return false;
    const size_t end = context.find(':', prefix.size());
    if (end == std::string::npos) return false;
    size_t length = 0;
    const char* first = context.data() + prefix.size();
    const char* last = context.data() + end;
    const auto parsed = std::from_chars(first, last, length);
    if (parsed.ec != std::errc{} || parsed.ptr != last || length > context.size() - end - 1) return false;
    out = { context.substr(end + 1, length), context.substr(end + 1 + length) };
    return true;
}

// the scopes of the selected name, checked, by thread; those without an instance context counted in missingContext
inline std::map<uint32_t, std::vector<const Event*>> scopesByThread(const std::vector<Event>& events, const std::string& scope, size_t& missingContext)
{
    std::map<uint32_t, std::vector<const Event*>> threads;
    for (const auto& e : events)
        if (e.name && scope == e.name) {
            if (e.end < e.begin) throw std::invalid_argument("Negative instance duration");
            if (e.begin < 0 && e.end > std::numeric_limits<int64_t>::max() + e.begin) throw std::invalid_argument("Instance duration overflow");
            Identity id;
            if (!identity(e.context, id)) ++missingContext;
            threads[e.thread].push_back(&e);
        }
    return threads;
}

// one thread's scopes, sorted outermost first, as samples each knowing the time its directly nested scopes took
inline std::vector<Sample> nestedSamples(std::vector<const Event*>& list)
{
    std::stable_sort(list.begin(), list.end(), [](const Event* a, const Event* b) {
        if (a->begin != b->begin) return a->begin < b->begin;
        if (a->end != b->end) return a->end > b->end;
        return a->depth < b->depth;
    });
    std::vector<Sample> samples;
    std::vector<size_t> stack;
    samples.reserve(list.size());
    for (const Event* e : list) {
        while (!stack.empty() && samples[stack.back()].event->end <= e->begin) stack.pop_back();
        const int64_t duration = e->end - e->begin;
        if (!stack.empty()) {
            auto& parent = samples[stack.back()];
            if (e->end > parent.event->end) throw std::invalid_argument("Crossing instance scopes on one thread");
            parent.children += duration;
        }
        samples.push_back({ e, 0 });
        stack.push_back(samples.size() - 1);
    }
    return samples;
}

// the samples' own and subtree times added to their instances' values
inline void record(const std::vector<Sample>& samples, std::map<Identity, Values>& values)
{
    for (const auto& s : samples) {
        const int64_t duration = s.event->end - s.event->begin;
        if (s.children > duration) throw std::invalid_argument("Invalid nested instance durations");
        // Missing context remains explicit; don't invent a component path.
        Identity id;
        if (!identity(s.event->context, id)) continue;
        auto& row = values[id];
        row.own.push_back(double(duration - s.children) / 1e6);
        row.subtree.push_back(double(duration) / 1e6);
    }
}

// the distribution of the times v (sorted here)
inline CostDistribution summarize(std::vector<double>& v)
{
    CostDistribution s;
    if (v.empty()) return s;
    s.samples = v.size();
    for (double x : v) s.totalMs += x;
    std::sort(v.begin(), v.end());
    const auto q = [&](double p) { return v[size_t(std::ceil(p * double(v.size()))) - 1]; };
    s.p50Ms = q(.5);
    s.p95Ms = q(.95);
    s.p99Ms = q(.99);
    s.maxMs = v.back();
    return s;
}
}

inline InstanceCosts instanceCosts(const std::vector<Event>& events, const std::string& scope = "host.instance")
{
    using namespace instance_cost_detail;
    constexpr size_t maximumEvents = 4'000'000;
    if (events.size() > maximumEvents) throw std::length_error("Instance cost capture exceeds recorder capacity");
    InstanceCosts result;
    auto threads = scopesByThread(events, scope, result.missingContext);
    std::map<Identity, Values> values;
    for (auto& [thread, list] : threads) {
        (void)thread;
        record(nestedSamples(list), values);
    }
    for (auto& [id, v] : values) result.rows.push_back({ id.first, id.second, summarize(v.own), summarize(v.subtree) });
    return result;
}
}
