# Pinned QuickJS atom lookup correction

QuickJS v0.16.2's `JS_NewAtomLen` raw-byte lookup can confuse a UTF-8 name
with an existing Latin-1 atom. The build-local correction uses that fast path
only for ASCII; non-ASCII names follow the engine's existing UTF-8 decoding and
interning path. This affects all callers, including script parsing and public
property APIs, not just ooidget's JSON conversion.

Native CMake and the direct WASM build generate a patched `quickjs.c` in their
own build directory. The pinned engine file is checked after CRLF-to-LF
normalization and never edited in the supplied dependency directory. An
unexpected engine file causes the build to fail rather than silently apply a
patch to unknown code. The check covers `quickjs.c` only; other dependency
files are obtained and managed by the existing dependency mechanism.

Both build paths use `quickjs-atom-patch.json`. Changing it causes native CMake
to reconfigure and changes the WASM-generated source input; unchanged input
does not rewrite the generated file. `OOIDGET_CORE_SCRIPT=OFF` does not need or
patch QuickJS. A host that substitutes a different QuickJS engine must update
the pinned patch and revalidate it; imported/alias qjs targets and native POSIX
builds still require independent integration verification.
