// effects.md's glows, repeated gradients, gradients on strokes and a turned layer's light on the page: effects.json drawn by the
// core on wasm as SVG in headless Chrome at 100 % and 125 %, held to the window's pixels and its probes.
//   OOIDGET_EFFECTS_OUT=<dir> ooidget_ui_kit_tests "[effects]"      (writes the window's: effects-<percent>.png, effects-skia-<percent>.png)
//   node wasm/tests/effects.test.mjs <dir> [--variant os-lto] [--out <dir>] [--window effects-skia]
// The bound: blurs are "close" (effects.md: a Gaussian natively, the engine's three box blurs on the page), so 3 levels per
// channel at 99.9 % of the pixels off a hard edge, none over 64; a pixel on a hard edge (the window's within 48 levels of a
// neighbour's no more) is each rasteriser's own coverage, counted, not held.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { compare, here, readPng, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const native = process.argv[2], variant = arg('variant', 'os-lto'), OUT = arg('out'), shots = arg('window', 'effects')
assert.ok(native && fs.existsSync(native), `the window's pixels: a folder with ${shots}-100.png, ${shots}-125.png (OOIDGET_EFFECTS_OUT)`)
const c = JSON.parse(fs.readFileSync(path.join(here, 'effects.json'), 'utf8'))
const [W, H] = c.components[c.root].size
const components = Object.fromEntries(Object.entries(c.components).map(([n, w]) => [n, { widget: w }]))
const levels = 3, share = 0.999

const site = await serve()
let failed = 0
try {
  for (const percent of [100, 125]) {
    const k = percent / 100
    const chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
      await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: { components }, name: c.root, w: W, h: H, page: '#000000' })})`)
      const page = await chrome.shot(W, H), window = readPng(fs.readFileSync(path.join(native, `${shots}-${percent}.png`)))
      const d = compare(page, window)
      const edge = (x, y) => { const i = (y * window.w + x) * 4; for (let dy = -1; dy <= 1; ++dy) for (let dx = -1; dx <= 1; ++dx) { const X = x + dx, Y = y + dy; if (X < 0 || Y < 0 || X >= window.w || Y >= window.h) continue; const j = (Y * window.w + X) * 4; if ([0, 1, 2].some(q => Math.abs(window.px[i + q] - window.px[j + q]) > 48)) return true } return false }
      let within = 0, wild = 0, edges = 0, held = 0
      for (let y = 0; y < page.h; ++y) for (let x = 0; x < page.w; ++x) {
        if (edge(x, y)) { ++edges; continue }
        const i = (y * page.w + x) * 4, m = Math.max(...[0, 1, 2].map(q => Math.abs(page.px[i + q] - window.px[i + q])))
        ++held; if (m <= levels) ++within; if (m > 64) ++wild
      }
      const got = within / held
      console.log(`${percent} %: ${page.w}x${page.h}; page against window ${summary(d)}; within ${levels} levels ${(got * 100).toFixed(3)} % (${share * 100} % wanted), ${wild} over 64; ${edges} pixels on hard edges not held`)
      if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `${shots}-${percent}.page.png`), page.w, page.h, page.px); writePng(path.join(OUT, `${shots}-${percent}.diff.png`), d.w, d.h, d.diff) }
      if (page.w !== window.w || got < share || wild) ++failed
    } finally { await chrome.close() }
  }
} finally { await site.close() }
console.log(failed ? `effects: ${failed} failed` : 'effects: all held')
process.exitCode = failed ? 1 : 0
