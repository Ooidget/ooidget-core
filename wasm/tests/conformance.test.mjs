// The spec's conformance suite through wasm, against native's results case by case:
//   OOIDGET_CONFORMANCE_OUT=<native.json> ooidget_core_tests [conformance]     (writes native's)
//   node wasm/tests/conformance.test.mjs <native.json> [--build <dir>] [--variant <name>]
// Twice over: the C++ cases compiled to wasm (the code native runs), and each scene again through core.mjs, the API a page uses.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import { createCore } from '../core.mjs'

const here = path.dirname(fileURLToPath(import.meta.url)), core = path.resolve(here, '..', '..')
const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const build = path.resolve(arg('build', process.env.OOIDGET_WASM_BUILD || path.join(core, '..', 'build-core-wasm'))), variant = arg('variant', 'os-lto')
const suite = process.env.OOIDGET_CONFORMANCE || path.join(core, '..', 'ooidget-spec', 'conformance')
const nativePath = process.argv[2]
const known = JSON.parse(fs.readFileSync(path.join(core, 'tests', 'conformance.known.json'), 'utf8'))

const conformanceJs = path.join(build, variant, 'conformance.js')
const M = await (await import(pathToFileURL(conformanceJs))).default()
const encoder = new TextEncoder(), decoder = new TextDecoder()
const runCase = c => {
  const bytes = encoder.encode(JSON.stringify(c)), p = M._malloc(bytes.length + 1)
  M.HEAPU8.set(bytes, p); M.HEAPU8[p + bytes.length] = 0
  const r = M._oo_case(p), err = decoder.decode(M.HEAPU8.subarray(r, r + M._oo_length())); M._free(p)
  return err
}

const results = {}; const cases = []
for (const f of fs.readdirSync(path.join(suite, 'tests')).sort()) {
  const file = JSON.parse(fs.readFileSync(path.join(suite, 'tests', f), 'utf8')), stem = path.basename(f, '.json')
  for (const c of file.cases) {
    if (known.kinds[c.kind]) continue
    const id = `${stem}/${c.name}`; results[id] = runCase(c); cases.push([id, c])
  }
}
const passed = Object.values(results).filter(e => e === '').length
console.log(`wasm: ${passed} passed, ${cases.length - passed} failed of ${cases.length}`)

let differ = 0
if (nativePath) {
  const native = JSON.parse(fs.readFileSync(nativePath, 'utf8'))
  assert.deepEqual(Object.keys(results).sort(), Object.keys(native).sort(), 'the same cases')
  for (const [id, e] of Object.entries(results)) {
    if (e === native[id]) continue
    if ((e === '') !== (native[id] === '')) { differ++; console.log(`OUTCOME ${id}\n  wasm:   ${e.slice(0, 300) || 'passed'}\n  native: ${native[id].slice(0, 300) || 'passed'}`) } else console.log(`message ${id}\n  wasm:   ${e.slice(0, 200)}\n  native: ${native[id].slice(0, 200)}`)
  }
  console.log(`against native: ${Object.keys(native).length} cases, ${differ} differ in outcome`)
}

// the scenes through core.mjs
const matches = (e, a) => {
  if (e && typeof e === 'object' && !Array.isArray(e)) return !!a && typeof a === 'object' && Object.keys(e).every(k => matches(e[k], a[k]))
  if (Array.isArray(e)) return Array.isArray(a) && a.length === e.length && e.every((x, i) => matches(x, a[i]))
  if (typeof e === 'number') return typeof a === 'number' && Math.abs(e - a) < 1e-9
  return e === a
}
const api = await createCore({ moduleUrl: pathToFileURL(path.join(build, variant, 'ooidget-core.js')).href, measure: false })
// (a scene's token sets, DTCG, resolved to the flat tokens a host gives)
const tokensOf = sets => { if (!sets) return undefined; const file = {}; return api.resolveTokens(file, sets.map((t, i) => (file[i] = t, String(i)))).values }
function runScene (c) {
  const w = api.widget({ components: c.components, modules: c.modules, styles: c.styles, tokens: tokensOf(c.tokens), root: c.root }, { fill: true }); const [W, H] = c.size
  try {
    let now = 0, step = 0
    for (const s of c.steps) {
      now += 16; ++step
      w.list(W, H, { zoom: 1, now })
      if (s.down) w.pointerDown(...s.down, now)
      if (s.move) w.pointerMove(...s.move, now)
      if (s.up) w.pointerUp(...s.up, now)
      if (s.wheel) w.wheel(...s.wheel, now)
      if(s.key)w.key(s.key.vk||0,s.key,now)
      if (s.apply) w.patch(s.apply)
      if (s.boxes) {
        w.list(W, H, { zoom: 1, now })
        const boxes = w.boxes()
        for (const [index, expected] of Object.entries(s.boxes)) {
          const actual = Object.entries(boxes).filter(([p]) => p === index || p.startsWith(`${index}.`)).map(([, box]) => box)
          if (!matches(expected, actual)) return `step ${step}: child ${index} boxes ${JSON.stringify(actual)}`
        }
      }
      if (s.expect && !matches(s.expect, w.state())) return `step ${step}: state ${JSON.stringify(w.state())}`
      if(s.absent)for(const key of s.absent)if(Object.hasOwn(w.state(),key))return `step ${step}: unexpected state member ${key}`
      if(s.views){
        w.list(W,H,{zoom:1,now})
        for(const [key,expected] of Object.entries(s.views))if(!matches(expected,w.findAll(key).map(found=>found.view)))return `step ${step}: visible views for ${key}`
      }
      if (s.commands && !matches(s.commands, w.commands())) return `step ${step}: commands`
      if (s.ops && !matches(s.ops, w.list(W, H, { zoom: 1, now }).ops)) return `step ${step}: ops`
    }
    return ''
  } finally { w.destroy() }
}
let scenes = 0, sceneDiffer = 0
for (const [id, c] of cases) {
  if (c.kind !== 'scene') continue
  scenes++; const e = runScene(c)
  // (core.mjs may pass what the C++ cases leave on the ratchet - it resolves modules' names and behaviours; it may not fail what they pass)
  if ((e === '') !== (results[id] === '')) { console.log(`SCENE ${id}: through core.mjs ${e || 'passed'}, the C++ cases ${results[id] || 'passed'}`); if (e !== '') sceneDiffer++ }
}
console.log(`scenes through core.mjs: ${scenes}, ${sceneDiffer} differ`)
process.exit(differ || sceneDiffer ? 1 : 0)
