#include "InstanceCost.h"
#include <cmath>
#include <iostream>
using namespace ooidget_ui::trace;
static size_t checks = 0;
static void check(bool value)
{
    ++checks;
    if (!value) throw std::runtime_error("InstanceCost regression failed");
}
static Event event(const char* name, int64_t begin, int64_t end, uint32_t thread, std::string path)
{ return { name, begin * 1'000'000, end * 1'000'000, thread, 0, instanceCostContext("test-host", path) }; }
static const InstanceCost& row(const InstanceCosts& r, const std::string& path)
{
    for (const auto& v : r.rows)
        if (v.path == path) return v;
    throw std::runtime_error("Missing row");
}
// Out-of-order capture, nested child/grandchild, unrelated effect scopes,
// second thread, and repeated invocation of the same path.
static void checkNesting()
{
    std::vector<Event> e = { event("host.instance", 3, 5, 1, "root/a/g"), event("host.instance", 0, 10, 1, "root"), event("host.instance", 2, 7, 1, "root/a"),
                             event("widget.shape", 1, 9, 1, "ignored"),   event("host.instance", 1, 9, 2, "other"), event("host.instance", 20, 24, 1, "root") };
    const auto r = instanceCosts(e);
    check(row(r, "root").exclusive.totalMs == 9);   // (10-5)+4
    check(row(r, "root").inclusive.totalMs == 14);
    check(row(r, "root/a").exclusive.totalMs == 3);
    check(row(r, "root/a/g").exclusive.totalMs == 2);
    check(row(r, "other").exclusive.totalMs == 8);
    check(row(r, "root").exclusive.samples == 2);
    check(row(r, "root").inclusive.p50Ms == 4 && row(r, "root").inclusive.p99Ms == 10);
    check(r.rows.size() == 4 && r.missingContext == 0);
    // An unidentified child still subtracts from its parent's exclusive cost.
    auto missing = event("host.instance", 2, 6, 1, "");
    missing.context.clear();
    const auto unknown = instanceCosts({ event("host.instance", 0, 10, 1, "root"), missing });
    check(unknown.missingContext == 1 && row(unknown, "root").exclusive.totalMs == 6);
    check(instanceCosts({}).rows.empty());
    const auto root = instanceCosts({ event("host.instance", 0, 10, 1, ""), event("host.instance", 2, 4, 1, "ooidget-path:") });
    check(row(root, "").exclusive.totalMs == 8 && row(root, "ooidget-path:").inclusive.totalMs == 2 && root.missingContext == 0);
}

// crossing, negative and overflowing scopes: refused
static void checkInvalid()
{
    bool crossing = false;
    try {
        instanceCosts({ event("host.instance", 0, 5, 1, "a"), event("host.instance", 3, 8, 1, "b") });
    } catch (const std::invalid_argument&) {
        crossing = true;
    }
    check(crossing);
    bool negative = false;
    try {
        instanceCosts({ event("host.instance", 5, 2, 1, "a") });
    } catch (const std::invalid_argument&) {
        negative = true;
    }
    check(negative);
    Event huge{ "host.instance", std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(), 1, 0, instanceCostContext("test-host", "") };
    bool overflow = false;
    try {
        instanceCosts({ huge });
    } catch (const std::invalid_argument&) {
        overflow = true;
    }
    check(overflow);
}

// percentiles of repeated invocations, rows per host, and a malformed context counted as missing
static void checkDistribution()
{
    std::vector<Event> percentiles;
    for (int i = 1; i <= 100; ++i) percentiles.push_back(event("host.instance", i * 200, i * 200 + i, 1, "dial"));
    const auto d = row(instanceCosts(percentiles), "dial").exclusive;
    check(d.samples == 100 && d.p50Ms == 50 && d.p95Ms == 95 && d.p99Ms == 99 && d.maxMs == 100);
    auto second = event("host.instance", 20, 25, 1, "");
    second.context = instanceCostContext("other-host", "");
    const auto hosts = instanceCosts({ event("host.instance", 0, 10, 1, ""), second });
    check(hosts.rows.size() == 2 && hosts.rows[0].host != hosts.rows[1].host);
    auto malformed = event("host.instance", 0, 1, 1, "");
    malformed.context = "ooidget-instance:99999999999999999999999:x";
    check(instanceCosts({ malformed }).missingContext == 1);
}

// real trace scopes captured and accounted; none recorded once tracing stopped
static void checkCapture()
{
    const auto actualRoot = instanceCostContext("actual-host", "");
    const auto actualChild = instanceCostContext("actual-host", "child");
    start();
    {
        Scope parent("host.instance", &actualRoot);
        {
            Scope child("host.instance", &actualChild);
        }
    }
    const auto captured = stop();
    const auto actual = instanceCosts(captured);
    check(actual.rows.size() == 2 && actual.missingContext == 0);
    check(row(actual, "").inclusive.samples == 1 && row(actual, "child").exclusive.samples == 1);
    check(row(actual, "").inclusive.totalMs >= row(actual, "child").inclusive.totalMs);
    {
        Scope disabled("host.instance", &actualRoot);
    }
    check(stop().empty());
}

int main()
{
    checkNesting();
    checkInvalid();
    checkDistribution();
    checkCapture();
    std::cout << checks << " checks passed. InstanceCost: nested exclusive/inclusive, threads, unknown context, percentiles and invalid scopes passed\n";
}
