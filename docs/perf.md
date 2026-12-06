# Performance: counted, recorded, held

What a frame costs is held to versioned baselines, so a gain once made stays made. The primary numbers are **work counted**,
deterministic on any machine however busy; wall times are recorded beside them and only judged loosely.

Static `bindRoot` views reuse their default/props/local-state snapshot when the addressed root values are unchanged.
This applies to literal root keys with optional ordinary member bindings, without inherited `bind: "*"`, `bindItem`, or repetition; dynamic `keyExpr` addresses keep
the general path. It changes no binding semantics. The `[root-bindings]` perf case changes unrelated root state across
32 controls and checks that adding 1,024 default metadata values does not introduce per-frame copying allocations.
The binding correctness suite also checks missing versus null values, local edits, definition changes and switches
between static, dynamic and ordinary binding policies. Run `ooidget_core_perf "[root-bindings]"` for this isolated case.
An empty `bindRoot: {}` has the same semantics and allocation behavior as an absent map. In particular, it must not
disable `bind: "*"` view sharing. The inherited-view perf case compares both forms with 1,024 values in the parent.
When that parent is the actual root view, same-named literal root references can also share it: they already address
the inherited fields. Their explicit write-back mappings remain in effect. Other inherited scopes keep the general path.

Consecutive root-bound view checks use the current frame's changed-key list;
views not visited in the previous frame perform the full binding validation.
The binding declaration hash is guarded by the owning definition's fingerprint,
including edits and selected layout profiles. Instance props and local/ordinary
binding inputs are still checked. Root fingerprints remove deleted keys even
when another key is added in the same frame; equal object sizes do not imply
the same key set. Regression cases cover retained linked groups, nested values,
null/deletion, hidden-frame gaps and binding/props edits.

A host that reports its writes (`Core::reportsChanges`) spares the root's walk. Each key it writes goes through
`setState` (written only where it differs in type or value), `eraseState`, `stateChanged` (changed in place) or
`stateReplaced` (the state put anew as a whole). The root's view then fingerprints only the keys reported since the last
frame, and the frame's changed-key list is the reported keys whose fingerprints changed. The core reports its own writes:
events, patches, defaults merged and states reset. A host that does not report, a first frame, and a frame after
`stateReplaced` or `treeFor` walk the whole state as before. A host that writes for long without drawing falls back to
that walk rather than keep a list longer than the state. On a page of 2,193 keys the walk cost about 0.49 ms a frame.
`verifyChanges` (or `OOIDGET_VERIFY_CHANGES` in the environment) walks the whole state as well and lists every key changed
but not reported in `missedChanges`, taking it as changed. A host's checks run with it and fail on any.

`findViews` is `findAll` without copying each view: views by reference, valid until the tree is next built. It is for a
host that reads where its parts are every frame.

`stateVersion()` lets such a host skip its own work while what it reads is unchanged. Each reported write raises it (the
host's and the core's own), as does each change a frame's walk finds unreported (verify mode, a host that does not report).
`stateVersion(prefix)` is the latest of the keys starting with the prefix, never older than the state's last
`stateReplaced`, so a stage that reads a known set of keys is not re-run by unrelated writes. Versions are numbered across
every core in the process: one core's version is never another's, so a cache keyed on it cannot mistake two hosts. A key
written is one entry in an ordered map; a prefix query walks only its range. A host can key its own sync's stages on it,
and check them by running each stage due to be skipped anyway and failing if it then writes.

A reporting host's frame does not walk the definition's defaults either. Each frame puts back the defaults its state
lacks, a walk of the defaults beside the state (on a page of that size about 0.2 ms, still frames too). While every default
is still there - merged by the last frame, and no key erased since: not by `eraseState`, not taken out in place
(`stateChanged` on a key gone), not put anew (`stateReplaced`), not missed by verify mode - the walk is skipped. A host
that does not report walks it every frame, as before. Tested in `Core_test.cpp` ("a reporting host's state keeps the
definition's defaults").

A node built again does not resolve its children again. Its children's list - each entry, or each item of a repeated one,
its component resolved in its scope - is kept by the node's path while the definitions are held (`definitionVersion` the
same, the tokens too) and reused while its definition and each repeated entry's count are the same. The root of a page
with 552 children is built again by any write it reads; resolving them cost about 0.15 ms of each moving frame. Tested
in `Core_test.cpp` ("a node's children are listed again").

A hidden layer (its `when` false) draws nothing, so its key in a node's runs is its definition's alone, whatever it reads,
and it is kept: a layer never kept while shown (an input, the host's, another component) is kept while hidden. A knob's
numeric entry, hidden until it is edited, reads the value: it made a run of its own, a picture made again every frame the
value moved. Tested in `Core_test.cpp` ("layer runs: a hidden layer draws nothing").

## The suites

| suite | what runs | baseline |
| --- | --- | --- |
| `core` | `ooidget_core_perf` (`tests/Perf_test.cpp`): pages laid out, evaluated and written as the web's SVG changes, frame by frame | `tests/perf.baseline.json` |
| `page` | `wasm/tests/pagestress.test.mjs`: headless Chrome over long interactions, the website's knob page and the core on wasm | `wasm/tests/pagestress.baseline.json` |

The pages are copies in `tests/perf` (`node tools/perf-fixtures.mjs` copies them again on purpose): the website's knob and Acid
test with their modules. Generated pages stress the rest: 64 levels deep, 400 parts, 6000
tokens, and a 50 KB chapter typed into (`chapter.*`: each keystroke's time, allocations and glyphs measured - docs/multiline-input.md),
and laid out as paragraphs (`paragraph.*`: prepared once, laid out greedily and optimally at three widths, and drawn as a justified
layer - docs/paragraph-layout.md).

## The counters

Each a frame's, averaged over a fixed run (`<bench>.<counter>`):

- the core's work, `Core::work()` (also the web's `diagnostics()` and a host's profile "work"): subtrees `built` and
  `kept`, bodies `planned`, nodes `evaluated`, `nativeViews` and `scriptViews`, `jsCalls`, `jsBytes`;
- the draw list: `drawNodes`, `drawOps`;
- what was written to the page (`SvgDiff::work`): `svgMade`, `svgRemoved`, `svgRecords`, `svgLive` (elements held), `changeBytes`;
- allocations, by the counting allocator linked into the perf program alone (`tests/CountingAlloc.cpp`): `allocations`,
  `allocBytes` - QuickJS's own heap is not among them;
- stress runs: what grew over a long run once settled (`heldGrowth`, `svgLiveGrowth`, a turn's work at the start), and what a
  page built and dropped still holds (`teardown.heldBlocks`);
- the page: DOM `nodesGrowth`, `listenersGrowth`, the drawing's `elementsGrowth` and `defsGrowth` (Chrome's counts after a
  collection), `heapGrowthMB` over the first MB.

The stress cases also assert flatness themselves (`[stress]`): a knob rotated 40 turns does a turn's work at the end as at the
start, with the page's elements and held memory no more.

## The ratchet

`tools/perf-ratchet.mjs`, tested by `tools/perf-ratchet.test.mjs`:

- a counter past its baseline by more than the tolerance (2%, and 0.001) **fails**: worse is a regression; better fails too, until
  recorded, so the gain is held from then on. A counter missing from a run, or new in it, fails.
- a timing (median of the run's frames, ms) over 3x its baseline is reported; over 10x it fails.
- `known`: `[{ key, reason, since }]` - a counter known to be worse today, reported and not failed; once it is back within its
  baseline the entry is stale and fails, to be taken off.

## Commands

    node tools/perfgate.mjs run [--suite core|page|all] [--build <native build>] [--config <Release>] [--wasm-build <dir>] [--out <dir>]
    node tools/perfgate.mjs check <results.json> [--baseline <file>]
    node tools/perfgate.mjs diff <a.json> <b.json>

`perfgate run --suite core` runs the `ooidget_core_perf` program of a Release build (`--build`, default `../build-core-perfgate`; `--config`,
default `Release`, names the configuration of a multi-config generator). It looks in `<build>/<config>/` (Visual Studio, Xcode), then in
`<build>/` (Make, Ninja), and adds `.exe` on Windows. Build it first: `cmake -B <build> -DCMAKE_BUILD_TYPE=Release`, then
`cmake --build <build> --config Release --target ooidget_core_perf`. Its place is checked by `tools/perf-binary.test.mjs`; the core suite was
run on Linux (single-config), the macOS and Windows layouts are covered by that test only. The page suite needs Chrome and a wasm build
(not run here).

After an intended change - a cost that went up for a reason, or down - record the new numbers and commit the baseline with it:

    node tools/perfgate.mjs run --suite core --record      (or: perfgate record <results.json> [--baseline <file>])

## Profiles

Retained subtree reference validation can reuse its previous successful check
only on the next root frame with no changed root keys. The subtree build key
must still match (including local state, definition, geometry and environment).
Rebuilds clear the validation stamp; gaps and root changes use full recursive
validation. This does not skip root fingerprinting.

Node evaluation is reused per node (`Node::evaluated`): a node's own draw node and
layer places, as last evaluated, while its build number (`Node::built`: new when
it or its parent is built again), the frame's settings (styles, definition, env,
tokens, pixel scale, root box, extensions, a fragment's text gone live, another
person's tree swapped in), the light reaching it and the ui its expressions,
motions and light read (`uiStamp`) are the same. Only an evaluation with nothing
on its way is kept: no body or text planned, no motion moving, no script asked
again. Its children are still visited, each reused or evaluated. Nothing is
reused while a part glides, a state is forced, a layer is viewed alone or retain
is off, nor for the part being edited. `evaluated` counts reused nodes too;
`Core::nodesReused` counts them alone.

Native trace captures distinguish `core.evalNode.plan`, `layerOps`, `layerKeys`,
`nativeView`, `scriptView`, `heldView`, `motion`,
`retentionKey`, and `effectReach`, with SVG `expandUses` and `takeTexts` nested
under planning. These are diagnostic scopes, not independent frame costs:
parents include their children. Use self time to locate work and an unprofiled
same-fixture benchmark to accept an optimization.
`trace::Scope(name, &context)` copies optional context only during capture;
Chrome events expose it in `args.context`. Script-view traces use the node path
and build scopes use the subtree path. The summary of a profiled run records its phase; profiled runs omit the ordinary timing
report and cannot establish frame-budget acceptance. Script-view scopes
separate bridge argument serialization from invocation. Match paths to the
same fixture's node inventory; a global uncompiled-expression list includes
hidden definitions and does not identify the hot instances by itself.

`--profile` (`OOIDGET_PROFILE=1`) runs with the core's clock on, and writes each bench's phases into the results' `profile`: the
core's own (`build`, `view`, `shape`, `text`, `svg`, `use`) and the host's (`layout`, `evaluate`, `svgWrite`), medians in ms. A
profile run is not judged (reading the clock costs). `perfgate diff` lays two runs or profiles side by side, the largest relative
change first - where a regression went.

A host that embeds the core can run the same suites as one stage of its own gate.

