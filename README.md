# ooidget-core

Ooidget's reference core: the spec's headless implementation, in C++. It reads components, keeps each widget's state,
evaluates its expressions and behaviours (ECMAScript, sandboxed), and lays it out with its motions, tokens and effects
into a **draw list** that any renderer draws. The same code runs natively and on the web as WebAssembly. The spec is at
[Ooidget/spec](https://github.com/Ooidget/spec).

| Part | What |
|---|---|
| `Core.h` | the core: a widget's frames, input, state, focus, accessibility (`ooidget_core`) |
| `TextLayout.h`, `EditWrap.h`, `ContextMenu.h` | text in lines (paragraphs, multi-line inputs) and their caret stops; the context menu the core draws over selected text ([docs/selection.md](docs/selection.md)) |
| `include/ooidget.h` | the C API, for any language that calls C (`ooidget_c`, a shared library); see [examples/embed](examples/embed) |
| `plugin/ooidget_plugin.h` | extensions' plugins and their loader (`ooidget_plugins`) |
| `RenderValues.h`, `SvgTexts.h`, `SvgUses.h`, `Outline.h` | what a renderer of the draw list shares with the core (`ooidget::render`): values read as JS reads them, an SVG fragment's texts, its `use` elements expanded, an outline's geometry. `CoreDetail.h` is the core's own |
| `VectorPath.h` | optional prepared cubic XY geometry: validated versioned model, fixed storage, allocation-free sampling; [component contract](../ooidget-spec/docs/vector-path-model.md) |
| `wasm/` | the core on the web: `node wasm/build.mjs`, and its tests |
| `tests/` | the core's tests, the spec's conformance cases (`../ooidget-spec/conformance`) and the perf suite |

```bash
cmake -B build
cmake --build build --config Release -- /m:2 /p:CL_MPCount=2
build\Release\ooidget_core_tests.exe
build\Release\ooidget_c_tests.exe
```

Hosts that draw it: ooidget-native (the native canvas and widgets), the editor, and the web runtime (`web`).

**Shared, as a framework (Linux only for now).** By default every library is static and each program builds it in.
`-D OOIDGET_SHARED=ON` builds `ooidget_core`, `ooidget_glyphink` and `ooidget_plugins` as one shared library,
`libooidget-core.so.0` (`Ooidget::core`): OoidOS's system apps share it from
`/System/Library/Frameworks/Ooidget.framework`, built with them into one system image (no ABI promise beyond that
image; third-party apps keep their own static copy). `cmake --install <build> --component Ooidget --prefix <dir>/Ooidget.framework` lays
out the framework as macOS does - `Versions/A/{Libraries,Headers,Resources}`, `Versions/Current -> A` and the top
level's links - with the headers (the core's, the plugin interface, the C API's, nlohmann/json's) and the CMake package
(`find_package(Ooidget CONFIG PATHS <framework>/Resources/CMake)`). Ooidget's own symbols are exported (its C++ API
is its headers); QuickJS and a fetched HarfBuzz stay inside the library (`--exclude-libs`). `cmake/OoidgetShared.cmake`
holds the option and its helpers, which ooidget-native uses too for `libooidget-ui.so.0`; the tests link the shared
library when it is on. Windows and macOS build statically as before.

For read-only layout diagnostics, `nodes()` and `accessibility()` expose the
current tree; `inputTargets()` reports visible instances with pointer handlers,
text inputs or focus, in root design units. `inputTargetAt()` resolves the input
owner at a device-space point, including bubbling through decorative children.
These are inspection APIs: they do not dispatch events. Native host-owned input
outside Core is not included. The editor exposes these through `ooidget_inspect`,
with optional design-space point probes and an evaluated draw list for measuring
text sizes. Inspection work should be outside timed rendering fixtures.

## Personal data

No personal data in the tree: `perl tools/check-personal-data.pl` fails on a maintainer's name, account, host name or home path (hashed, so the check carries none) and on private LAN addresses in docs; examples use fictional names and placeholder paths.

## Licence

Apache-2.0 (`LICENSE`, `NOTICE`), copyright The OoidOS Contributors. The plugin interface (`plugin/ooidget_plugin.h`,
`ooidget_plugin.hpp`, `ooidget_plugin_wasm.c`) is MIT, so that a plugin of any licence can be built against it. The
QuickJS excerpts in `quickjs-atom-patch.json` are MIT and the tests' Inter OFL-1.1 (`REUSE.toml`, `LICENSES/`).
