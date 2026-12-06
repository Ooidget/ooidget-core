// Where perfgate looks for the core perf program: the multi-config layout (<build>/<config>/) and the single-config one
// (<build>/), .exe on Windows only. No build, no run.
//   node --test tools/perf-binary.test.mjs
import { test } from 'node:test'
import assert from 'node:assert/strict'
import path from 'node:path'
import { perfExecutable } from './perf-binary.mjs'

const at = (...files) => p => files.map(f => path.normalize(f)).includes(path.normalize(p))

test('PB1 Linux and macOS: the single-config binary, no extension', () => {
  for (const platform of ['linux', 'darwin'])
    assert.equal(perfExecutable('/b', 'Release', platform, at('/b/ooidget_core_perf')).found, path.normalize('/b/ooidget_core_perf'))
})

test('PB2 Windows: the multi-config binary under the config, with .exe', () => {
  assert.equal(perfExecutable('/b', 'Release', 'win32', at('/b/Release/ooidget_core_perf.exe')).found, path.normalize('/b/Release/ooidget_core_perf.exe'))
})

test('PB3 a multi-config build on macOS (Xcode) is found under its config; the config is the one asked for', () => {
  assert.equal(perfExecutable('/b', 'Release', 'darwin', at('/b/Release/ooidget_core_perf')).found, path.normalize('/b/Release/ooidget_core_perf'))
  assert.equal(perfExecutable('/b', 'RelWithDebInfo', 'linux', at('/b/Release/ooidget_core_perf')).found, null)
})

test('PB4 nothing built: no path, and the places tried are listed', () => {
  const r = perfExecutable('/b', 'Release', 'linux', () => false)
  assert.equal(r.found, null)
  assert.equal(r.tried.length, 2)
})
