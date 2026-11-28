#pragma once
#include "InstanceCost.h"
#include <optional>

namespace ooidget::diagnostics {
struct CoreCaptureIdentity {
    std::string host, capture;
    uint64_t frame = 0;
    bool operator==(const CoreCaptureIdentity&) const = default;
};
namespace core_capture_detail {
inline thread_local const CoreCaptureIdentity* current = nullptr;
inline void field(std::string& out, const std::string& value) { out += std::to_string(value.size()) + ":" + value; }
inline bool field(const std::string& text, size_t& offset, std::string& value)
{
    const size_t end = text.find(':', offset);
    if (end == std::string::npos) return false;
    size_t size = 0;
    const char* first = text.data() + offset;
    const char* last = text.data() + end;
    auto parsed = std::from_chars(first, last, size);
    if (parsed.ec != std::errc{} || parsed.ptr != last || size > text.size() - end - 1) return false;
    value = text.substr(end + 1, size);
    offset = end + 1 + size;
    return true;
}
}
inline const CoreCaptureIdentity* currentCoreCaptureIdentity() { return core_capture_detail::current; }
// Capture generation token only; encapsulates the existing header-only recorder.
// It is not a timestamp or a presentation/frame identifier.
inline uint32_t coreTraceCaptureGeneration() { return ooidget_ui::trace::detail::generation().load(std::memory_order_relaxed); }
// Caller-owned opt-in context. Thread-local; nesting and exception unwinding restore
// the previous identity. Does not start tracing or modify Core/document state.
class CoreCaptureScope {
    CoreCaptureIdentity identity_;
    const CoreCaptureIdentity* previous_;

public:
    explicit CoreCaptureScope(CoreCaptureIdentity identity) : identity_(std::move(identity)), previous_(core_capture_detail::current) { core_capture_detail::current = &identity_; }
    ~CoreCaptureScope() { core_capture_detail::current = previous_; }
    CoreCaptureScope(const CoreCaptureScope&) = delete;
    CoreCaptureScope& operator=(const CoreCaptureScope&) = delete;
};
inline std::string corePhaseContext(const CoreCaptureIdentity& id, const std::string& path)
{
    std::string out = "ooidget-core-phase:";
    core_capture_detail::field(out, id.host);
    core_capture_detail::field(out, id.capture);
    core_capture_detail::field(out, std::to_string(id.frame));
    out += path;
    return out;
}
inline bool decodeCorePhaseContext(const std::string& text, CoreCaptureIdentity& id, std::string& path)
{
    constexpr std::string_view prefix = "ooidget-core-phase:";
    if (!text.starts_with(prefix)) return false;
    size_t offset = prefix.size();
    CoreCaptureIdentity parsed;
    std::string frame;
    if (!core_capture_detail::field(text, offset, parsed.host) || !core_capture_detail::field(text, offset, parsed.capture) || !core_capture_detail::field(text, offset, frame)) return false;
    const auto number = std::from_chars(frame.data(), frame.data() + frame.size(), parsed.frame);
    if (number.ec != std::errc{} || number.ptr != frame.data() + frame.size()) return false;
    path = text.substr(offset);
    id = std::move(parsed);
    return true;
}
// No clock/context construction without both tracing and explicit caller context.
// Legacy Core scopes remain independently visible in raw traces.
class CorePhaseScope {
    std::string context_;
    std::optional<ooidget_ui::trace::Scope> scope_;

public:
    CorePhaseScope(const char* phase, const std::string& path)
    {
        if (ooidget_ui::trace::active() && core_capture_detail::current) {
            context_ = corePhaseContext(*core_capture_detail::current, path);
            scope_.emplace(phase, &context_);
        }
    }
    CorePhaseScope(const CorePhaseScope&) = delete;
    CorePhaseScope& operator=(const CorePhaseScope&) = delete;
};
struct CorePhaseCosts {
    CoreCaptureIdentity identity;
    std::string phase;
    ooidget_ui::trace::InstanceCosts costs;
    size_t malformedContexts = 0, otherIdentities = 0;
};
// Select exactly one caller frame and phase. Never sum overlapping phase tails.
// Unknown contexts are counted, not silently attributed to another host/frame.
inline CorePhaseCosts corePhaseCosts(const std::vector<ooidget_ui::trace::Event>& events, const CoreCaptureIdentity& identity, const std::string& phase)
{
    if (events.size() > 4'000'000) throw std::length_error("Core phase capture exceeds recorder capacity");
    if (phase != "core.instance.build" && phase != "core.instance.view" && phase != "core.instance.evaluate") throw std::invalid_argument("Unknown Core phase");
    CorePhaseCosts out;
    out.identity = identity;
    out.phase = phase;
    std::vector<ooidget_ui::trace::Event> selected;
    size_t contextBytes = 0;
    constexpr size_t maxContextBytes = 64u << 20;
    for (const auto& event : events)
        if (event.name && phase == event.name) {
            if (event.context.size() > maxContextBytes - contextBytes) throw std::length_error("Core phase context byte bound exceeded");
            contextBytes += event.context.size();
            CoreCaptureIdentity decoded;
            std::string path;
            if (!decodeCorePhaseContext(event.context, decoded, path)) {
                ++out.malformedContexts;
                selected.push_back(event);
                selected.back().context.clear();
                continue;
            }
            if (!(decoded == identity)) ++out.otherIdentities;
            // Account all valid peers before filtering: nested other hosts/frames
            // must be subtracted from the selected instance's exclusive cost.
            selected.push_back(event);
            selected.back().context = ooidget_ui::trace::instanceCostContext(corePhaseContext(decoded, ""), path);
        }
    auto all = ooidget_ui::trace::instanceCosts(selected, phase);
    out.costs.missingContext = all.missingContext;
    const std::string selectedIdentity = corePhaseContext(identity, "");
    for (auto& row : all.rows)
        if (row.host == selectedIdentity) {
            row.host = identity.host;
            out.costs.rows.push_back(std::move(row));
        }
    out.costs.domain = "Core phase CPU wall time per captured invocation; not frame/GPU/display latency";
    return out;
}
}
