# Contributing to ooidget-core

Thank you for helping. This is the headless C++ core of [Ooidget](https://github.com/Ooidget/ooidget-spec); its
[README](README.md) says how to build and test it, and the [spec repository's ARCHITECTURE.md](https://github.com/Ooidget/ooidget-spec/blob/main/ARCHITECTURE.md)
how the repositories fit together.

## Before you send a change

1. Build and run every check: `cmake -B build -DCMAKE_BUILD_TYPE=Release -DOOIDGET_CONFORMANCE_REQUIRED=ON`, `cmake --build build`,
   `ctest --test-dir build --output-on-failure`, with [ooidget-spec](https://github.com/Ooidget/ooidget-spec) checked out
   beside this repository so the conformance cases run. Also `node --test "tools/*.test.mjs"` and `perl tools/check-personal-data.pl`.
2. Add or update a test with the change; a bug fix comes with a test that fails without it.
3. Format C++ with `clang-format -i --style=file <files>` (the format check fails otherwise). JavaScript follows the code
   around it (no semicolons, single quotes; `.prettierrc` records it).
4. Keep functions within cyclomatic complexity 15 and 150 lines (lizard). The complexity checks are ratchets
   (`tests/complexity.baseline`, `tests/complexity-js.baseline`): never raise a baseline; split the function, and lower the
   baseline when you do. The JavaScript baseline holds 13 functions that are over the limit today and wait to be split.
5. Comments say why, not what. Documentation changes with the code; `node --test "tools/*.test.mjs"` checks that every `oo_*`
   call and relative link in the docs resolves.
6. Update [CHANGELOG.md](CHANGELOG.md) for anything a user of the library would notice.

Changes to what the specification requires start in [ooidget-spec](https://github.com/Ooidget/ooidget-spec); this
repository implements it.

## No personal data in the tree

`perl tools/check-personal-data.pl` fails when a tracked text file carries a maintainer's personal data: a name, account
name, email, machine host name, device serial, home path or private LAN address. Source, tests, docs and fixtures use
fictional names (for example "Jordan Appleseed", "alex") and placeholder paths (`C:/Users/<you>/...`). The script must not
itself carry the data, so its list holds SHA-256 hashes of lower-cased tokens: every word-like token of every tracked text
file (whole alphanumeric runs and their camelCase pieces) is hashed and looked up, and a match is reported by position
only. Generic rules also flag Windows and WSL home paths, `/home/<name>` outside the placeholder list in the script, and
RFC 1918 host addresses in non-test documentation. Run it from anywhere inside the repository; it exits 1 and prints
`path:line:column` on a hit.

## Licence

By contributing you agree that your work is licensed under the MIT licence of this repository (`LICENSE`), copyright
"Ooidget Contributors". Third-party material keeps its own licence: see [THIRD-PARTY.md](THIRD-PARTY.md) and `REUSE.toml`.
Every file needs a licence the REUSE tool can read (`reuse lint`).

## Reporting a security problem

Privately, as [SECURITY.md](SECURITY.md) describes, not in a public issue.
