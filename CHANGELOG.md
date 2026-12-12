# Changelog

All notable changes are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and
the project follows [Semantic Versioning](https://semver.org/) (before 1.0.0, any release may change the API).

## [Unreleased]

### Added
- Continuous integration (Linux and Windows): configure, build, `ctest`, the Node tests.
- `README.md` requirements and build steps for Linux, macOS and Windows; `docs/README.md` as the documentation index;
  `CONTRIBUTING.md`, `SECURITY.md`, issue and pull request templates, `.editorconfig`.
- Thread rules in `include/ooidget.h` and `Core.h`.
- A complexity check for the JavaScript (`ooidget_core_complexity-js_check`, baseline 13).
- The embedding examples run as CTest tests (`ooidget_embed_c`, `ooidget_embed_python`).
- `OOIDGET_CONFORMANCE_REQUIRED` CMake option: a missing conformance suite fails instead of being skipped.
- `wasm/EMSCRIPTEN_VERSION` pins the Emscripten version; the wasm build records the version it used.
- A test that every `oo_*` call and relative link named in the docs exists.

### Changed
- `oo_version()` returns the CMake project version, `0.1.0` (it returned `0.1`); the version is defined once, in `CMakeLists.txt`.
- `Occlusion.md` moved to `docs/`.
- The conformance test prints a loud message when the spec's suite is not found.

### Fixed
- Host command callbacks now see state changes from the same handler, including writes through child bindings.
- Extension resolution combines explicit version constraints and required features across aliases.
- The native and WebAssembly conformance drivers use the production bundle loader for shared interactions and
  their imports, including legacy `.behaviour` modules.
- Broken links in the README and `docs/render-cost.md`; documentation and comments no longer name applications outside this repository.

## [0.1.0]

The first public version: the headless core (`ooidget_core`), the C API (`ooidget_c`), the plugin loader
(`ooidget_plugins`), the WebAssembly build, and the test and perf suites, under the MIT licence.

