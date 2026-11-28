#pragma once
#include "DrawCostInventory.h"
#include "InstanceCost.h"
#include "CorePhaseTrace.h"
#include <array>
#include <set>

namespace ooidget::diagnostics {
inline nlohmann::json cpuCostDistributionJson(const ooidget_ui::trace::CostDistribution& d)
{ return { { "samples", d.samples }, { "total", d.totalMs }, { "p50", d.p50Ms }, { "p95", d.p95Ms }, { "p99", d.p99Ms }, { "max", d.maxMs } }; }

// Portable serialization for app trace endpoints without a topology snapshot.
// No absent instance is assigned zero time or guessed renderer coverage.
inline nlohmann::json instanceCpuCostReport(const std::vector<ooidget_ui::trace::Event>& events)
{
    using json = nlohmann::json;
    try {
        const auto costs = ooidget_ui::trace::instanceCosts(events);
        json rows = json::array();
        std::set<std::string> hosts;
        for (const auto& row : costs.rows) {
            hosts.insert(row.host);
            rows.push_back({ { "host", row.host },
                             { "path", row.path },
                             { "exclusive", cpuCostDistributionJson(row.exclusive) },
                             { "inclusive", cpuCostDistributionJson(row.inclusive) },
                             { "rendererCoverage", nullptr },
                             { "measuredGpuMs", nullptr } });
        }
        return { { "schema", "ooidget.instance-cpu-costs/1" },
                 { "status", "available" },
                 { "domain", costs.domain },
                 { "sampling", "per captured invocation" },
                 { "rows", std::move(rows) },
                 { "hosts", hosts },
                 { "missingContexts", costs.missingContext },
                 { "rendererCoverageStatus", "unknown" },
                 { "predictionStatus", "uncalibrated" },
                 { "context", { { "timingDomain", costs.domain }, { "sampling", "per captured invocation" }, { "hosts", hosts } } },
                 { "scope", "Captured CPU submission only. Missing invocations are not zero cost or cache evidence; no topology or GPU/display timing inferred." } };
    } catch (const std::exception& error) {
        // An optional new diagnostic must not discard a legacy trace response.
        // Null rows distinguish unavailable accounting from a valid empty capture.
        return { { "schema", "ooidget.instance-cpu-costs/1" },
                 { "status", "unavailable" },
                 { "domain", ooidget_ui::trace::InstanceCosts{}.domain },
                 { "rows", nullptr },
                 { "error", error.what() },
                 { "rendererCoverageStatus", "unknown" },
                 { "predictionStatus", "uncalibrated" },
                 { "scope", "Per-instance CPU accounting unavailable; existing trace event and scope totals remain separate." } };
    }
}

struct CorePhaseReportLimits { size_t maxEvents = 4'000'000, maxContextBytes = 64u << 20, maxRows = 100'000, maxRowBytes = 32u << 20; };

namespace core_phase_detail {
inline constexpr std::array<const char*, 3> names = { "core.instance.build", "core.instance.view", "core.instance.evaluate" };
// The phase events, each decoded once and grouped by phase with its normalized identity, within the limits
struct PhaseGroups {
    const CorePhaseReportLimits& limits;
    std::array<std::vector<ooidget_ui::trace::Event>, 3> grouped;
    std::array<size_t, 3> malformed{}, counts{};
    std::set<std::pair<size_t, std::string>> unique;   // (the rows so far: phase, normalized identity)
    size_t contextBytes = 0, rowBytes = 0;   // (the contexts' bytes, the rows' estimated upper bound)

    // a new row's bytes counted against the row bounds, the row then known
    void addRow(size_t phase, const CoreCaptureIdentity& identity, const std::string& path, const std::string& normalized)
    {
        if (unique.size() >= limits.maxRows) throw std::length_error("Core phase report row bound exceeded");
        // Escaped UTF-8 byte bound plus conservative fixed JSON/metric overhead.
        const size_t bytes = identity.host.size() + identity.capture.size() + path.size() + std::to_string(identity.frame).size() + std::string_view(names[phase]).size();
        if (bytes > limits.maxRowBytes / 6) throw std::length_error("Core phase report row byte bound exceeded");
        const size_t estimate = bytes * 6 + 2048;
        if (estimate > limits.maxRowBytes - rowBytes) throw std::length_error("Core phase report row byte bound exceeded");
        rowBytes += estimate;
        unique.insert({ phase, normalized });
    }
    // one event: in its phase's group when it is a phase event, ignored otherwise
    void add(const ooidget_ui::trace::Event& event)
    {
        size_t phase = 0;
        while (phase < names.size() && (!event.name || std::string_view(event.name) != names[phase])) ++phase;
        if (phase == names.size()) return;
        ++counts[phase];
        if (event.context.size() > limits.maxContextBytes - contextBytes) throw std::length_error("Core phase report context byte bound exceeded");
        contextBytes += event.context.size();
        CoreCaptureIdentity identity;
        std::string path, normalized;
        if (!decodeCorePhaseContext(event.context, identity, path)) ++malformed[phase];
        else {
            normalized = ooidget_ui::trace::instanceCostContext(corePhaseContext(identity, ""), path);
            if (!unique.contains({ phase, normalized })) addRow(phase, identity, path, normalized);
        }
        // Malformed contexts stay as interval peers with empty identity, so
        // exclusive subtraction and negative/crossing validation still apply.
        grouped[phase].push_back({ event.name, event.begin, event.end, event.thread, event.depth, std::move(normalized) });
    }
};

// a phase's accounted rows appended to rows, their original identities decoded back
inline void appendPhaseRows(const char* phase, const ooidget_ui::trace::InstanceCosts& accounted, nlohmann::json& rows)
{
    for (const auto& row : accounted.rows) {
        CoreCaptureIdentity identity;
        std::string suffix;
        if (!decodeCorePhaseContext(row.host, identity, suffix) || !suffix.empty()) throw std::logic_error("Core phase normalized identity invalid");
        rows.push_back({ { "phase", phase },
                         { "host", identity.host },
                         { "capture", identity.capture },
                         { "frame", std::to_string(identity.frame) },
                         { "path", row.path },
                         { "exclusive", cpuCostDistributionJson(row.exclusive) },
                         { "inclusive", cpuCostDistributionJson(row.inclusive) },
                         { "rendererCoverage", nullptr },
                         { "measuredGpuMs", nullptr } });
    }
}
}

// Post-capture only. Decode/group once, account ALL peer intervals per phase,
// then expose original identities. No phase-tail or frame-time summation.
inline nlohmann::json corePhaseCpuCostReport(const std::vector<ooidget_ui::trace::Event>& events, const CorePhaseReportLimits& limits = {})
{
    using json = nlohmann::json;
    using core_phase_detail::names;
    constexpr const char* domain = "Core phase CPU wall time per captured invocation; not whole-frame, GPU or displayed latency";
    try {
        if (limits.maxEvents > 4'000'000 || limits.maxContextBytes > (64u << 20) || limits.maxRows > 100'000 || limits.maxRowBytes > (32u << 20))
            throw std::invalid_argument("Core phase report limits exceed hard bounds");
        if (events.size() > limits.maxEvents) throw std::length_error("Core phase report event bound exceeded");
        core_phase_detail::PhaseGroups groups{ limits };
        for (const auto& event : events) groups.add(event);
        json rows = json::array(), phases = json::array();
        size_t relevant = 0;
        for (size_t phase = 0; phase < names.size(); ++phase) {
            const auto accounted = ooidget_ui::trace::instanceCosts(groups.grouped[phase], names[phase]);
            relevant += groups.counts[phase];
            phases.push_back({ { "phase", names[phase] },
                               { "events", groups.counts[phase] },
                               { "malformedContexts", groups.malformed[phase] },
                               { "unattributedContexts", accounted.missingContext },
                               { "observedRows", accounted.rows.size() } });
            core_phase_detail::appendPhaseRows(names[phase], accounted, rows);
        }
        json report = { { "schema", "ooidget.core-phase-cpu-costs/1" },
                        { "status", "available" },
                        { "domain", domain },
                        { "measurementStatus", rows.empty() ? (relevant ? "unattributed-or-unobserved" : "not-observed") : "measured-invocations" },
                        { "rows", std::move(rows) },
                        { "phases", std::move(phases) },
                        { "phaseContextBytes", groups.contextBytes },
                        { "estimatedRowBytesUpperBound", groups.rowBytes },
                        { "rendererCoverageStatus", "unknown" },
                        { "topologyStatus", "not-supplied" },
                        { "predictionStatus", "uncalibrated" },
                        { "context",
                          { { "timingDomain", domain },
                            { "sampling", "per captured phase invocation" },
                            { "frameIdentity", "Recorded caller/native Host-call token, not the independent frame_stats ring or displayed frame" },
                            { "overlap", "Phases may overlap; view can be nested in build. Never sum phase or component percentiles." },
                            { "captureCompleteness", "Only supplied completed events; recorder/inflight omissions remain unknown" } } },
                        { "scope", "Observed Core phase CPU only. Absent rows are unknown, not zero or cache evidence. Whole-UI frame work, GPU, input and presentation are separate measurements." } };
        // Reject invalid UTF-8 context strings here, before optional diagnostics
        // could make an otherwise valid legacy app response unserializable.
        (void)report.dump();
        return report;
    } catch (const std::exception& error) {
        return { { "schema", "ooidget.core-phase-cpu-costs/1" },
                 { "status", "unavailable" },
                 { "domain", domain },
                 { "rows", nullptr },
                 { "error", error.what() },
                 { "rendererCoverageStatus", "unknown" },
                 { "topologyStatus", "not-supplied" },
                 { "predictionStatus", "uncalibrated" },
                 { "scope", "Optional Core accounting unavailable; legacy scope/instance reports remain separate. No missing costs filled with zero." } };
    }
}

// Explicit, off-hot-path join of a topology snapshot and one host's supplied
// CPU capture. The caller owns matching capture/workload provenance. This does
// not infer frame time, cache coverage, GPU time or a calibrated prediction.
inline nlohmann::json renderCostReport(const Frame& frame, const std::vector<ooidget_ui::trace::Event>& events, const std::string& host, const InventoryOptions& options = {})
{
    using json = nlohmann::json;
    auto report = drawCostInventory(frame, options);
    const auto costs = ooidget_ui::trace::instanceCosts(events);
    std::map<std::string, const ooidget_ui::trace::InstanceCost*> measured;
    for (const auto& row : costs.rows)
        if (row.host == host) measured.emplace(row.path, &row);
    std::map<std::string, size_t> occurrences;
    for (const auto& row : report["instances"]) ++occurrences[row["path"].get<std::string>()];
    size_t observed = 0, unobserved = 0, ambiguous = 0;
    for (auto& row : report["instances"]) {
        const auto path = row["path"].get<std::string>();
        const auto found = measured.find(path);
        if (occurrences[path] > 1) {
            row["cpuTimingStatus"] = "ambiguous-instance-path";
            ++ambiguous;
            row["rendererCoverage"] = nullptr;
            row["rendererCoverageStatus"] = "ambiguous-instance-path";
        } else if (found == measured.end()) {
            row["cpuTimingStatus"] = "not-observed";
            ++unobserved;
        } else {
            row["measuredCpuMs"] = { { "exclusive", cpuCostDistributionJson(found->second->exclusive) }, { "inclusive", cpuCostDistributionJson(found->second->inclusive) } };
            row["cpuTimingStatus"] = "measured-invocations";
            ++observed;
            measured.erase(found);
        }
    }
    report["inventorySchema"] = report["schema"];
    report["schema"] = "ooidget.render-cost-report/1";
    report["timingStatus"] = observed ? "partially-measured" : "unknown";
    report["context"] = { { "host", host }, { "timingDomain", costs.domain }, { "sampling", "per captured invocation" }, { "captureMatching", "caller-supplied Frame and workload provenance" } };
    report["cpuCapture"] = { { "host", host },
                             { "domain", costs.domain },
                             { "observedInstances", observed },
                             { "unobservedInstances", unobserved },
                             { "ambiguousInstances", ambiguous },
                             { "unmatchedCapturedPaths", measured.size() },
                             { "missingContextsInWholeCapture", costs.missingContext },
                             { "scope", "Per captured invocation. Topology is the supplied Frame snapshot; caller must match capture and workload provenance." },
                             { "coverage", "Absence of a CPU scope is not zero cost or proof of a cache hit. Renderer coverage remains host-supplied." } };
    return report;
}
}
