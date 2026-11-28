// The page side of a long interaction, in headless Chrome: a knob rotated many turns by its drag - on the website's own knob
// page (its runtime, its panes) and on the core's wasm runtime (tests/perf/knob.bundle.json) - and the Acid test redrawn.
// What the page holds is counted after each run, as Chrome counts it (Performance.getMetrics, after a collection): DOM nodes,
// event listeners, the drawing's elements and its defs. A long run holds them flat; the heap and a move's time are recorded
// loosely. With OOIDGET_PERF_OUT the numbers are written for tools/perfgate.mjs to judge against pagestress.baseline.json;
// without it the flat ones are asserted here.
//   node wasm/tests/pagestress.test.mjs [--turns 40] [--variant os-lto]     OOIDGET_WEBSITE=<website>
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { coreDir, serve, sleep, startChrome } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const TURNS = +arg('turns', 40), MOVES = 50   // (a turn: up and back down, MOVES moves each way)
const website = path.resolve(process.env.OOIDGET_WEBSITE || path.join(coreDir, '..', 'ooidget-website'))
const out = { suite: 'page', counters: {}, timings: {} }
const counter = (k, v) => { out.counters[k] = Math.round(v * 1000) / 1000 }, timing = (k, v) => { out.timings[k] = Math.round(v * 1000) / 1000 }

const site = await serve({ '/website/': website })
// (each page in a Chrome of its own: one opened after another in the same one counts the first's nodes and listeners until
// they are collected, whenever that is - 2094 nodes before the wasm knob's turns, 2210 after, its own 630 flat)
let chrome
const freshChrome = async () => { await chrome?.close(); chrome = await startChrome(); await chrome.send('Performance.enable') }
await freshChrome()
const mouse = (type, x, y, down) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button: down ? 'left' : 'none', buttons: down ? 1 : 0, clickCount: type === 'mouseMoved' ? 0 : 1 })
// what the page holds, after a collection: Chrome's own counts, and the drawing's elements under `root`
const held = async root => {
  // (the drawing still first - its markup the same ten frames running, five seconds at most: the pointer has just left it, and a
  // glide under way when it is counted counted its passing elements - 178 for the wasm knob's 148 on a slower start)
  await chrome.evaluate(`new Promise(done => { const r = document.querySelector(${JSON.stringify(root)}), t0 = performance.now(); let last = null, same = 0
    const step = () => { const now = r ? r.innerHTML : ''; same = now === last ? same + 1 : 0; last = now; if (same >= 10 || performance.now() - t0 > 5000) done(); else requestAnimationFrame(step) }; requestAnimationFrame(step) })`)
  await chrome.send('HeapProfiler.collectGarbage'); await chrome.evaluate('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))')
  const m = Object.fromEntries((await chrome.send('Performance.getMetrics')).result.metrics.map(x => [x.name, x.value]))
  const svg = await chrome.evaluate(`(() => { const r = document.querySelector(${JSON.stringify(root)}); return { elements: r ? r.querySelectorAll('*').length : -1, defs: r ? [...r.querySelectorAll('defs')].reduce((n, d) => n + d.querySelectorAll('*').length, 0) : -1 } })()`)
  return { nodes: m.Nodes, listeners: m.JSEventListeners, heap: m.JSHeapUsedSize, ...svg }
}
const centre = async sel => chrome.evaluate(`(() => { const r = document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2] })()`)
// turns of a knob's drag at (x, y): each move awaited to the page's next frame, its time kept
const rotate = async (x, y, turns, times) => {
  await mouse('mouseMoved', x, y, false); await mouse('mousePressed', x, y, true)
  for (let t = 0; t < turns; t++) for (let k = 0; k < MOVES * 2; k++) {
    const dy = k < MOVES ? -k : k - 2 * MOVES, t0 = performance.now()
    await mouse('mouseMoved', x, y + dy * 2, true); await chrome.evaluate('new Promise(r => requestAnimationFrame(r))')
    times?.push(performance.now() - t0)
  }
  await mouse('mouseReleased', x, y, false); await mouse('mouseMoved', x + 400, y + 400, false)
}
const median = a => [...a].sort((p, q) => p - q)[a.length >> 1]
// what grew from a to b: the counts exactly (a shrink is no growth - nodes a collection found late), the heap in whole MB
// over the first one (a collection's own noise below that), its KB loosely
const grew = (name, a, b) => {
  for (const k of ['nodes', 'listeners', 'elements', 'defs']) counter(`${name}.${k}Growth`, Math.max(0, b[k] - a[k]))
  counter(`${name}.heapGrowthMB`, Math.max(0, Math.round((b.heap - a.heap) / 1048576 - 1)))
  timing(`${name}.heapGrowthKB`, Math.max(0, (b.heap - a.heap) / 1024))
}
// a page rotated: settled by two turns, then TURNS more; what grew between, and the moves' times at the start and the end
const stress = async (name, sel, root) => {
  const [x, y] = await centre(sel)
  await rotate(x, y, 2); const a = await held(root)
  const early = [], late = []
  await rotate(x, y, 2, early); await rotate(x, y, TURNS - 4); await rotate(x, y, 2, late)
  const b = await held(root)
  grew(`${name}.rotate`, a, b)
  counter(`${name}.rotate.elements`, b.elements)
  timing(`${name}.rotate.moveEarly`, median(early)); timing(`${name}.rotate.moveLate`, median(late))
  console.log(`${name}: ${TURNS} turns: nodes ${a.nodes} -> ${b.nodes}, listeners ${a.listeners} -> ${b.listeners}, elements ${a.elements} -> ${b.elements}, defs ${a.defs} -> ${b.defs}, heap ${(a.heap / 1048576).toFixed(1)} -> ${(b.heap / 1048576).toFixed(1)} MB; a move ${median(early).toFixed(2)} ms at first, ${median(late).toFixed(2)} ms at the end`)
}
// a page opened and waited for: `ready` an expression true once it has drawn
const openPage = async (url, ready) => {
  await chrome.send('Page.navigate', { url })
  for (let t = 0; t < 300; t++) { await sleep(100); try { if (await chrome.evaluate(ready)) return } catch {} }
  throw new Error(`${url} did not start: ${chrome.logs.join('\n').slice(0, 800)}`)
}

try {
  if (fs.existsSync(path.join(website, 'demo', 'knob.html'))) {   // (the website's knob, as a visitor rotates it)
    await openPage(`${site.url}/website/demo/knob.html`, "!!window.example && !!document.querySelector('#widget svg')")
    await stress('site.knob', '#widget', '#widget')
    await freshChrome()
  } else console.log(`no website at ${website}: its knob skipped`)

  await openPage(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`, 'window.ready === true')
  const bundle = JSON.parse(fs.readFileSync(path.join(coreDir, 'tests', 'perf', 'knob.bundle.json'), 'utf8'))
  await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle, name: 'temp_control', w: 124, h: 124 })})`)
  await stress('wasm.knob', '#stage', '#stage')
  const work = await chrome.evaluate('current().core.diagnostics()')
  console.log(`wasm.knob: the core's work so far ${JSON.stringify(work)}`)

  const acid = JSON.parse(fs.readFileSync(path.join(coreDir, 'tests', 'perf', 'acid.bundle.json'), 'utf8')), [aw, ah] = acid.components.acid.widget.size
  await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: acid, name: 'acid', w: aw, h: ah })})`)
  const hover = async n => { for (let i = 0; i < n; i++) { await mouse('mouseMoved', ((i % 50) * 37) % aw, ((i % 50) * 53) % ah, false); await chrome.evaluate('new Promise(r => requestAnimationFrame(r))') } }
  await hover(50); const a0 = await held('#stage')   // (settled, the pointer where the long run leaves it: 50 places, over and over)
  await hover(500); const a1 = await held('#stage')
  grew('wasm.acid.hover', a0, a1)
  counter('wasm.acid.elements', a1.elements)
  console.log(`wasm.acid: 200 hovers: elements ${a0.elements} -> ${a1.elements}, defs ${a0.defs} -> ${a1.defs}, listeners ${a0.listeners} -> ${a1.listeners}`)
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 6).join('\n').slice(0, 1500)}`)

  if (process.env.OOIDGET_PERF_OUT) fs.writeFileSync(process.env.OOIDGET_PERF_OUT, JSON.stringify(out, null, 1) + '\n')
  else for (const [k, v] of Object.entries(out.counters)) if (k.endsWith('Growth')) assert.equal(v, 0, `${k}: grew by ${v}`)
  console.log('pagestress: done')
} finally { await chrome.close(); await site.close() }
