// A whole page's frame on the web's core, in Node (no browser: the core's own text estimate, as the native core bench): the
// page tests/BenchPage.h names, each frame laid out, its draw list made and written as the page's changes (SvgWrite.h's diff),
// still and with one value moving. The median of the frames, in ms.
//   OOIDGET_BENCH_BUNDLE=... OOIDGET_BENCH_ROOT=... (as BenchPage.h) node wasm/tests/pagebench.mjs [--build <dir>] [--variant os-lto]
import fs from 'node:fs'
import path from 'node:path'
import { pathToFileURL, fileURLToPath } from 'node:url'
import { createCore } from '../core.mjs'

const here = path.dirname(fileURLToPath(import.meta.url)), dev = path.dirname(path.dirname(path.dirname(here)))
const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const env = process.env
if (!env.OOIDGET_BENCH_BUNDLE || !env.OOIDGET_BENCH_ROOT) throw new Error('OOIDGET_BENCH_BUNDLE and OOIDGET_BENCH_ROOT, as tests/BenchPage.h')
const moduleUrl = pathToFileURL(path.join(path.resolve(arg('build', path.join(dev, 'build-core-wasm'))), arg('variant', 'os-lto'), 'ooidget-core.js')).href

// (the page as BenchPage.h makes it: every child's state the root's, the given state bound through to every child)
const bundle = JSON.parse(fs.readFileSync(env.OOIDGET_BENCH_BUNDLE, 'utf8').replace(/^﻿/, ''))
const components = bundle.components, root = structuredClone(components[env.OOIDGET_BENCH_ROOT].widget)
root.state ??= {}
for (const entry of root.children ?? []) {
  const kid = components[entry.use]?.widget; if (!kid) continue
  for (const [k, v] of Object.entries(kid.state ?? {})) if (!(k in root.state)) { root.state[k] = v; (entry.bind ??= {})[k] = k }
}
for (const [k, v] of Object.entries(JSON.parse(env.OOIDGET_BENCH_STATE ?? '{}'))) { root.state[k] = v; for (const entry of root.children ?? []) (entry.bind ??= {})[k] = k }
const tokens = bundle.tokens ?? {}, sets = env.OOIDGET_BENCH_SETS ? [env.OOIDGET_BENCH_SETS] : Object.keys(tokens).filter(k => k[0] !== '$')
const tokenFile = Object.fromEntries(sets.filter(s => s in tokens).map(s => [s, tokens[s]]))
const [W, H] = root.size ?? [1000, 700], frames = +(env.OOIDGET_BENCH_FRAMES ?? 300), moving = env.OOIDGET_BENCH_KEY, only = env.OOIDGET_BENCH_ONLY ?? ''

const core = await createCore({ moduleUrl, measure: false })
const w = core.widget({ components: { ...components, bench_page_root: { widget: root } }, tokenFile, root: 'bench_page_root' }, { fill: true })
let now = 0
const frame = () => { now += 16; const t0 = performance.now(); const r = w.frame(W, H, { zoom: 1, now }); return [performance.now() - t0, core.stats.boundaryMs, r.changes.length] }
for (let i = 0; i < 5; ++i) frame()   // (warmed: scripts loaded, expressions compiled, the page written once)
const median = a => [...a].sort((x, y) => x - y)[a.length >> 1]
const run = (name, move) => {
  const all = [], inCore = [], sizes = []
  for (let i = 0; i < frames; ++i) {
    if (move) w.patch({ [moving]: (i % 100) / 100 })
    const [t, c, n] = frame(); all.push(t); inCore.push(c); sizes.push(n)
  }
  console.log(`${name.padEnd(7)} ${median(all).toFixed(3)} / ${median(inCore).toFixed(3)} ms (median of ${frames}); ${median(sizes)} bytes of changes`)
}
console.log(`frame / in the core (layout, draw list, written) - ${moduleUrl}`)
if (only !== 'moving') run('still', false)
if (moving && only !== 'still') run('moving', true)
if (w.error()) console.log(`error: ${w.error()}`)
w.destroy()
