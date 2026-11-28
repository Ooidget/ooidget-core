// The spec's Acid test (spec/acid: the score of its language tests, their tiles, its picture checks) on the core on wasm, drawn
// as SVG in headless Chrome, and on the reference web runtime (@ooidget/web): every language test passes, no red shows in a
// picture check or a tile, and the two pictures agree to the spec's rendering tolerance.
//   node wasm/tests/acid.test.mjs [--out <dir>] [--variant os-lto] [--runtimes wasm,web,editor]
//   OOIDGET_SPEC: the spec's folder (else spec beside the core's dev folder)
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { acidBundle, acidCell, acidExpected, acidVerdict } from './acid.mjs'
import { compare, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const OUT = arg('out'), variant = arg('variant', 'os-lto'), runtimes = arg('runtimes', 'wasm,web').split(',')
// (what a JS runtime shows red here and not on its own page, each with its reason: a ratchet - one no longer red fails until taken off)
// (none since @ooidget/web runs this core: its JS runtime left check 22's (() => {}).constructor to the page's Content-Security-Policy)
const KNOWN = {}
const bundle = acidBundle(), expected = await acidExpected()
const [w, h] = bundle.components.acid.widget.size
const site = await serve(), chrome = await startChrome()
const failures = [], shots = {}
try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
  // (a JS runtime takes a code module as the site gives it them: imported by the page, registered by its component's name; one
  // that runs the core - @ooidget/web on wasm - reads it from the bundle, as the core does)
  await chrome.evaluate(`import(URL.createObjectURL(new Blob([${JSON.stringify(bundle.components.acid.module)}], { type: 'text/javascript' })))
    .then(m => { web.registerModules?.({ acid: m }); editorRuntime.registerModules?.({ acid: m }); return true })`)
  for (const runtime of runtimes) {
    await chrome.evaluate(`show(${JSON.stringify({ runtime, bundle, name: 'acid', w, h })})`)
    const shot = shots[runtime] = await chrome.shot(w, h)
    const texts = await chrome.evaluate("[...document.querySelectorAll('#stage text')].map(t => t.textContent)")
    const v = acidVerdict(shot, texts, expected, Object.keys(KNOWN[runtime] || {}))
    for (const k of v.knownGone) failures.push(`${runtime}: ${k} is listed as red but is not: take it off KNOWN`)
    console.log(`acid on ${runtime}: score ${v.score ?? '(none drawn)'} of ${expected.total}; ${v.red} red pixels in the checks and tiles${v.reds.length ? ` (${v.reds.join(', ')})` : ''}`)
    const error = runtime === 'wasm' ? await chrome.evaluate('current().core.error?.() ?? ""') : ''
    if (error) console.log(`   the core's error: ${error}`)
    if (chrome.logs.length) console.log(`   the page's errors: ${chrome.logs.splice(0).join('\n')}`)
    if (!v.passes) failures.push(`${runtime}: ${v.why}`)
    if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `acid.${runtime}.png`), shot.w, shot.h, shot.px) }
  }
  if (shots.wasm && shots.web) {   // (the web's known checks blanked in both: the rest held to the spec's tolerance)
    const blank = shot => { const px = Buffer.from(shot.px); for (const k of Object.keys(KNOWN.web || {})) { const [x0, y0] = acidCell(+k.split(' ')[1] - 1); for (let y = y0; y < y0 + 44; y++) px.fill(0, (y * shot.w + x0) * 4, (y * shot.w + x0 + 44) * 4) } return { ...shot, px } }
    const c = compare(blank(shots.wasm), blank(shots.web)); console.log(`acid, wasm against web: ${summary(c)}`)
    if (OUT) writePng(path.join(OUT, 'acid.diff.png'), c.w, c.h, c.diff)
    if (!c.passes) failures.push(`wasm and web differ outside the spec's tolerance: ${summary(c)}`)
  }
  // (at 125 %: neighbours a half device pixel from the grid - layout.md's boxes drawn on the device's pixels, no seam where two
  // meet; the window's [acid] holds its own the same)
  const k = 1.25, at125 = await startChrome([`--force-device-scale-factor=${k}`])
  try {
    await at125.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
    await at125.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle, name: 'acid', w, h })})`)
    const shot = await at125.shot(w, h), seams = []
    for (let i = 0; i < 24; ++i) {   // (make.mjs's cells, each inset 2 units: antialiasing may mix in the red under its edge)
      const [x0, y0] = [292 + (i % 4) * 56 + 2, 76 + Math.floor(i / 4) * 64 + 2]; let n = 0
      for (let y = Math.ceil(y0 * k); y < Math.floor((y0 + 40) * k); ++y) for (let x = Math.ceil(x0 * k); x < Math.floor((x0 + 40) * k); ++x) n += shot.px[(y * shot.w + x) * 4] > 64
      if (n) seams.push(`check ${i + 1}: ${n} red pixels`)
    }
    console.log(`acid on wasm at 125 %: ${seams.length ? seams.join(', ') : 'no red in a picture check'}`)
    if (seams.length) failures.push(`wasm at 125 %: ${seams.join(', ')}`)
    if (OUT) writePng(path.join(OUT, 'acid.wasm-125.png'), shot.w, shot.h, shot.px)
  } finally { await at125.close() }
  assert.equal(failures.length, 0, failures.join('\n'))
} finally { await chrome.close(); await site.close() }
