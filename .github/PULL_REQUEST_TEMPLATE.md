## What and why

<!-- What changes, and the problem it solves. Link an issue if there is one. -->

## Checks

- [ ] `ctest --test-dir build` passes (with ooidget-spec beside this repository, so the conformance cases run)
- [ ] `node --test tools/*.test.mjs` and `perl tools/check-personal-data.pl` pass
- [ ] A test covers the change (a bug fix: one that fails without it)
- [ ] C++ is clang-formatted; no complexity baseline was raised
- [ ] Docs and `CHANGELOG.md` are updated where a user would notice
