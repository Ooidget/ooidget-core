# Render costs and FPS budgets

The portable Core inventory, CPU trace accounting, and budget tool are separate
so structural counts cannot accidentally become invented timing predictions.
This page defines the timing domains and acceptance requirements these tools use; the specification's own text
(https://github.com/Ooidget/ooidget-spec) does not yet carry a performance contract.

## Inspect every evaluated instance and group

```cpp
#include "DrawCostInventory.h"

// Use the Frame already evaluated for the UI being inspected.
const auto identities = core.nodes();
ooidget::diagnostics::InventoryOptions options;
options.identities = &identities;
options.deviceScale = deviceScale;
const auto inventory = ooidget::diagnostics::drawCostInventory(frame, options);
```

`instances` includes the root, ordinary children and nested layer component uses.
Rows contain parent/index/path identity, exclusive and inclusive operation and
effect counts, compositing boundaries, cache plans and conservative box-area
sums. `byDefinition` aggregates exclusive work, avoiding ancestor double counting.
Supply `visualVariant` in the identity map when a reliable visual key is known.

Shape rows also count stored coordinate scalars, vertices, contour breaks and
open/closed shape operations. Vertex totals exclude malformed odd-length
outlines, which increment `oddShapeOutlines`. Contour breaks count stored
entries, without validating their offsets. These counts distinguish a four-point
box from a long sampled curve; they do not measure tessellation, GPU vertices,
cache preparation, or time. SVG contents and custom painters remain unknown.

These are evaluated logical operations, not submitted GPU draws. Cached
descendants remain in the inventory. A renderer can supply `rendererCoverage`
by path, including actual cache hits or `coveredByCache`; planned retention does
not establish a hit. Custom painters, SVG internals, timings, calibrated estimates
and actual affected pixels remain explicitly unknown where not measured.
The native host currently exposes aggregate retained/occlusion counters and
redrawn paths, not a complete per-path coverage map. A missing trace invocation
alone does not prove `coveredByCache`: it may have been culled, omitted or outside
the capture. Leave coverage unknown without renderer evidence.
Bounds limit traversal; invalid cycles or exceeded limits throw rather than
returning a misleading partial total. Call this API for diagnostics, not on the
ordinary render path.

## Measure instance and group CPU submission

```cpp
#include "InstanceCost.h"

ooidget_ui::trace::start();
// Draw a bounded workload using the native host's host.instance scopes.
const auto events = ooidget_ui::trace::stop();
const auto costs = ooidget_ui::trace::instanceCosts(events);
```

Each row has a host identity and the actual instance path, including the empty
root path. Separate hosts with equal paths remain separate. When joining these
rows to a Core inventory, select the matching host first; the inventory paths
are relative to that Core, not globally unique across hosts. `inclusive` contains
subtree CPU submission time; `exclusive` subtracts directly nested instance
scopes, while retaining that instance's own internal effect/drawing work.
Both expose sample counts, totals, p50/p95/p99 and maximum milliseconds per
captured invocation. Do not add parent inclusive and child timings together.

Custom hosts can use `instanceCostContext(hostIdentity, path)` to encode context
and construct `trace::Scope("host.instance", &context)` around their instance
submission. Construct the context only while `trace::active()` so disabled
profiling does not allocate strings. The native hook must precede cache and
occlusion early returns to measure submissions that reuse retained pictures.

Cached descendants may have no invocation in the capture. Their absence is not
zero rendering cost; pair the inventory with renderer coverage to attribute the
cached picture submission to its owning group. Missing contexts remain explicit
unknown work. CPU submission measurements do not measure GPU execution or
input-to-photon latency. Capture overhead must be measured against an otherwise
identical unprofiled workload.

## Join structural work with one host's CPU capture

```cpp
#include "RenderCostReport.h"

// Select the host whose Core produced frame, and match the capture workload.
auto report = ooidget::diagnostics::renderCostReport(
    frame, events, selectedHost, options);
// Keep the facade's host/domain metadata and add your actual capture details.
report["context"]["applicationCapture"] = captureProvenance;
```

This optional facade uses the existing inventory and trace accounting. It leaves
unobserved or ambiguously duplicated paths without a CPU duration. Missing
invocations do not establish cache coverage. Renderer coverage remains supplied
evidence, not something inferred from a missing timing row. GPU time and
calibrated estimates remain unknown. The caller supplies build, workload,
viewport and capture provenance; matching paths alone cannot establish it.

A host's `ui_trace` tool uses the same serializer. Start a trace, run a bounded
workload, then stop it; the existing `events` and `scopes` remain available and
`instanceCosts` contains per-host/path rows using the standard metric fields.
Check `instanceCosts.status` first. An accounting failure gives `unavailable`,
an error and null rows; it does not turn missing costs into zero or discard the
legacy trace result. This requires a build containing the updated source.

## Compare a measured UI with a chosen FPS budget

```powershell
node tools/frame-budget.mjs frame-stats.json 500 0.3 render_ms
```

This requests a 500 Hz interval (2 ms), reserving 0.3 ms for other application
work. The input selects one measured timing domain, for example:

```json
{"frames":1000,"render_ms":{"samples":1000,"p50":0.6,"p95":1.1,"p99":1.4,"max":3.2}}
```

The report gives the work budget, p99 headroom, measurement context and a sampled
work-budget verdict. Exact metric sample counts are required; overall frame
counts, averages and structural counts cannot substitute for them. Exit status
is 0 for a sampled pass, 2 for exceeded/insufficient evidence, and 1 for invalid
input. A pass is not a guarantee of future frames, displayed FPS or low input
latency. Never sum component p99 values into a supposed whole-frame p99.

Raw `InstanceCost` distributions use `p50Ms`, `p95Ms`, `p99Ms` and `maxMs`;
these are not directly interchangeable with the CLI input schema. The optional
`renderCostReport` facade normalizes them to `samples`, `p50`, `p95`, `p99` and
`max` under each observed instance's `measuredCpuMs.exclusive` and `.inclusive`.
For an explicitly selected row, the normalized report can be checked directly:

```powershell
node tools/frame-budget.mjs joined-costs.json 500 0.3 instances.0.measuredCpuMs.inclusive
```

Inspect `cpuCapture.host` and the row's path and `cpuTimingStatus` before selecting
its index. This checks one instance's captured CPU invocation, not total frame work. Unknown
rows yield insufficient evidence. Do not relabel the domain `render_ms`, sum
component tails, or fill a missing tail from a mean or a different metric.

Cold preparation, warm reuse, mutation and dense/animated workloads need separate
captures. Cross-device calibrated predictions and shared-preparation optimizers
are continuing work; these APIs do not claim they are complete.

## Run the portable examples

On Linux and macOS, from this repository's root (the probes are part of the default build; run on Linux):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target ooidget_cost_inventory_probe ooidget_instance_cost_probe ooidget_render_cost_report_probe
(cd build && ./ooidget_cost_inventory_probe && ./ooidget_instance_cost_probe && ./ooidget_render_cost_report_probe synthetic-report.json)
node tools/frame-budget.mjs build/synthetic-report.json 500 0.3 instances.0.measuredCpuMs.inclusive
```

On Windows, from the workspace root, build the probes in a compatible Core build:

```powershell
cmake -S ooidget-core -B build-cost-examples -DOOIDGET_CORE_TESTS=ON
cmake --build build-cost-examples --config Release --target ooidget_cost_inventory_probe ooidget_instance_cost_probe ooidget_render_cost_report_probe
Push-Location build-cost-examples
& .\Release\ooidget_cost_inventory_probe.exe
& .\Release\ooidget_instance_cost_probe.exe
& .\Release\ooidget_render_cost_report_probe.exe synthetic-report.json
Pop-Location
```

The inventory probe evaluates real repeated Core instances and writes
`actual-core-inventory.json` in its working directory. The instance probe captures
real nested trace scopes, including the empty root, and checks disabled tracing.
Both use throwing checks that remain active in Release builds. They establish API
behavior, not native drawing speed, cache effectiveness or a calibrated predictor.
The joined-report probe also checks ambiguous identities and unknown coverage,
and optionally writes a synthetic report for exercising the budget CLI. Its
synthetic durations are test data, not measurements of your UI.
Use headers and libraries from the same compatible build when embedding the
examples; mixing older renderer/Core objects can invalidate the test.

## Optional Core phase attribution

`CorePhaseTrace.h` adds explicit caller opt-in without changing Core's object layout.
The host wraps exactly the Core calls belonging to its frame:

```cpp
using namespace ooidget::diagnostics;
ooidget_ui::trace::start();
{
    CoreCaptureScope capture({hostIdentity, captureIdentity, frameNumber});
    core.layoutAt(document, area, resolve, zoom, scale, now);
    auto frame = core.evaluate();
}
auto events = ooidget_ui::trace::stop();
auto phase = corePhaseCosts(events, {hostIdentity, captureIdentity, frameNumber},
                            "core.instance.evaluate");
```

Select `core.instance.build`, `core.instance.view` or `core.instance.evaluate`
separately. Build includes recursive build calls; evaluation includes recursive
evaluation calls. View may overlap build: never add their distributions or tails.
Each uses the existing per-invocation exclusive/inclusive CPU accounting. The
returned identity and phase record the exact selected provenance. This does not
measure whole frame work, GPU execution, presentation, or input latency.

Length-delimited UTF-8 byte identities distinguish empty roots, colons, and
Unicode paths. Context is thread-local and nested scopes restore their caller,
including exception unwinding; callers must use normal stack-scoped lifetimes.
A new thread receives no implicit parent identity. Trace without explicit context
continues to expose legacy Core scopes, and emits no new phase scopes. Disabled
tracing does not construct phase context strings or call an additional clock.
Postcapture accounting rejects more than 4 million events or 64 MiB selected-phase
context bytes. Malformed contexts and other frames/hosts are counted explicitly;
no absent node receives zero cost. Cached or skipped nodes may be unobserved.

The caller is responsible for keeping identity consistent with the actual Core
and workload. The native Host now supplies scoped identity for traced Core calls,
as described below. The additive host `ui_trace` phase report uses this
foundation. Live endpoint verification requires a matching application rebuild.
No whole-app frame timing or speedup is inferred from these phases.

Accounting retains nested foreign and malformed phase peers for interval validation
and own-time subtraction before selecting output rows. Malformed identity counts
remain explicit. View/build overlap is never silently summed.

## Native caller identity

When tracing is active, native OoidgetHost::draw supplies an automatic identity
only if no caller CoreCaptureScope exists. The host uses its existing unique
picture key, a recorder generation capture token, and a monotonically increasing
process-local frame token. Raw host.coreFrame.draw scopes contain the same
length-delimited identity as their Core phase events. These identify CPU work
within that complete draw call; they do not establish displayed frames.

OoidgetHost::layout creates a separate host.coreFrame.layout identity for its
headless layout/motion step. It does not run evaluation or paint. Its token is
not automatically attached to a later inherited Core::evaluate call. Private
paintFrame adds no new identity. Callers coordinating split operations must
supply an explicit CoreCaptureScope around the desired calls; the native host
preserves that override. Raw host.instance paint scopes retain their existing
protocol and meaning. No app endpoint automatically joins these records yet.

currentCoreCaptureIdentity() observes the caller's current context without
copying it. coreTraceCaptureGeneration() encapsulates the existing header-only
recorder generation; it is a capture token, not a clock. No automatic identities,
frame-counter updates, strings, maps, or extra clocks occur with tracing disabled.

## Serialize Core phases through app tools

`corePhaseCpuCostReport(events)` in `RenderCostReport.h` produces
`ooidget.core-phase-cpu-costs/1`. It groups the capture once and accounts all
same-phase peers before emitting host/capture/frame/path rows. Malformed peers
remain in interval subtraction and validation. Build, view and evaluation
remain separate: view can overlap build, so never sum their tails or durations
into a supposed frame cost. Frame tokens are lossless strings.

A host's `ui_trace(stop)` exposes this as additive `corePhaseCosts`, alongside the
existing `events`, `scopes` and `instanceCosts`. Empty captures are explicitly
not observed. Accounting/bound failures return unavailable and null rows without
discarding legacy fields. Limits cover event count, combined phase-context
bytes, distinct rows and conservative escaped row-byte bounds. No topology or
renderer coverage is inferred; absent/cached instances are unknown, not zero.

The existing `frame_stats` ring remains independent of this trace. Its measured
`render_ms` distribution can be compared with a 500 Hz/2 ms budget. A native
Host-call token is not a whole UI callback or a displayed frame: Host draw
excludes surrounding app work and Canvas.end/Present. Per-invocation phase rows
can be inspected against a budget for that one operation, but cannot replace
whole-UI frame statistics or be summed to reconstruct frame p99. GPU, input and
presentation latency remain separately measured or unknown. This report does
not create a calibrated FPS prediction.

A malformed-only capture can remain available but unattributed, even with a zero
row allowance; its intervals still participate in validation and subtraction.
No missing path is assigned a zero duration.
