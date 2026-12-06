// The core on wasm, drawn as SVG, against the reference web runtime (@ooidget/web), by image diff in headless Chrome.
//   node wasm/tests/parity.test.mjs [--out <dir>] [--variant os-lto]
// With OOIDGET_RVSHAPER, OOIDGET_CONTROLS (folders, as tests/Shaper_test.cpp has them; served, never copied) also the Shaper.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { kitDir, compare, coreDir, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const OUT = arg('out'), variant = arg('variant', 'os-lto'), rv = process.env.OOIDGET_RVSHAPER, controls = process.env.OOIDGET_CONTROLS
const read = (...p) => JSON.parse(fs.readFileSync(path.join(...p), 'utf8').replace(/^﻿/, ''))
const folder = d => Object.fromEntries(fs.readdirSync(d).filter(f => f.endsWith('.json')).map(f => [f.slice(0, -5), read(d, f)]))
const kit = kitDir
const components = { ...folder(path.join(kit, 'behaviours')), ...folder(path.join(kit, 'tonal', 'components')), ...folder(path.join(kit, 'tonal', 'gallery')) }
const tokenFile = read(kit, 'tonal', 'tonal.tokens.json')

// (the folder holding both, served whole: their modules import each other by relative paths)
const common = rv && controls ? path.resolve(rv).split(path.sep).filter((p, i) => p === path.resolve(controls).split(path.sep)[i]).join(path.sep) : null
const under = (dir, f) => '/all/' + path.relative(common, path.join(path.resolve(dir), f)).split(path.sep).join('/')
const site = await serve(rv ? { '/all/': common } : {})
const chrome = await startChrome()
let failed = 0
const WEB_LACKS = /^tonal[-_]gallery($|_floating|_toolbar|_section)/
const check = async (label, spec, viewport) => {
  await chrome.evaluate(`show(${JSON.stringify({ ...spec, runtime: 'web' })})`); const web = await chrome.shot(...viewport)
  await chrome.evaluate(`show(${JSON.stringify({ ...spec, runtime: 'wasm' })})`); const wasm = await chrome.shot(...viewport)
  const c = compare(wasm, web); console.log(`${label}  ${summary(c)}`)
  let held = c
  if (!c.identical && !spec.bundle.modules) {   // (a difference: the authoring tool page's runtime as a third opinion)
    await chrome.evaluate(`show(${JSON.stringify({ ...spec, runtime: 'editor' })})`); const editor = await chrome.shot(...viewport)
    const s = compare(wasm, editor); console.log(`   against the authoring tool page's runtime: ${summary(s)}`)
    // (the toolbars' icons - a layer's "use": "$icon", from a child's props - @ooidget/web does not draw them: that case held to the authoring tool page's; the section, since the authoring tool's number field: @ooidget/web behind on it, wasm and the authoring tool page's alike to the pixel)
    if (WEB_LACKS.test(label)) held = s
  }
  if (OUT) {
    fs.mkdirSync(OUT, { recursive: true })
    writePng(path.join(OUT, `${label}.web.png`), web.w, web.h, web.px); writePng(path.join(OUT, `${label}.wasm.png`), wasm.w, wasm.h, wasm.px); writePng(path.join(OUT, `${label}.diff.png`), c.w, c.h, c.diff)
  }
  // (a fitted root at a fractional scale: laid out the same, to 0.01 of a unit, but @ooidget/web places its whole SVG by a CSS transform
  // on a fractional pixel, where this renderer writes the place into the document: edges differ by antialiasing, nothing more)
  const within = label.startsWith('shaper') ? held.edge <= 0.015 && held.over <= 100 : held.passes
  if (!within) failed++
  return c
}
try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}`)
  // both given the same plain components: @ooidget/web has no inheritance step, and takes tokens in fewer places than the kit uses them
  const resolved = await chrome.evaluate(`core.plain(${JSON.stringify(components)}, ${JSON.stringify(tokenFile)})`)
  const tonal = { components: resolved }
  const small = { components: { toggle: read(kit, '..', 'wasm', 'tests', 'toggle.json') } }
  await check('toggle', { bundle: small, name: 'toggle', w: 96, h: 32, state: { label: 'Loop' } }, [96, 32])
  for (const value of [0, 0.3, 0.75, 1]) await check(`tonal-knob-${value}`, { bundle: tonal, name: 'tonal_knob', w: 52, h: 52, state: { value } }, [52, 52])
  // (a painter's calls as elements: each kind, against the reference's)
  const painted = `(g, box, s) => { g.fill([0, 0, 200, 80], '#202024', 1, 4); g.outline([4.3, 4.3, 60, 30], '#ffffff', 1.4, 3, 0.5); g.line(70, 6, 110, 30, 0xff8000, 2); g.polyline([120, 6, 140, 30, 160, 6], '#80ff80', 2, 1, true)
    g.polygon([170, 6, 190, 6, 180, 30], '#8080ff', 0.75); g.circle(14, 54, 9, '#ff0000'); g.ellipse(44, 54, 12, 8, '#00ff00', 0.5); g.ellipseOutline(74, 54, 12, 8, '#0000ff', 2); g.arc(104, 54, 10, 20, 300, '#ffffff', 2, 1, true)
    g.linearFill([120, 40, 30, 30], 120, 40, 150, 70, [[0, '#ff0000'], [1, '#0000ff', 0.5]], 3); g.radial(170, 55, 14, 10, 170, 50, [[0, '#ffffff'], [1, '#000000']])
    g.pushOpacity(0.5); g.pushView(2, 0, 0); g.clip([0, 0, 10, 10]); g.fill([2, 34, 40, 4], '#ffff00'); g.unclip(); g.popTransform(); g.popOpacity() }`
  await check('painter', { bundle: { components: { p: { widget: { size: [200, 80], painters: { p: painted }, layers: [{ paint: 'p' }] } } } }, name: 'p', w: 200, h: 80 }, [200, 80])
  const [gw, gh] = resolved.tonal_gallery.widget.size
  await check('tonal-gallery', { bundle: tonal, name: 'tonal_gallery', w: gw, h: gh }, [Math.min(gw, 2400), Math.min(gh, 1800)])
  for (const n of Object.keys(resolved).filter(k => k.startsWith('tonal_gallery_'))) { const [w, h] = resolved[n].widget.size || [480, 80]; await check(n, { bundle: tonal, name: n, w, h }, [Math.min(w, 2400), Math.min(h, 1800)]) }
  if (rv && controls) {
    const files = (dir, prefix) => fs.readdirSync(dir).filter(f => /\.(json|js)$/.test(f))
      .map(f => ({ f, stem: f.replace(/\.(json|js)$/, ''), dir, prefix }))
    const comps = {}, modules = {}, urls = {}
    for (const { f, stem, dir, prefix } of [...files(controls, 'controls/'), ...files(rv, '')]) {
      if (f.endsWith('.json')) { const j = read(dir, f); if (j && typeof j === 'object' && j.widget) comps[prefix + stem] = j } else if (stem !== 'audio' && stem !== 'themes') {
        modules[prefix + stem] = fs.readFileSync(path.join(dir, f), 'utf8'); urls[prefix + stem] = under(dir, f)
      }
    }
    await chrome.evaluate(`(async () => {
      const urls = ${JSON.stringify(urls)}, map = {}
      for (const [k, u] of Object.entries(urls)) map[k] = await import(u)
      web.registerModules(map)
      const { theme } = await import(${JSON.stringify(under(rv, 'themes.js'))})
      window.shaperTokens = theme('violet', 'dark')
      for (const f of ${JSON.stringify(read(rv, 'fonts.json'))}) { const face = new FontFace(f.family, 'url(' + JSON.stringify(${JSON.stringify(under(rv, 'assets'))} + '/' + f.src) + ')', f.weight ? { weight: f.weight } : {}); document.fonts.add(face); await face.load() }
      core.ports.clear(); return true })()`)
    const tokens = await chrome.evaluate('shaperTokens')
    const bundle = { components: comps, modules, tokens, tokenFile: { theme: tokens } }
    // (the web runtime is given its modules as objects, registered above: the page's show() registers nothing new for it)
    for (const [w, h] of [[1100, 700], [800, 560]]) await check(`shaper-${w}x${h}`, { bundle: { ...bundle }, name: 'shaper_app', w, h, fit: true, page: '#0b090f', assetBase: under(rv, 'assets') + '/' }, [w, h])
  } else console.log('Shaper: left out (no OOIDGET_RVSHAPER and OOIDGET_CONTROLS)')
  console.log(`the most interrupts of any script call: ${await chrome.evaluate("current().core ? current().core.diagnostics().interruptsPeak : -1")}`)
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 10).join('\n').slice(0, 2000)}`)
} finally { await chrome.close(); await site.close() }
assert.equal(failed, 0, 'cases outside the spec\'s tolerance')
