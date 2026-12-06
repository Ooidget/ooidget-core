# Embedding Ooidget

The reference core through its C API, [include/ooidget.h](../../include/ooidget.h) (read its threading rules first): the
shared library `ooidget_c`, built with the core. The same core runs on the web, compiled to WebAssembly (`wasm/`).

One component, [toggle.json](toggle.json), from each language. Every example loads it, labels it `Loop`, lays it out at
96 × 32, clicks it, and prints:

```
state: {"label":"Loop","on":false}
frame: <n> bytes
click: 1
state: {"label":"Loop","on":true}
```

## Build the library

From the repository root (Windows: add `--config Release`, and the library is `build\Release\ooidget_c.dll`):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target ooidget_c
```

The library is `build/libooidget_c.so` on Linux and `build/libooidget_c.dylib` on macOS.

## Run

From `examples/embed`; `<lib>` is the library above.

| Language | Linux and macOS | Windows |
|---|---|---|
| C | `cc -I../../include c/main.c -L<build> -looidget_c -Wl,-rpath,<build> -o embed && ./embed toggle.json` | `cl /I..\..\include c\main.c <build>\Release\ooidget_c.lib`, then `main.exe toggle.json` beside `ooidget_c.dll` |
| Python | `python3 python/main.py <lib>` (ctypes, nothing to build) | `python python\main.py <build>\Release\ooidget_c.dll` |

`<build>` is the build folder (`../../build`). The Linux commands were run for this revision; the macOS and Windows ones
were not.

CTest runs both examples (`ooidget_embed_c`, `ooidget_embed_python`) and checks that the click turned the toggle on:
`ctest --test-dir build -R embed`.

Any language that calls C works the same way: C++, C#, Go, Lua, Rust.
