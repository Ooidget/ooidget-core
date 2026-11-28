// layers.md's Pixel snap on the page: snap.json's panel drawn by the core on wasm as SVG in headless Chrome at 100 % and 125 %,
// held to the window's pixels (1 level per channel at 99.9 % of them), each hairline probe as many device pixels wide as the
// case says, the turned dithered gradient without bands; then at 125 % half a device pixel in, the same drawing moved.
//   OOIDGET_SNAP_OUT=<dir> ooidget_ui_kit_tests "[snap]"          (writes the window's, snap-100.png and snap-125.png)
//   node wasm/tests/snap.test.mjs <dir> [--variant os-lto] [--out <dir>]
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { columnError, compare, here, movedBy, readPng, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const native = process.argv[2], variant = arg('variant', 'os-lto'), OUT = arg('out')
assert.ok(native && fs.existsSync(native), 'the window\'s pixels: a folder with snap-100.png, snap-125.png (OOIDGET_SNAP_OUT)')
const c = JSON.parse(fs.readFileSync(path.join(here, 'snap.json'), 'utf8'))
const [W, H] = c.components[c.root].size
const components = Object.fromEntries(Object.entries(c.components).map(([n, w]) => [n, { widget: w }]))
const bg = [1, 3, 5].map(i => parseInt(c.background.slice(i, i + 2), 16))

// each hairline probe: how many device pixels across it are not the background, and whether a single one is fully inked
const probes = (img, k) => Object.entries(c.hairlines).map(([name, [x, y, dir, want]]) => {
  const px = Math.floor(x * k), py = Math.floor(y * k); let inked = 0, full = true
  for (let d = -3; d <= 3; ++d) {
    const i = ((dir === 'h' ? py + d : py) * img.w + (dir === 'h' ? px : px + d)) * 4
    if ([0, 1, 2].some(q => img.px[i + q] !== bg[q])) { ++inked; if (img.px[i + 1] < 0xf0) full = false }
  }
  return { name, inked, want, ok: inked === want && (want !== 1 || full) }
})

// a device pixel the comparison leaves out (snap.json's unheld): in the unsnapped box, or within band device pixels of the turned outline
const unheld = (x, y, k) => {
  const u = c.unheld, [ux, uy, uw, uh] = u.unsnapped.box, cx = (x + 0.5) / k, cy = (y + 0.5) / k
  if (cx >= ux && cx < ux + uw && cy >= uy && cy < uy + uh) return true
  const t = u['turned edges'], [bx, by, bw, bh] = t.box, q = -t.rotate * Math.PI / 180, mx = bx + bw / 2, my = by + bh / 2
  const lx = Math.cos(q) * (cx - mx) - Math.sin(q) * (cy - my), ly = Math.sin(q) * (cx - mx) + Math.cos(q) * (cy - my)
  const dx = Math.abs(lx) - bw / 2, dy = Math.abs(ly) - bh / 2
  const edge = dx > 0 || dy > 0 ? Math.hypot(Math.max(dx, 0), Math.max(dy, 0)) : -Math.max(dx, dy)   // (to the outline, either side)
  return edge * k <= t.band
}
const heldWithinOne = (A, B, k) => {
  let n = 0, within = 0, worst = 0; const off = []
  for (let y = 0; y < A.h; ++y) for (let x = 0; x < A.w; ++x) {
    if (unheld(x, y, k)) continue
    const i = (y * A.w + x) * 4, m = Math.max(...[0, 1, 2].map(q => Math.abs(A.px[i + q] - B.px[i + q]))); ++n
    if (m <= 1) ++within; else if (off.length < 8) off.push(`(${x},${y}) ${m}`)
    worst = Math.max(worst, m)
  }
  return { share: within / n, worst, off }   // (off: the first pixels more than a level apart)
}

const site = await serve()
let failed = 0
const show = async chrome => {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
  await chrome.evaluate(`show(${JSON.stringify({ runtime: 'wasm', bundle: { components }, name: c.root, w: W, h: H, page: c.background })})`)
}
try {
  for (const percent of [100, 125]) {
    const k = percent / 100, chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await show(chrome)
      const page = await chrome.shot(W, H), window = readPng(fs.readFileSync(path.join(native, `snap-${percent}.png`)))
      const d = compare(page, window), held = heldWithinOne(page, window, k), lines = probes(page, k)
      const err = columnError(page, k, c.turned.region, c.turned.under, c.turned.over, c.turned.frame)
      console.log(`${percent} %: page against window ${summary(d)}; outside what each antialiases its own way, within 1 level ${(held.share * 100).toFixed(3)} %, worst ${held.worst}${held.off.length ? ` at ${held.off.join(' ')}` : ''}; turned gradient's mean column error ${err.toFixed(4)}`)
      for (const l of lines) console.log(`   ${l.name}: ${l.inked} device pixels${l.ok ? '' : ` - WANTED ${l.want}`}`)
      if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `snap-${percent}.page.png`), page.w, page.h, page.px); writePng(path.join(OUT, `snap-${percent}.diff.png`), d.w, d.h, d.diff) }
      if (page.w !== window.w || held.share < 0.999 || err > 0.12 || lines.some(l => !l.ok)) ++failed
    } finally { await chrome.close() }
  }
  {   // (half a device pixel in: the engine lays the SVG on whole device pixels - the snapped drawing moved by one, the same pixels,
    // but for the turned outline's antialiased edge)
    const k = 1.25, shift = 0.4, chrome = await startChrome([`--force-device-scale-factor=${k}`])
    try {
      await show(chrome)
      const base = await chrome.shot(W + 2, H)
      await chrome.evaluate(`(async () => { document.getElementById('stage').style.left = '${shift}px'; current().draw(); await rafs(2) })()`)
      const m = movedBy(base, await chrome.shot(W + 2, H), shift * k, (x, y) => unheld(x, y, k))   // (a turned edge's coverage the engine computes a little differently elsewhere on the page)
      console.log(`125 %, ${shift} CSS px in: the unplaced drawing moved ${m.move} device px, worst difference ${m.worst}`)
      if (m.worst > 0) ++failed
    } finally { await chrome.close() }
  }
} finally { await site.close() }
console.log(failed ? `snap: ${failed} failed` : 'snap: all held')
process.exitCode = failed ? 1 : 0
