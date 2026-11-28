# Embedding Ooidget

The reference core through its C API, [include/ooidget.h](../../include/ooidget.h): the shared library `ooidget_c`, built
with the core (`cmake --build <build> --config Release --target ooidget_c`). The same core runs on the web, compiled to
WebAssembly (`wasm/`).

One component, [toggle.json](toggle.json), from each language. Every example loads it, labels it `Loop`, lays it out at
96 × 32, clicks it, and prints:

```
state: {"label":"Loop","on":false}
frame: <n> bytes
click: 1
state: {"label":"Loop","on":true}
```

| Language | Run |
|---|---|
| C | `cl /I..\..\include c\main.c <build>\Release\ooidget_c.lib`, then `main.exe toggle.json` beside `ooidget_c.dll` |
| Python | `python python\main.py <build>\Release\ooidget_c.dll` (ctypes, nothing to build) |

Any language that calls C works the same way: C++, C#, Go, Lua, Rust.
