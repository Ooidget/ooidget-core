# ooidget-core documentation

How the core does what the specification asks. The specification's prose (normative, <https://ooidget.org/spec>) is the
authority, not these pages; its conformance cases are in [ooidget-spec](https://github.com/Ooidget/ooidget-spec); how the repositories fit together is in its
[ARCHITECTURE.md](https://github.com/Ooidget/ooidget-spec/blob/main/ARCHITECTURE.md). The build and test steps are in the
[README](../README.md).

| Page | What |
|---|---|
| [authoring.md](authoring.md) | pure operations that edit a document: properties, layers, layout, profiles (`Authoring.h`) |
| [authoring-svg.md](authoring-svg.md) | the same for SVG layers: import, export, editing a path in place (`AuthoringSvg.h`) |
| [paragraph-layout.md](paragraph-layout.md) | paragraphs broken into lines: prepare, greedy and optimal breaking, justification (`TextLayout.h`) |
| [multiline-input.md](multiline-input.md) | multi-line inputs: lines, caret stops, editing (`EditWrap.h`) |
| [selection.md](selection.md) | text selection over selectable layers and the context menu the core draws |
| [text-clipping.md](text-clipping.md) | clipped formatted text and input viewports |
| [Occlusion.md](Occlusion.md) | render-only 2D occlusion: which draw nodes a later opaque fill hides (`Occlusion.h`) |
| [perf.md](perf.md) | performance counted, recorded and held: the suites, counters, ratchet and commands |
| [render-cost.md](render-cost.md) | render-cost inventory, CPU trace accounting and FPS budgets |
| [quickjs-atom-patch.md](quickjs-atom-patch.md) | the correction applied to the pinned QuickJS atom lookup |

Related, outside this folder: the C API's header [include/ooidget.h](../include/ooidget.h) and the
[embedding examples](../examples/embed/README.md); [THIRD-PARTY.md](../THIRD-PARTY.md) for what is not ours.

**Legacy names.** The C++ namespace `ooidget_ui` (for example `ooidget_ui::authoring` and `ooidget_ui::trace` in these
pages) is the older name of what is now `ooidget`; both exist, and code depends on both.
