#include "Core.h"
#include "CorePhaseTrace.h"
#include "tests/CountingAlloc.h"
#include <iostream>
#include <future>
using namespace ooidget::diagnostics;
using namespace ooidget_ui::trace;
static int checks = 0;
void check(bool ok)
{
    ++checks;
    if (!ok) throw std::runtime_error("check " + std::to_string(checks));
}

// contexts encoded and decoded back, malformed ones refused
static void checkContexts(const CoreCaptureIdentity& a, const CoreCaptureIdentity& b)
{
    for (const auto& id : { a, b })
        for (const std::string path : { std::string(), std::string("0:子/ooidget-core-phase:") }) {
            CoreCaptureIdentity got;
            std::string p;
            check(decodeCorePhaseContext(corePhaseContext(id, path), got, p) && got == id && p == path);
        }
    for (const std::string bad : { "", "ooidget-core-phase:", "ooidget-core-phase:999999999999999999999999999:x", "ooidget-core-phase:1:a0:1:x", "ooidget-core-phase:0:0:20:18446744073709551616" }) {
        CoreCaptureIdentity got;
        std::string p;
        check(!decodeCorePhaseContext(bad, got, p));
    }
}

// a phase scope allocates nothing while tracing is off, and nothing without a capture identity while it is on (this
// starts tracing)
static void checkNoAllocation(const CoreCaptureIdentity& a)
{
    const std::string longPath(500, 'x');
    {
        CoreCaptureScope disabled(a);
        const auto count = counting_alloc::now();
        for (int i = 0; i < 1000; ++i) { CorePhaseScope phase("core.instance.build", longPath); }
        check(counting_alloc::since(count).allocations == 0);
    }
    start();
    {
        const auto count = counting_alloc::now();
        for (int i = 0; i < 1000; ++i) { CorePhaseScope phase("core.instance.build", longPath); }
        check(counting_alloc::since(count).allocations == 0);
    }
}

// capture scopes nested, unwound by an exception and kept per thread: each phase scope attributed to the identity around
// it (this stops tracing)
static void checkScopes(const CoreCaptureIdentity& a, const CoreCaptureIdentity& b)
{
    {
        CorePhaseScope missing("core.instance.build", "");
    }
    {
        CoreCaptureScope outer(a);
        {
            CorePhaseScope phase("core.instance.build", "");
            {
                CorePhaseScope child("core.instance.build", "0");
            }
        }
        try {
            CoreCaptureScope inner(b);
            CorePhaseScope phase("core.instance.build", "x");
            throw 1;
        } catch (int) {}
        {
            CorePhaseScope restored("core.instance.build", "restored");
        }
        auto job = std::async(std::launch::async, [&] {
            CorePhaseScope missing("core.instance.build", "leaked");
            CoreCaptureScope own(b);
            CorePhaseScope phase("core.instance.build", "thread");
        });
        job.get();
    }
    {
        CorePhaseScope absent("core.instance.build", "after");
    }
    auto events = stop();
    auto ca = corePhaseCosts(events, a, "core.instance.build"), cb = corePhaseCosts(events, b, "core.instance.build");
    check(ca.costs.rows.size() == 3);
    check(cb.costs.rows.size() == 2);
    check(ca.otherIdentities == 2);
    check(cb.otherIdentities == 3);
    check(ca.identity == a);
    check(ca.costs.rows[0].inclusive.totalMs >= ca.costs.rows[0].exclusive.totalMs);
    {
        CoreCaptureScope disabled(a);
        CorePhaseScope phase("core.instance.evaluate", "disabled");
    }
    check(stop().empty());
}

// a real Core frame under a capture identity: every phase recorded for it, beside the legacy scopes; its events returned
static std::vector<Event> checkCoreFrame(const CoreCaptureIdentity& a)
{
    start();
    {
        CoreCaptureScope selected(a);
        ooidget::Core core;
        using J = nlohmann::json;
        J leaf = { { "size", { 10, 10 } }, { "layers", J::array({ { { "shape", "rect" }, { "box", { 0, 0, 10, 10 } }, { "effects", J::array({ { { "type", "fill" }, { "color", "#fff" } } }) } } }) } };
        J root = { { "size", { 100, 50 } }, { "children", J::array({ { { "use", "leaf" }, { "frame", { 0, 0, 10, 10 } } }, { { "use", "leaf" }, { "frame", { 20, 0, 10, 10 } } } }) } };
        auto resolve = [&](const std::string&) -> const J* { return &leaf; };
        core.frame(root, { 0, 0, 100, 50 }, resolve, 1, 1, 0);
        check(core.error.empty());
        check(core.boxes().contains("0"));
    }
    auto events = stop();
    for (const std::string phase : { "core.instance.build", "core.instance.view", "core.instance.evaluate" }) {
        auto costs = corePhaseCosts(events, a, phase);
        check(costs.costs.rows.size() >= 3);
        check(!costs.malformedContexts);
        check(!costs.otherIdentities);
        for (const auto& row : costs.costs.rows) check(row.host == a.host && row.inclusive.samples > 0);
    }
    bool legacy = false;
    for (const auto& e : events)
        if (std::string(e.name) == "core.build" && e.context == "0") legacy = true;
    check(legacy);
    return events;
}

// nested scopes of other identities subtracted as peers; malformed, forged and crossing peers handled
static void checkNested(const CoreCaptureIdentity& a, const CoreCaptureIdentity& b)
{
    std::vector<Event> nested = { { "core.instance.build", 0, 100, 1, 0, corePhaseContext(a, "outer") },
                                  { "core.instance.build", 10, 90, 1, 1, corePhaseContext(b, "foreign") },
                                  { "core.instance.build", 20, 80, 1, 2, corePhaseContext(a, "inner") } };
    auto own = corePhaseCosts(nested, a, "core.instance.build");
    check(own.costs.rows.size() == 2);
    for (const auto& row : own.costs.rows) {
        if (row.path == "outer") check(std::abs(row.exclusive.totalMs - 0.00002) < 1e-12);
        if (row.path == "inner") check(std::abs(row.exclusive.totalMs - 0.00006) < 1e-12);
    }
    check(corePhaseCosts(nested, b, "core.instance.build").costs.rows[0].exclusive.totalMs == 0.00002);
    auto malformedNested = nested;
    malformedNested[1].context = "broken";
    auto known = corePhaseCosts(malformedNested, a, "core.instance.build");
    check(known.malformedContexts == 1 && known.costs.missingContext == 1);
    for (const auto& row : known.costs.rows)
        if (row.path == "outer") check(std::abs(row.exclusive.totalMs - 0.00002) < 1e-12);
    auto invalidPeer = malformedNested;
    invalidPeer[1].end = -1;
    bool invalidRejected = false;
    try {
        corePhaseCosts(invalidPeer, a, "core.instance.build");
    } catch (const std::invalid_argument&) {
        invalidRejected = true;
    }
    check(invalidRejected);
    auto forged = nested;
    forged[1].context = instanceCostContext(corePhaseContext(a, ""), "evil");
    auto safe = corePhaseCosts(forged, a, "core.instance.build");
    check(safe.costs.rows.size() == 2 && safe.malformedContexts == 1);
    for (const auto& row : safe.costs.rows) check(row.path != "evil");
    auto crossing = nested;
    crossing[1].context = "broken";
    crossing[1].end = 110;
    invalidRejected = false;
    try {
        corePhaseCosts(crossing, a, "core.instance.build");
    } catch (const std::invalid_argument&) {
        invalidRejected = true;
    }
    check(invalidRejected);
}

// a malformed event among the frame's counted; a scope name that is not a phase and an oversized context refused
static void checkBounds(std::vector<Event> events, const CoreCaptureIdentity& a)
{
    Event malformed{ "core.instance.build", 0, 1, 1, 0, "broken" };
    events.push_back(malformed);
    check(corePhaseCosts(events, a, "core.instance.build").malformedContexts == 1);
    bool threw = false;
    try {
        corePhaseCosts(events, a, "host.instance");
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw);
    events = { Event{ "core.instance.build", 0, 1, 1, 0, std::string((64u << 20) + 1, 'x') } };
    threw = false;
    try {
        corePhaseCosts(events, a, "core.instance.build");
    } catch (const std::length_error&) {
        threw = true;
    }
    check(threw);
}

int main()
{
    const CoreCaptureIdentity a{ "host:α", "capture:β", 17 }, b{ "", "", 0 };
    checkContexts(a, b);
    checkNoAllocation(a);
    checkScopes(a, b);
    auto events = checkCoreFrame(a);
    checkNested(a, b);
    checkBounds(std::move(events), a);
    std::cout << checks << " checks passed\n";
}
