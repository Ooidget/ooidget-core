// Plugins on the page: tests/plugins/*.c built as WebAssembly modules of their own, loaded by the core through the same
// contract as the native libraries (tests/Plugins_test.cpp), with the same results.
//   node --test wasm/tests/plugins.test.mjs        (the core built by wasm/build.mjs; emsdk at tools-emsdk)
import { before, test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { createCore } from '../core.mjs'
import { buildPlugin } from '../build-plugin.mjs'
import { OO_CAP } from '../plugins.mjs'
import { buildDir, coreDir } from './helpers.mjs'

const OO_OK = 0, OO_UNSUPPORTED = -2, OO_DENIED = -3
const moduleUrl = pathToFileURL(path.join(buildDir, process.env.VARIANT || 'os-lto', 'ooidget-core.js')).href
const wasm = {}
before(async () => {
  for (const name of ['test_solid', 'test_bake']) {
    const out = path.join(buildDir, 'test-plugins', `${name}.wasm`)
    await buildPlugin({ sources: [path.join(coreDir, 'tests', 'plugins', `${name}.c`)], out })
    wasm[name] = readFileSync(out)
  }
})
// a fresh core a test: the page's plugins are the module's
const started = async (names, grant) => {
  const core = await createCore({ moduleUrl, measure: false })
  for (const n of names) await core.plugins.add(wasm[n])
  core.plugins.start(grant)
  return core.plugins
}
const pkg = (state, id) => state.packages.find((p) => p.id === id)

test('Bake alone loads, its Solid feature off, its contribution refused for want of the point', async () => {
  const p = await started(['test_bake'])
  const bake = pkg(p.state(), 'org.ooidget.test.bake')
  assert.equal(bake.state, 'loaded')
  assert.equal(bake.inactive.length, 1); assert.ok(bake.inactive[0].startsWith('TEST_BAKE.SOLID'))
  assert.deepEqual(p.call({ call: 'function', name: 'TEST_BAKE.FRAMES', args: [] }), { contributed: OO_UNSUPPORTED, peers: '', solid: '' })
  const r = p.call({ call: 'resolve', document: { extensionsUsed: ['TEST_BAKE', 'TEST_SOLID'] } })
  assert.equal(r.extensions.TEST_BAKE.supported, true); assert.equal(r.extensions.TEST_SOLID.supported, false)
})

test('with Solid, Solid first whatever the order added, Bake contributes to its point and is told', async () => {
  const p = await started(['test_bake', 'test_solid'], OO_CAP.DRAW | OO_CAP.COMMANDS)
  assert.deepEqual(p.state().order, ['TEST_SOLID', 'TEST_BAKE'])
  assert.deepEqual(p.call({ call: 'function', name: 'TEST_BAKE.FRAMES', args: [] }), { contributed: OO_OK, peers: 'TEST_SOLID,', solid: '1.2' })
  assert.deepEqual(p.call({ call: 'contributions', name: 'TEST_SOLID.TARGET', input: {} }), ['baked'])
  assert.deepEqual(p.call({ call: 'command', name: 'TEST_SOLID.TARGETS', params: {} }), { targets: 1, denied: OO_DENIED })
  assert.equal(p.call({ call: 'function', name: 'OTHER_NAME', args: [] }), null)
})

test('a layer kind draws as the spec\'s layers; an expression function computes', async () => {
  const p = await started(['test_solid'], OO_CAP.COMMANDS)
  assert.deepEqual(p.call({ call: 'layer', name: 'TEST_SOLID.BOX', layer: { kind: 'TEST_SOLID.BOX' }, w: 20, h: 10, state: {} })[0].box, [0, 0, 20, 10])
  assert.equal(p.call({ call: 'function', name: 'TEST_SOLID.VOLUME', args: [2, 3, 4] }), 24)
})

test('a capability not granted is refused - Solid fails its registration without commands', async () => {
  const p = await started(['test_solid'], 0)
  const solid = pkg(p.state(), 'org.ooidget.test.solid')
  assert.equal(solid.state, 'failed'); assert.equal(solid.granted, OO_CAP.DRAW)
})
