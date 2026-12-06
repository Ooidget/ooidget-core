# ooidget-core

The headless reference core of [Ooidget](https://github.com/Ooidget/ooidget-spec), in C++20. It reads components, keeps
each widget's state, evaluates its expressions and behaviours (ECMAScript, sandboxed, on QuickJS), and lays it out with
its motions, tokens and effects into a **draw list** that any renderer draws. The same code runs natively and on the web
as WebAssembly, and through a C API from any language that calls C.

## Where it fits

ooidget-core is the reuse base: the implementation the other repositories build on (hosts link it; the web runtime ships
it as WebAssembly). It is not the definition of Ooidget: the specification's prose, published at <https://ooidget.org/spec>,
is normative, and where the core differs from it the core is wrong. The other repositories are the specification's
conformance cases and registry, the hosts that draw the core's draw list, and the bindings. [ARCHITECTURE.md](https://github.com/Ooidget/ooidget-spec/blob/main/ARCHITECTURE.md) (in ooidget-spec) lays
out the roles, the dependency graph, the checkout layout and the build order. In short: the spec's text and conformance
cases are in [ooidget-spec](https://github.com/Ooidget/ooidget-spec); native hosts (canvas, widgets, app host) build on
this repository and the web runtime builds on its WebAssembly output.

| Part | What |
|---|---|
| `Core.h` | the core: a widget's frames, input, state, focus, accessibility (`ooidget_core`) |
| `TextLayout.h`, `EditWrap.h`, `ContextMenu.h` | text in lines (paragraphs, multi-line inputs) and their caret stops; the context menu the core draws over selected text ([docs/selection.md](docs/selection.md)) |
| `include/ooidget.h` | the C API, for any language that calls C (`ooidget_c`, a shared library); see [examples/embed](examples/embed) |
| `plugin/ooidget_plugin.h` | extensions' plugins and their loader (`ooidget_plugins`) |
| `RenderValues.h`, `SvgTexts.h`, `SvgUses.h`, `Outline.h` | what a renderer of the draw list shares with the core (`ooidget::render`): values read as JS reads them, an SVG fragment's texts, its `use` elements expanded, an outline's geometry. `CoreDetail.h` is the core's own |
| `VectorPath.h` | optional prepared cubic XY geometry: validated versioned model, fixed storage, allocation-free sampling; the header documents the model (the spec has no page for it yet) |
| `wasm/` | the core on the web: `node wasm/build.mjs`, and its tests |
| `tests/` | the core's tests, the spec's conformance cases (`../ooidget-spec/conformance`) and the perf suite |

Documentation: [docs/README.md](docs/README.md).

## Requirements

| | Linux | macOS | Windows |
|---|---|---|---|
| Compiler (C++20 and C11) | GCC or Clang | Apple Clang (Xcode command line tools) | Visual Studio 2022 (MSVC) |
| Build | CMake 3.22 or newer and a generator (Ninja or Make) | the same | CMake 3.22 or newer (the Visual Studio generator) |
| Tools | `git` and network access: CMake fetches nlohmann/json, HarfBuzz, QuickJS and Catch2 on the first configure | the same | the same |

For the checks CTest runs besides the tests: `clang-format` 23.1.5 exactly (`pip install clang-format==23.1.5`; a different version may reformat the tracked files) and [`lizard`](https://pypi.org/project/lizard/)
(`pip install lizard`); for the embedding example in Python, Python 3. Optional: Node.js (a current release) for `tools/` and
`wasm/` (below).

Tested here: Linux with GCC 16.2, CMake 4.5, clang-format 23 and lizard 1.26. macOS and Windows are
supported platforms, but this README's macOS and Windows commands were not run on those systems for this revision. CI builds and tests Linux and Windows
([.github/workflows/ci.yml](.github/workflows/ci.yml)).

The WebAssembly build (`wasm/`) also needs Emscripten, pinned in [wasm/EMSCRIPTEN_VERSION](wasm/EMSCRIPTEN_VERSION);
it is not part of the CMake build or of CI. For this revision the build ran on Linux with the Arch Linux package, Emscripten
7.0.1-git, and `wasm/tests/core.test.mjs` and `wasm/tests/sources.test.mjs` passed against it.

## Build

Configure, build and test; the same on Linux and macOS (single-config generators):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

On Windows (PowerShell or cmd, a multi-config generator):

```bat
cmake -B build
cmake --build build --config Release -- /m:2 /p:CL_MPCount=2
ctest --test-dir build -C Release --output-on-failure
```

The first configure downloads the dependencies (pinned by tag in `CMakeLists.txt`); keep the build folder to avoid
that. Programs land in `build/` (`build/Release/` on Windows): `ooidget_core_tests`, `ooidget_c_tests`,
`ooidget_core_perf` (the perf suite: [docs/perf.md](docs/perf.md)), the shared library `ooidget_c`, and probes.

In your own CMake project: `add_subdirectory(<ooidget-core> ${CMAKE_BINARY_DIR}/ooidget-core)` and link `ooidget_core`
(the tests are off then; `OOIDGET_CORE_TESTS` switches them). The version is the project's, set once in
`CMakeLists.txt`; `oo_version()` returns it.

Options: `OOIDGET_CORE_TESTS` (tests, on when top level), `OOIDGET_CORE_SCRIPT` (the core itself; off leaves glyph ink
and the shared headers), `OOIDGET_CONFORMANCE_REQUIRED` (see below), `OOIDGET_SHARED` (below).

### Shared, as a framework (Linux only for now)

By default every library is static and each program builds it in. `-D OOIDGET_SHARED=ON` builds `ooidget_core`,
`ooidget_glyphink` and `ooidget_plugins` as one shared library, `libooidget-core.so.0` (`Ooidget::core`), for a set of
applications built together into one image that share a single copy (no ABI promise beyond that image; other programs
keep their own static copy). `cmake --install <build> --component Ooidget --prefix <dir>/Ooidget.framework` lays out the
framework as macOS does - `Versions/A/{Libraries,Headers,Resources}`, `Versions/Current -> A` and the top level's links -
with the headers (the core's, the plugin interface, the C API's, nlohmann/json's) and the CMake package
(`find_package(Ooidget CONFIG PATHS <framework>/Resources/CMake)`). Ooidget's own symbols are exported (its C++ API is its
headers); QuickJS and a fetched HarfBuzz stay inside the library (`--exclude-libs`). `cmake/OoidgetShared.cmake` holds the
option and its helpers, which ooidget-native uses too; the tests link the shared library when it is on. Windows and macOS
build statically.

### WebAssembly

```bash
node wasm/build.mjs            # needs emcc: see wasm/EMSCRIPTEN_VERSION; writes ../build-core-wasm/os-lto/ooidget-core.{js,wasm}
node wasm/build.mjs --native build --build <dir>   # the dependencies from this CMake build's _deps, the output in <dir>
```

`--emsdk <dir>` names an emsdk; otherwise `tools-emsdk` beside the checkout, otherwise `emcc` on `PATH`. The build records
the Emscripten version beside the output (`ooidget-core.sources.json`) and warns when it differs from the pinned one. The
dependencies come from `<build>/deps` or from a native build's `_deps` (`--native <build>`).

## Test

`ctest --test-dir build` runs:

| Test | What |
|---|---|
| `ooidget_core_tests` | the Catch2 suite of the core, plugins, extensions and the spec's **conformance** cases |
| `ooidget_c_tests` | the C API through the shared library |
| `ooidget_embed_c`, `ooidget_embed_python` | the [embedding examples](examples/embed) build and run (Python one when Python 3 is found) |
| `ooidget_core_format_check` | every tracked C++ file formatted as `clang-format` writes it (`.clang-format`; `clang-format -i --style=file <files>` fixes it) |
| `ooidget_core_complexity_check` | no more C++ functions over cyclomatic complexity 15 / 150 lines than `tests/complexity.baseline` (a ratchet: lowered when a function is split, never raised) |
| `ooidget_core_complexity-js_check` | the same for the JavaScript, against `tests/complexity-js.baseline` |

**Conformance.** The cases are [ooidget-spec](https://github.com/Ooidget/ooidget-spec)'s: check it out beside this
repository (`../ooidget-spec`) or point `OOIDGET_CONFORMANCE` at its `conformance` folder. Without it that case prints
`NO CONFORMANCE SUITE` and is skipped; configure with `-DOOIDGET_CONFORMANCE_REQUIRED=ON` to make it fail instead (CI does).

Node-only tests: `node --test "tools/*.test.mjs"` (the perf ratchet and frame-budget tools, and that every `oo_*` call and
relative link in the docs resolves). The tests under `wasm/tests` need a WebAssembly build (`OOIDGET_WASM_BUILD=<dir>`, and
`OOIDGET_KIT` for the ones that read ooidget-native's kit), and many a headless Chrome (`CHROME`); only the two named above
were run.

`perl tools/check-personal-data.pl` is a repository hygiene check; see [CONTRIBUTING.md](CONTRIBUTING.md).

## Usage

From C: [include/ooidget.h](include/ooidget.h), with its threading rules, and [examples/embed](examples/embed), which
runs the same small program in C and Python. From C++: [Core.h](Core.h). For read-only layout diagnostics, `nodes()` and
`accessibility()` expose the current tree; `inputTargets()` reports visible instances with pointer handlers, text inputs
or focus, in root design units. `inputTargetAt()` resolves the input owner at a device-space point, including bubbling
through decorative children. These are inspection APIs: they do not dispatch events, and native host-owned input outside
Core is not included. Keep inspection work outside timed rendering fixtures.

## Legacy names

Some identifiers predate the repository split and are kept because code depends on them: the C++ namespace
`ooidget_ui` (`ooidget_ui::authoring`, `ooidget_ui::trace`, `ooidget_ui::wexpr`, `ooidget_ui::Script`) beside the newer
`ooidget`, and the `ooidget-ui` names in ooidget-native's libraries (`libooidget-ui.so.0`). The full table is in
[ARCHITECTURE.md](https://github.com/Ooidget/ooidget-spec/blob/main/ARCHITECTURE.md).

## Licence

MIT (`LICENSE`), copyright (c) 2026 Ooidget Contributors, the plugin interface included, so that a plugin of any licence
can be built against it. The QuickJS excerpts in `quickjs-atom-patch.json` (MIT) and the tests' Inter (OFL-1.1) are
third-party: `THIRD-PARTY.md`, `REUSE.toml`, `LICENSES/`.
