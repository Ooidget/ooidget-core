// Root coordinates keep dock gestures stable while the pressed child moves.
// node ooidget-core/wasm/tests/root-pointer.test.mjs
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { createCore } from '../core.mjs'

const moduleUrl = new URL('../../../build-core-wasm/os-lto/ooidget-core.js', import.meta.url).href
const wasmBinary = readFileSync(new URL('../../../build-core-wasm/os-lto/ooidget-core.wasm', import.meta.url))
const core = await createCore({ moduleUrl, wasmBinary, measure: false })
const handle = { widget: { size: [50, 30], interaction: `({
  press(s, ui) { return { $cmd: 'point', $args: { local: [ui.x, ui.y], root: [ui.rootX, ui.rootY] } } },
  drag(s, dx, dy, ui) { return { $cmd: 'point', $args: { local: [ui.x, ui.y], root: [ui.rootX, ui.rootY] } } },
  release(s, ui) { return { $cmd: 'point', $args: { root: [ui.rootX, ui.rootY] } } }
})` } }
const w = core.widget({ root: 'root', components: {
  root: { widget: { size: [200, 120], state: { left: 40 }, children: [{ use: 'handle', frame: { l: 's.left', t: 20, w: 50, h: 30 } }] } }, handle
} })
try {
  w.frame(400, 240, { zoom: 2, device: 1.25 })
  w.pointerDown(100, 60, 1)
  assert.deepEqual(w.commands().at(-1).params, { local: [10, 10], root: [50, 30] })
  // Moving the child changes its local pointer position, not its root position.
  w.patch({ left: 50 }); w.frame(400, 240, { zoom: 2, device: 1.25 })
  w.pointerMove(160, 100, 2)
  assert.deepEqual(w.commands().at(-1).params, { local: [30, 30], root: [80, 50] })
  // Release remains in root units even outside the pressed child and root bounds.
  w.pointerUp(500, 300, 3)
  assert.deepEqual(w.commands().at(-1).params.root, [250, 150])
  assert.equal(w.error(), '')
  console.log('root pointer coordinates: local placement, moving capture, zoom and device scale passed')
} finally { w.destroy() }

const scrolled = core.widget({ root: 'root', components: {
  root: { widget: { size: [200, 120], scroll: { x: 10, y: 5 }, children: [{ use: 'handle', frame: { l: 40, t: 20, w: 50, h: 30 } }] } }, handle
} })
try {
  scrolled.frame(400, 240, { zoom: 2, device: 1.25 })
  scrolled.pointerDown(100, 60, 1)
  assert.deepEqual(scrolled.commands().at(-1).params, { local: [20, 15], root: [50, 30] })
  console.log('root pointer coordinates: scrolling changes local coordinates only')
} finally { scrolled.destroy() }
