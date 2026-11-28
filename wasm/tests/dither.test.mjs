// effects.md's Dither on the page: A panel (dither.json) drawn by the core on wasm as SVG in headless Chrome at 100 % and
// 125 %: no bands by the column metric, and the page's pixels the window's.
//   OOIDGET_DITHER_OUT=<dir> ooidget_ui_kit_tests "[dither]"          (writes the window's, dither-100.png and dither-125.png)
//   node wasm/tests/dither.test.mjs <dir> [--variant os-lto] [--out <dir>]
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { columnError, compare, here, movedBy, readPng, serve, startChrome, summary, withinOne, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const native = process.argv[2], variant = arg('variant', 'os-lto'), OUT = arg('out')
assert.ok(native && fs.existsSync(native), 'the window\'s pixels: a folder with dither-100.png, dither-125.png (OOIDGET_DITHER_OUT)')
const c = JSON.parse(fs.readFileSync(path.join(here, 'dither.json'), 'utf8'))
const [W, H] = c.component.size
const site = await serve()
let failed = 0
try {
  for (const percent of [100, 125]) {
    const k = percent / 100
    const chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
      await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: { components: { panel: { widget: c.component } } }, name: 'panel', w: W, h: H, page: c.under })})`)
      const image = await chrome.evaluate(`!!document.querySelector('#stage image[href^="data:image/png"]')`)
      const page = await chrome.shot(W, H), window = readPng(fs.readFileSync(path.join(native, `dither-${percent}.png`)))
      const err = columnError(page, k, c.region, c.under, c.over), d = compare(page, window)
      const share = withinOne(page, window)
      console.log(`${percent} %: ${page.w}x${page.h}, the image ${image ? 'written' : 'MISSING'}; mean column error ${err.toFixed(4)}; page against window ${summary(d)}; within 1 level ${(share * 100).toFixed(3)} %`)
      if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `dither-${percent}.page.png`), page.w, page.h, page.px); writePng(path.join(OUT, `dither-${percent}.diff.png`), d.w, d.h, d.diff) }
      if (!image || err > 0.12 || page.w !== window.w || share < 0.999) ++failed
    } finally { await chrome.close() }
  }
  // (the drawing a fraction of a device pixel in - 0.4 CSS px at 125 %, half a device pixel: the engine lays the SVG on whole
  // device pixels, so it is the drawing moved by one, the same pixels - no new noise, no bands)
  {
    const k = 1.25, shift = 0.4
    const chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
      await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: { components: { panel: { widget: c.component } } }, name: 'panel', w: W, h: H, page: c.under })})`)
      const base = await chrome.shot(W + 2, H)
      await chrome.evaluate(`(async () => { document.getElementById('stage').style.left = '${shift}px'; current().draw(); await rafs(2) })()`)
      const m = movedBy(base, await chrome.shot(W + 2, H), shift * k)
      console.log(`125 %, ${shift} CSS px in: the unplaced drawing moved ${m.move} device px, worst difference ${m.worst}`)
      if (m.worst > 0) ++failed
    } finally { await chrome.close() }
  }} finally { await site.close() }
console.log(failed ? `dither: ${failed} failed` : 'dither: all held')
process.exitCode = failed ? 1 : 0
