#include "RenderCostReport.h"
#include <iostream>
#include <fstream>
using namespace ooidget;
using namespace ooidget::diagnostics;
using namespace ooidget_ui::trace;
static size_t checks = 0;
static void check(bool value)
{
    ++checks;
    if (!value) throw std::runtime_error("RenderCostReport regression");
}
static Event event(const std::string& host, const std::string& path, int64_t begin, int64_t end)
{ return { "host.instance", begin * 1'000'000, end * 1'000'000, 1, 0, instanceCostContext(host, path) }; }

// the sample frame: a root of two kids, a and b
static Frame sampleFrame()
{
    Frame frame;
    DrawNode root;
    root.path = "";
    DrawNode a;
    a.path = "a";
    DrawNode b;
    b.path = "b";
    root.kids = { a, b };
    frame.roots.push_back(root);
    return frame;
}

// one host's capture joined to the frame by path, an unobserved instance left unknown; that report returned
static nlohmann::json checkJoin(const Frame& frame, const std::vector<Event>& events)
{
    const auto r = renderCostReport(frame, events, "one");
    check(r["schema"] == "ooidget.render-cost-report/1" && r["inventorySchema"] == "ooidget.render-cost-inventory/1");
    check(r["instances"].size() == 3 && r["cpuCapture"]["observedInstances"] == 2);
    check(r["instances"][0]["measuredCpuMs"]["exclusive"]["total"] == 6);
    check(r["instances"][0]["measuredCpuMs"]["inclusive"]["p99"] == 10);
    check(r["instances"][1]["measuredCpuMs"]["exclusive"]["samples"] == 1);
    check(r["instances"][2]["measuredCpuMs"].is_null());
    check(r["instances"][2]["cpuTimingStatus"] == "not-observed");
    check(r["instances"][2]["rendererCoverage"].is_null());
    check(r["instances"][0]["measuredGpuMs"].is_null() && r["instances"][0]["calibratedEstimateMs"].is_null());
    const auto wrong = renderCostReport(frame, events, "missing");
    check(wrong["timingStatus"] == "unknown" && wrong["cpuCapture"]["observedInstances"] == 0);
    return r;
}

// two instances of one path: neither given the path's time; that frame returned
static Frame checkAmbiguous(const Frame& frame, const std::vector<Event>& events)
{
    auto duplicate = frame;
    duplicate.roots[0].kids[1].path = "a";
    const auto ambiguous = renderCostReport(duplicate, events, "one");
    check(ambiguous["cpuCapture"]["ambiguousInstances"] == 2);
    check(ambiguous["instances"][1]["measuredCpuMs"].is_null() && ambiguous["instances"][2]["measuredCpuMs"].is_null());
    check(ambiguous["instances"][1]["cpuTimingStatus"] == "ambiguous-instance-path");
    return duplicate;
}

// renderer coverage the host supplies, kept apart from timing, and dropped for an ambiguous path
static void checkCoverage(const Frame& frame, const Frame& duplicate, const std::vector<Event>& events, const nlohmann::json& r)
{
    nlohmann::json coverage = { { "b", { { "coveredByCache", true }, { "ownerPath", "" } } } };
    InventoryOptions options;
    options.rendererCoverage = &coverage;
    const auto covered = renderCostReport(frame, events, "one", options);
    check(covered["instances"][2]["rendererCoverage"]["coveredByCache"] == true);
    check(covered["instances"][2]["measuredCpuMs"].is_null());
    check(covered["predictionStatus"] == "uncalibrated");
    nlohmann::json ambiguousCoverage = { { "a", { { "coveredByCache", true } } } };
    options.rendererCoverage = &ambiguousCoverage;
    const auto duplicateCoverage = renderCostReport(duplicate, events, "one", options);
    check(duplicateCoverage["instances"][1]["rendererCoverage"].is_null());
    check(duplicateCoverage["instances"][2]["rendererCoverageStatus"] == "ambiguous-instance-path");
    check(r["context"]["host"] == "one");
}

// the topology-free serialization of real captured scopes, the same distributions as the join's; unavailable, not
// thrown, for an invalid capture
static void checkSerialization(const std::vector<Event>& events, const nlohmann::json& r)
{
    const auto rootContext = instanceCostContext("serialization-one", "");
    const auto childContext = instanceCostContext("serialization-one", "child");
    const auto otherContext = instanceCostContext("serialization-two", "");
    start();
    {
        Scope parent("host.instance", &rootContext);
        {
            Scope child("host.instance", &childContext);
        }
    }
    {
        Scope other("host.instance", &otherContext);
    }
    const auto serialized = instanceCpuCostReport(stop());
    check(serialized["schema"] == "ooidget.instance-cpu-costs/1");
    check(serialized["rows"].size() == 3 && serialized["hosts"].size() == 2);
    check(serialized["rows"][0]["path"] == "" && serialized["rows"][0]["host"] == "serialization-one");
    check(serialized["rows"][0]["inclusive"]["samples"] == 1 && serialized["rows"][0]["inclusive"]["p99"].is_number());
    check(serialized["rows"][0]["rendererCoverage"].is_null() && serialized["rows"][0]["measuredGpuMs"].is_null());
    check(serialized["rendererCoverageStatus"] == "unknown" && serialized["predictionStatus"] == "uncalibrated");
    check(serialized["missingContexts"] == 0);
    check(instanceCpuCostReport({})["rows"].empty());
    {
        Scope disabled("host.instance", &rootContext);
    }
    check(instanceCpuCostReport(stop())["rows"].empty());
    const auto sameSchema = instanceCpuCostReport(events);
    check(sameSchema["rows"][0]["inclusive"] == r["instances"][0]["measuredCpuMs"]["inclusive"]);
    const Event malformed{ "host.instance", 10, 1, 1, 0, rootContext };
    const auto unavailable = instanceCpuCostReport({ malformed });
    check(unavailable["status"] == "unavailable" && unavailable["rows"].is_null());
    check(unavailable["error"].is_string() && unavailable["rendererCoverageStatus"] == "unknown");
    check(serialized["status"] == "available");
}

int main(int argc, char** argv)
{
    const Frame frame = sampleFrame();
    std::vector<Event> events = { event("one", "", 0, 10), event("one", "a", 2, 6), event("two", "", 20, 30) };
    const auto r = checkJoin(frame, events);
    const Frame duplicate = checkAmbiguous(frame, events);
    checkCoverage(frame, duplicate, events, r);
    checkSerialization(events, r);
    if (argc == 2) {
        std::ofstream output(argv[1]);
        if (!output) throw std::runtime_error("Cannot create report");
        output << r.dump(2);
        if (!output) throw std::runtime_error("Cannot write report");
    }
    std::cout << checks << " checks passed: per-host CPU join, root/child costs, unknowns, ambiguous paths, coverage and no invented prediction.\n";
}
