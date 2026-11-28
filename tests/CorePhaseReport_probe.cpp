#include "Core.h"
#include "RenderCostReport.h"
#include <fstream>
#include <iostream>
using namespace ooidget::diagnostics;
using namespace ooidget_ui::trace;
using json = nlohmann::json;
static int checks = 0;
static void check(bool ok)
{
    ++checks;
    if (!ok) throw std::runtime_error("CorePhaseReport check " + std::to_string(checks));
}
static Event ev(const char* phase, const CoreCaptureIdentity& id, const std::string& path, int64_t a, int64_t b, uint16_t depth = 0, uint32_t thread = 1)
{ return { phase, a * 1'000'000, b * 1'000'000, thread, depth, corePhaseContext(id, path) }; }
static json row(const json& report, const char* phase, const CoreCaptureIdentity& id, const std::string& path)
{
    for (const auto& r : report.at("rows"))
        if (r["phase"] == phase && r["host"] == id.host && r["capture"] == id.capture && r["frame"] == std::to_string(id.frame) && r["path"] == path) return r;
    throw std::runtime_error("Missing expected phase row");
}

// The stages' shared capture: the phases, the caller identities, the synthetic events and their report
struct Fixture {
    const char *build = "core.instance.build", *view = "core.instance.view", *evaluate = "core.instance.evaluate";
    const CoreCaptureIdentity a{ "host:α", "capture:β", 0 }, b{ "other", "capture:β", 9 }, c{ "host:α", "next", UINT64_MAX };
    CoreCaptureIdentity nextFrame;
    std::vector<Event> events;
    json report;
};

// an empty capture: available, no rows, every phase listed
static void checkEmpty()
{
    auto empty = corePhaseCpuCostReport({});
    check(empty["status"] == "available" && empty["rows"].empty());
    check(empty["measurementStatus"] == "not-observed");
    check(empty["phases"].size() == 3);
}

// nested and peer phase events accounted per identity, leaving the events and the legacy report as they were
static void checkAccounting(Fixture& f)
{
    const auto &build = f.build, &view = f.view, &evaluate = f.evaluate;
    const auto &a = f.a, &b = f.b, &c = f.c;
    f.events = { ev(build, a, "", 0, 100), ev(build, b, "foreign", 10, 90, 1), ev(build, a, "child:子", 20, 80, 2),    ev(build, a, "", 120, 160),
                 ev(view, a, "", 1, 99),   ev(evaluate, c, "", 200, 250),      ev(evaluate, b, "thread", 0, 200, 0, 2) };
    f.nextFrame = a;
    f.nextFrame.frame = 1;
    f.events.push_back(ev(build, f.nextFrame, "", 170, 180));
    const auto& events = f.events;
    const auto original = events;
    const auto legacy = instanceCpuCostReport(events);
    f.report = corePhaseCpuCostReport(events);
    const auto& report = f.report;
    check(report["status"] == "available" && report["rows"].size() == 7);
    check(row(report, build, f.nextFrame, "")["inclusive"]["total"] == 10);
    check(report["schema"] == "ooidget.core-phase-cpu-costs/1");
    auto own = row(report, build, a, "");
    check(own["exclusive"]["total"] == 60);
    check(own["inclusive"]["total"] == 140);
    check(own["inclusive"]["samples"] == 2);
    check(own["inclusive"]["max"] == 100);
    check(own["rendererCoverage"].is_null() && own["measuredGpuMs"].is_null());
    check(row(report, build, b, "foreign")["exclusive"]["total"] == 20);
    check(row(report, build, a, "child:子")["exclusive"]["total"] == 60);
    check(row(report, view, a, "")["inclusive"]["total"] == 98);
    check(row(report, evaluate, c, "")["frame"] == "18446744073709551615");
    check(row(report, evaluate, b, "thread")["exclusive"]["total"] == 200);
    check(report["rendererCoverageStatus"] == "unknown" && report["topologyStatus"] == "not-supplied");
    check(instanceCpuCostReport(events) == legacy);
    for (size_t i = 0; i < events.size(); ++i) check(events[i].context == original[i].context && events[i].begin == original[i].begin && events[i].end == original[i].end);
}

// malformed contexts kept as unattributed interval peers; invalid intervals make the report unavailable
static void checkMalformed(const Fixture& f)
{
    const auto& build = f.build;
    const auto& events = f.events;
    const auto &a = f.a, &b = f.b;
    for (const auto& malformed : std::vector<std::string>{ "", corePhaseContext(b, "").substr(0, 15), instanceCostContext(corePhaseContext(a, ""), "forged") }) {
        auto sample = events;
        sample[1].context = malformed;
        const auto r = corePhaseCpuCostReport(sample);
        check(r["status"] == "available");
        check(row(r, build, a, "")["exclusive"]["total"] == 60);
        check(r["phases"][0]["malformedContexts"] == 1 && r["phases"][0]["unattributedContexts"] == 1);
        check(r["rows"].size() == 6);
    }
    auto bad = events;
    bad[1].context = "malformed";
    bad[1].end = -1;
    check(corePhaseCpuCostReport(bad)["status"] == "unavailable");
    bad = events;
    bad[1].context = "malformed";
    bad[1].end = 110 * 1'000'000;
    check(corePhaseCpuCostReport(bad)["rows"].is_null());
}

// unattributed captures, every limit and invalid UTF-8: available without rows, or unavailable
static void checkLimits(const Fixture& f)
{
    const auto &build = f.build, &view = f.view;
    const auto& events = f.events;
    const auto &a = f.a, &b = f.b;
    auto only = events;
    only.resize(1);
    only[0].context = "malformed";
    auto unknown = corePhaseCpuCostReport(only);
    check(unknown["status"] == "available" && unknown["rows"].empty());
    check(unknown["measurementStatus"] == "unattributed-or-unobserved");
    CorePhaseReportLimits limits;
    limits.maxEvents = 0;
    check(corePhaseCpuCostReport(events, limits)["status"] == "unavailable");
    limits = {};
    limits.maxContextBytes = events[0].context.size();
    check(corePhaseCpuCostReport(events, limits)["status"] == "unavailable");
    limits = {};
    limits.maxRows = 1;
    check(corePhaseCpuCostReport(events, limits)["status"] == "unavailable");
    limits = {};
    limits.maxRowBytes = 1;
    check(corePhaseCpuCostReport(events, limits)["status"] == "unavailable");
    limits = {};
    limits.maxEvents = 4'000'001;
    check(corePhaseCpuCostReport({}, limits)["status"] == "unavailable");
    auto invalid = events;
    invalid[0].context = corePhaseContext({ std::string(1, char(0xc3)), "capture", 1 }, "");
    check(corePhaseCpuCostReport(invalid)["status"] == "unavailable");
    check(corePhaseCpuCostReport(invalid).dump().size() > 0);
    std::vector<Event> malformedOnly = { ev(build, a, "", 0, 100), ev(build, b, "", 50, 150, 1) };
    for (auto& e : malformedOnly) e.context = "truncated";
    check(corePhaseCpuCostReport(malformedOnly)["status"] == "unavailable");
    limits = {};
    limits.maxRows = 0;
    check(corePhaseCpuCostReport(only, limits)["status"] == "available");
    std::vector<Event> crossPhase = { ev(build, a, "", 0, 10), ev(view, a, "", 0, 10) };
    limits = {};
    limits.maxContextBytes = crossPhase[0].context.size();
    check(corePhaseCpuCostReport(crossPhase, limits)["status"] == "unavailable");
}

// Real renderer scopes coexist with Core scopes; removing Core events must not alter renderer accounting.
static void checkMixed(const Fixture& f)
{
    std::vector<Event> mixed = f.events;
    mixed.push_back({ "host.instance", 0, 100'000'000, 1, 0, instanceCostContext("native-host", "") });
    mixed.push_back({ "host.instance", 10'000'000, 30'000'000, 1, 1, instanceCostContext("native-host", "child") });
    const auto rendererBefore = instanceCpuCostReport(mixed);
    check(rendererBefore["rows"].size() == 2);
    const auto mixedPhases = corePhaseCpuCostReport(mixed);
    check(mixedPhases["rows"] == f.report["rows"]);
    std::vector<Event> rendererOnly;
    for (const auto& event : mixed)
        if (std::string_view(event.name) == "host.instance") rendererOnly.push_back(event);
    check(instanceCpuCostReport(mixed) == instanceCpuCostReport(rendererOnly));
    check(instanceCpuCostReport(mixed) == rendererBefore);
    check(rendererBefore["rows"][0]["inclusive"]["samples"] == 1);
    check(mixedPhases["domain"].get<std::string>().find("not whole-frame") != std::string::npos);
    check(mixedPhases["rendererCoverageStatus"] == "unknown");
}

// Actual Core calls under separate caller identities, not a fabricated draw-list timer: the report of that capture, the
// cores' results the same as uncaptured ones'
static json checkCoreCalls(const Fixture& f)
{
    const auto &build = f.build, &view = f.view, &evaluate = f.evaluate;
    const auto &a = f.a, &b = f.b;
    ooidget::Core one, two, plainOne, plainTwo;
    json leaf = { { "size", { 10, 10 } },
                  { "state", { { "value", 1 } } },
                  { "layers", json::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "effects", json::array({ { { "type", "fill" }, { "color", "#ffffff" } } }) } } }) } };
    json widget = { { "size", { 100, 40 } },
                    { "state", { { "source", 7 } } },
                    { "children", json::array({ { { "use", "leaf" }, { "frame", { 0, 0, 10, 10 } } }, { { "use", "leaf" }, { "frame", { 20, 0, 10, 10 } } } }) } };
    auto resolve = [&](const std::string&) -> const json* { return &leaf; };
    const auto plainFrameOne = ooidget::toJson(plainOne.frame(widget, { 0, 0, 100, 40 }, resolve, 1, 1, 0));
    const auto plainFrameTwo = ooidget::toJson(plainTwo.frame(widget, { 0, 0, 100, 40 }, resolve, 1, 1, 0));
    check(stop().empty());
    start();
    {
        CoreCaptureScope capture(a);
        one.frame(widget, { 0, 0, 100, 40 }, resolve, 1, 1, 0);
    }
    {
        CoreCaptureScope capture(b);
        two.frame(widget, { 0, 0, 100, 40 }, resolve, 1, 1, 0);
    }
    const auto recorded = stop();
    auto actual = corePhaseCpuCostReport(recorded);
    check(actual["status"] == "available");
    for (const char* phase : { build, view, evaluate }) {
        check(row(actual, phase, a, "")["inclusive"]["samples"].get<size_t>() >= 1);
        check(row(actual, phase, b, "0")["inclusive"]["p99"].is_number());
    }
    check(one.state == plainOne.state && two.state == plainTwo.state);
    check(one.boxes() == plainOne.boxes() && two.boxes() == plainTwo.boxes());
    check(ooidget::toJson(one.evaluate()) == plainFrameOne && ooidget::toJson(two.evaluate()) == plainFrameTwo);
    check(one.error == plainOne.error && two.error == plainTwo.error);
    check(one.error.empty() && two.error.empty());
    {
        CoreCaptureScope capture(a);
        CorePhaseScope disabled(build, "");
    }
    check(corePhaseCpuCostReport(stop())["rows"].empty());
    return actual;
}

int main(int argc, char** argv)
{
    Fixture f;
    checkEmpty();
    checkAccounting(f);
    checkMalformed(f);
    checkLimits(f);
    checkMixed(f);
    const json actual = checkCoreCalls(f);
    if (argc == 2) {
        std::ofstream out(argv[1]);
        out << actual.dump(2);
        if (!out) throw std::runtime_error("Cannot write actual Core phase report");
    }
    std::cout << checks << " Core phase report checks passed\n";
}
