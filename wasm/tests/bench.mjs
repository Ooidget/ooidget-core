// What a frame costs, against @ooidget/web, in headless Chrome: a knob turned, and a big panel under a moving pointer and under a
// changing value. Each tick timed on the page's own thread: a change, then its frame drawn, synchronously for both (the web
// runtime's own requestAnimationFrame fires inside the wait), and what the browser does after (style, layout, paint) by a
// forced layout read. Not a load test: a few hundred frames, one page.
//   node wasm/tests/bench.mjs [--variant os-lto] [--ticks 200] [--trace]
// --trace: where the time of the pointer sweep over the big panel goes: the page's thread by event, the wasm and JS by function.
import fs from 'node:fs'
import path from 'node:path'
import { kitDir, coreDir, serve, startChrome } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const TICKS = +arg('ticks', 200), variant = arg('variant', 'os-lto')
const read = (...p) => JSON.parse(fs.readFileSync(path.join(...p), 'utf8').replace(/^﻿/, ''))
const folder = d => Object.fromEntries(fs.readdirSync(d).filter(f => f.endsWith('.json')).map(f => [f.slice(0, -5), read(d, f)]))
const kit = kitDir
const components = { ...folder(path.join(kit, 'behaviours')), ...folder(path.join(kit, 'tonal', 'components')), ...folder(path.join(kit, 'tonal', 'gallery')) }

const pageBench = `window.bench = async ({ ticks, act }) => {
  const c = current(), wasm = !!c.core, svg = document.querySelector('#stage svg'), times = [], core = [], bytes = [], parse = [], render = []
  const change = new Function('c', 'i', 'wasm', 'svg', act)
  for (let i = 0; i < ticks; ++i) {
    const t0 = performance.now()
    change(c, i, wasm, svg)
    if (wasm) {
      c.draw(t0)
      core.push(window.core.stats.boundaryMs); parse.push(window.core.stats.parseMs); bytes.push(window.core.stats.boundaryBytes); render.push(c.renderer.stats.ms)
    }
    await new Promise(r => requestAnimationFrame(r))   // (the runtime's own frame, for the web one; for both the browser's turn ends here)
    const t1 = performance.now()
    svg.getBBox?.(); document.body.offsetHeight
    times.push(t1 - t0)
  }
  const stat = a => { const s = [...a].sort((x, y) => x - y); return a.length ? { median: +s[s.length >> 1].toFixed(3), p95: +s[Math.floor(s.length * .95)].toFixed(3), max: +s.at(-1).toFixed(3) } : null }
  const out = { tick: stat(times) }
  if (wasm) Object.assign(out, { coreFrame: stat(core), decode: stat(parse), bytes: stat(bytes), renderDom: stat(render) })
  else { const st = c.stats(); out.webRender = { renders: st.renders, meanMs: +(st.ms / Math.max(1, st.renders)).toFixed(3), maxMs: st.max } }
  return out
}; true`
// a burst timed with nothing between the ticks: the JS cost alone, with no wait for a frame
const pageBurst = `window.burst = ({ ticks, act }) => {
  const c = current(), wasm = !!c.core, svg = document.querySelector('#stage svg'), change = new Function('c', 'i', 'wasm', 'svg', act)
  const t0 = performance.now(); for (let i = 0; i < ticks; ++i) { change(c, i, wasm, svg); if (wasm) c.draw(t0 + i * 16) }
  return (performance.now() - t0) / ticks
}; true`

const setValue = key => `const v = 0.5 + 0.45 * Math.sin(i / 7); if (wasm) c.core.patch({ ${key}: v }); else c.setState({ ${key}: v }, { silent: true })`
const movePointer = (W, H) => `const x = (i * 5) % ${W} + 2, y = (i * 3) % ${H} + 2; svg.dispatchEvent(new PointerEvent('pointermove', { clientX: x, clientY: y, bubbles: true, pointerType: 'mouse' }))`

const site = await serve(), chrome = await startChrome()
// the sweep once more, under Chrome's tracing and its sampling profiler
async function traced (act) {
  const events = []; chrome.on('Tracing.dataCollected', p => events.push(...p.value))
  const done = new Promise(r => chrome.on('Tracing.tracingComplete', r))
  await chrome.send('Profiler.enable'); await chrome.send('Profiler.setSamplingInterval', { interval: 200 })
  await chrome.send('Tracing.start', { transferMode: 'ReportEvents', traceConfig: { includedCategories: ['devtools.timeline', 'disabled-by-default-devtools.timeline', 'blink', 'cc', 'viz'] } })
  await chrome.send('Profiler.start')
  const r = await chrome.evaluate(`bench(${JSON.stringify({ ticks: TICKS, act })})`)
  const profile = (await chrome.send('Profiler.stop')).result.profile
  await chrome.send('Tracing.end'); await done
  const threads = {}; for (const e of events) if (e.name === 'thread_name') threads[`${e.pid}.${e.tid}`] = e.args.name
  const byThread = {}
  for (const e of events) {
    if (e.ph !== 'X' || !e.dur) continue
    const t = threads[`${e.pid}.${e.tid}`] || '?', o = byThread[t] ??= {}
    const x = o[e.name] ??= { ms: 0, n: 0, max: 0 }; x.ms += e.dur / 1000; x.n++; x.max = Math.max(x.max, e.dur / 1000)
  }
  const wrappers = /^(RunTask|ThreadControllerImpl|ProxyMain|WebFrameWidgetImpl|Blink\.Animate|PageAnimator|FrameRequestCallback|AsyncTask|Graphics\.Pipeline|Scheduler|ProxyImpl)/
  const top = (o, k) => Object.entries(o).filter(([n]) => !wrappers.test(n)).sort((a, b) => b[1].ms - a[1].ms).slice(0, k).map(([n, x]) => `${n} ${(x.ms / TICKS).toFixed(3)} a tick x${(x.n / TICKS).toFixed(1)} (max ${x.max.toFixed(1)})`).join('; ')
  console.log(`traced sweep: ${JSON.stringify(r)}`)
  for (const t of ['CrRendererMain', 'Compositor', 'CrGpuMain', 'VizCompositorThread']) if (byThread[t]) console.log(`  ${t}, ms: ${top(byThread[t], t === 'CrRendererMain' ? 24 : 6)}`)
  const self = new Map(), dt = profile.timeDeltas; const byId = new Map(profile.nodes.map(n => [n.id, n]))
  profile.samples.forEach((id, i) => { const n = byId.get(id).callFrame.functionName || '(anonymous)'; self.set(n, (self.get(n) || 0) + (dt[i] || 0) / 1000) })
  console.log(`  by function, self ms a tick: ${[...self].sort((a, b) => b[1] - a[1]).slice(0, 24).map(([n, ms]) => `${n.replace(/nlohmann::[^ ]*basic_json<.*?void>/, 'json').slice(0, 70)} ${(ms / TICKS).toFixed(3)}`).join('; ')}`)
}
try {
  // startup, cold: each runtime loaded alone
  const starts = { wasm: [], web: [] }
  for (let k = 0; k < 3; ++k) {
    await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${variant}&x=${k}`)
    starts.wasm.push(await chrome.evaluate('coreStartup')); starts.web.push(await chrome.evaluate('webStartup'))
  }
  console.log(`load + compile, same origin, cached by the third: wasm ${starts.wasm.map(v => v.toFixed(1))} ms; web module ${starts.web.map(v => v.toFixed(1))} ms`)
  await chrome.evaluate(pageBench); await chrome.evaluate(pageBurst)
  const plain = await chrome.evaluate(`core.plain(${JSON.stringify(components)}, ${JSON.stringify(read(kit, 'tonal', 'tonal.tokens.json'))})`)
  const bundle = { components: plain }
  const [gw, gh] = plain.tonal_gallery.widget.size
  const scenes = [
    ['knob turned', { name: 'tonal_knob', w: 52, h: 52 }, setValue('value')],
    ['big panel, pointer moving', { name: 'tonal_gallery', w: gw, h: gh }, movePointer(gw, gh)],
    ['big panel, one value changing', { name: 'tonal_gallery', w: gw, h: gh }, setValue('anything')]
  ]
  for (const [label, spec, act] of scenes) {
    for (const runtime of ['web', 'wasm']) {
      const t0 = await chrome.evaluate(`(async () => { const t = performance.now(); await show(${JSON.stringify({ bundle, ...spec, runtime })}); return performance.now() - t })()`)
      const first = await chrome.evaluate(`(() => { const t = performance.now(); const c = current(); if (c.core) { c.draw() } return performance.now() - t })()`)
      const r = await chrome.evaluate(`bench(${JSON.stringify({ ticks: TICKS, act })})`)
      const burst = await chrome.evaluate(`burst(${JSON.stringify({ ticks: TICKS, act })})`)
      console.log(`${label} / ${runtime}: mount+settle ${t0.toFixed(0)} ms, burst ${burst.toFixed(3)} ms a tick (JS only; the web runtime's frame is not in it), ${JSON.stringify(r)}${first > 0.05 && runtime === 'wasm' ? `, a settled redraw ${first.toFixed(3)} ms` : ''}`)
    }
  }
  if (process.argv.includes('--trace')) {
    await chrome.evaluate(`show(${JSON.stringify({ bundle, name: 'tonal_gallery', w: gw, h: gh, runtime: 'wasm' })})`)
    await traced(movePointer(gw, gh))
  }
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 5).join('\n').slice(0, 1200)}`)
} finally { await chrome.close(); await site.close() }
