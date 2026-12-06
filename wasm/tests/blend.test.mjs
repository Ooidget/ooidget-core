// layers.md's Blending on the page: blend.json's panel drawn by the core on wasm as SVG in headless Chrome at 100 % and 125 %,
// held to the window's pixels (1 level per channel at 99.9 % of them) and its knobs' probes.
//   OOIDGET_BLEND_OUT=<dir> ooidget_ui_kit_tests "[blend]"          (writes the window's, blend-100.png and blend-125.png)
//   node wasm/tests/blend.test.mjs <dir> [--variant os-lto] [--out <dir>] [--window blend-skia]   (the Skia frame's, as the authoring tool's window draws)
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { compare, here, readPng, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const native = process.argv[2], variant = arg('variant', 'os-lto'), OUT = arg('out'), shots = arg('window', 'blend')
assert.ok(native && fs.existsSync(native), `the window's pixels: a folder with ${shots}-100.png, ${shots}-125.png (OOIDGET_BLEND_OUT)`)
const c = JSON.parse(fs.readFileSync(path.join(here, 'blend.json'), 'utf8'))
const [W, H] = c.components[c.root].size
const components = Object.fromEntries(Object.entries(c.components).map(([n, w]) => [n, { widget: w }]))

const site = await serve()
let failed = 0
try {
  for (const percent of [100, 125]) {
    const k = percent / 100
    const chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
      await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: { components }, name: c.root, w: W, h: H, page: '#000000' })})`)
      const styles = await chrome.evaluate(`[...document.querySelectorAll('#stage [style*="mix-blend-mode"], #stage [style*="isolation"]')].map(e => e.getAttribute('style'))`)
      const page = await chrome.shot(W, H), window = readPng(fs.readFileSync(path.join(native, `${shots}-${percent}.png`)))
      const d = compare(page, window)
      // (within 1 level outside the cells where Chrome is known to stray from the formula; there within its documented 2)
      // (their whole device pixels within the allowance; a pixel they half cover, antialiased on both sides, one level more)
      const inside = (boxes, x, y) => boxes.some(([x0, y0, x1, y1]) => x >= x0 && x < x1 && y >= y0 && y < y1)
      const whole = c.pageDeviates.boxes.map(([x, y, w, h]) => [Math.ceil(x * k), Math.ceil(y * k), Math.floor((x + w) * k), Math.floor((y + h) * k)])
      const touched = c.pageDeviates.boxes.map(([x, y, w, h]) => [Math.floor(x * k), Math.floor(y * k), Math.ceil((x + w) * k), Math.ceil((y + h) * k)])
      let within = 0, outside = 0, knownWorst = 0, edgeWorst = 0
      for (let y = 0; y < page.h; ++y) for (let x = 0; x < page.w; ++x) {
        const i = (y * page.w + x) * 4, m = Math.max(...[0, 1, 2].map(q => Math.abs(page.px[i + q] - window.px[i + q])))
        if (inside(whole, x, y)) { knownWorst = Math.max(knownWorst, m); continue }
        if (inside(touched, x, y)) { edgeWorst = Math.max(edgeWorst, m); continue }
        ++outside; if (m <= 1) ++within
      }
      const share = within / outside
      if (knownWorst > c.pageDeviates.within || edgeWorst > c.pageDeviates.within + 1) ++failed
      console.log(`   where Chrome strays (${c.pageDeviates.why}): worst ${knownWorst} of the ${c.pageDeviates.within} allowed, ${edgeWorst} on their half-covered edges`)
      const probe = ([x, y]) => { const i = (Math.round(y * k) * page.w + Math.round(x * k)) * 4; return [page.px[i], page.px[i + 1], page.px[i + 2]] }
      const iso = probe(c.probes['isolated knob: the disc as drawn, no blending']), pass = probe(c.probes["pass-through knob: the disc's luminosity in the panel's hue"])
      const grey = Math.abs(iso[0] - iso[1]) <= 2 && Math.abs(iso[1] - iso[2]) <= 2, hued = pass[0] > pass[1] + 40 && pass[2] > pass[1]
      console.log(`${percent} %: ${page.w}x${page.h}, ${styles.length} blended or isolated elements; page against window ${summary(d)}; within 1 level ${(share * 100).toFixed(3)} %; isolated knob ${iso} ${grey ? 'grey' : 'NOT GREY'}, pass-through ${pass} ${hued ? 'in the panel\'s hue' : 'NOT IN ITS HUE'}`)
      if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `${shots}-${percent}.page.png`), page.w, page.h, page.px); writePng(path.join(OUT, `${shots}-${percent}.diff.png`), d.w, d.h, d.diff) }
      if (page.w !== window.w || share < 0.999 || !grey || !hued) ++failed
    } finally { await chrome.close() }
  }
} finally { await site.close() }
console.log(failed ? `blend: ${failed} failed` : 'blend: all held')
process.exitCode = failed ? 1 : 0
