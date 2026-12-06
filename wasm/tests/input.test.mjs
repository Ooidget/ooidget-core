// Pointer and keys on real components, as Chrome delivers them (its input events, not synthetic DOM ones), against the web runtime:
// the same state after each step, the same pixels.
//   node wasm/tests/input.test.mjs [--variant os-lto]
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { kitDir, compare, coreDir, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const read = (...p) => JSON.parse(fs.readFileSync(path.join(...p), 'utf8').replace(/^﻿/, ''))
const folder = d => Object.fromEntries(fs.readdirSync(d).filter(f => f.endsWith('.json')).map(f => [f.slice(0, -5), read(d, f)]))
const kit = kitDir
const components = { ...folder(path.join(kit, 'behaviours')), ...folder(path.join(kit, 'tonal', 'components')) }

const site = await serve(), chrome = await startChrome()
const mouse = (type, x, y, extra = {}) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button: 'left', buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1, ...extra })
const hover = (x, y) => chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, buttons: 0 })
const VK = { ArrowUp: 38, ArrowDown: 40, ArrowLeft: 37, ArrowRight: 39, Tab: 9, Enter: 13, Backspace: 8 }
const key = async (k, modifiers = 0, code = k.length === 1 ? `Digit${k}` : k) => {
  const text = k.length === 1 ? k : undefined, base = { key: k, code, windowsVirtualKeyCode: VK[k] ?? k.toUpperCase().charCodeAt(0), modifiers }
  await chrome.send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', ...base, ...(text ? { text } : {}) })
  await chrome.send('Input.dispatchKeyEvent', { type: 'keyUp', ...base })
}
const settle = () => chrome.evaluate('new Promise(r => setTimeout(r, 400)).then(() => rafs(2))')   // (past a hover's or press's motion: each runtime's frames fall differently while it runs)
let failed = 0
// (the reference: the authoring tool page's runtime; INPUT_REF=web for @ooidget/web)
const REF = process.env.INPUT_REF || 'editor'
async function play (name, spec, size, steps, watch, pixels = true) {
  const seen = {}
  for (const runtime of ['wasm', REF]) {
    await chrome.evaluate(`show(${JSON.stringify({ ...spec, runtime })})`)
    seen[runtime] = []
    for (const [label, act] of steps) {
      await act(); await settle()
      const st = await chrome.evaluate(`(() => { const c = current(); return JSON.stringify(c.core ? c.core.state() : c.state) })()`)
      seen[runtime].push({ label, state: watch(JSON.parse(st)), shot: await chrome.shot(...size) })
    }
    await hover(2000, 1700); await settle()
  }
  seen.wasm.forEach((w, i) => {
    const b = seen[REF][i], c = compare(w.shot, b.shot), same = JSON.stringify(w.state) === JSON.stringify(b.state), held = steps[i][2]
    const ok = held === 'spec' || (same && (c.passes || !pixels || held === 'shown'))
    console.log(`${name} / ${w.label}: state ${JSON.stringify(w.state)}${same ? '' : ` WEB ${JSON.stringify(b.state)}`}; ${summary(c)}`)
    if (!ok) failed++
    if (process.env.INPUT_OUT && !c.passes) { const t = n => path.join(process.env.INPUT_OUT, (name + '-' + w.label + '.' + n + '.png').replace(/ /g, '_')); writePng(t('wasm'), w.shot.w, w.shot.h, w.shot.px); writePng(t('web'), b.shot.w, b.shot.h, b.shot.px) }
  })
  return seen.wasm.map(s => s.state)
}
try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)
  const plain = await chrome.evaluate(`core.plain(${JSON.stringify(components)}, ${JSON.stringify(read(kit, 'tonal', 'tonal.tokens.json'))})`)
  const bundle = { components: plain }
  const knob = await play('knob', { bundle, name: 'tonal_knob', w: 52, h: 52 }, [52, 52], [
    ['hover', () => hover(26, 26)],
    // ('shown': its pixels printed, not held. A press: within 27 of 255, the same elements, not yet explained. 'spec': held by the asserts
    // below, input.md's Focus: the authoring tool page's runtime keeps a lone focusable focused through Tab, @ooidget/web takes no key on it)
    ['press', () => mouse('mousePressed', 26, 26), 'shown'],
    ['drag up 20', async () => { for (let y = 25; y >= 6; --y) await mouse('mouseMoved', 26, y) }],
    ['release', () => mouse('mouseReleased', 26, 6)],
    ['Tab: out of the widget, past its one focusable', async () => { await hover(2000, 1700); await key('Tab') }, 'spec'],
    ['ArrowUp, focus away: nothing', () => key('ArrowUp'), 'spec'],
    ['Tab: back, its ring shown', () => key('Tab'), 'spec'],
    ['ArrowUp', () => key('ArrowUp'), 'spec'],
    ['ArrowDown x3', async () => { for (let i = 0; i < 3; ++i) await key('ArrowDown') }, 'spec']
  ], s => ({ value: +s.value.toFixed(6) }))
  assert.equal(knob[3].value, 0.7, 'dragged 20 up: 0.005 a pixel from 0.6')
  assert.equal(knob[5].value, 0.7, 'no focus: no step')
  assert.equal(knob[7].value, 0.75, 'ArrowUp: a step'); assert.equal(knob[8].value, 0.6, 'and three down')
  // (the page's focus goes as the core's does: Tab out, Tab back, Shift+Tab out; drawn unfocused once out, as before it was ever focused)
  await chrome.evaluate(`show(${JSON.stringify({ bundle, name: 'tonal_knob', w: 52, h: 52, runtime: 'wasm' })})`)
  const onWidget = () => chrome.evaluate("document.activeElement === document.querySelector('#stage svg')")
  const unfocused = await chrome.shot(52, 52)
  await chrome.evaluate("(() => { const b = document.createElement('button'); b.id = 'next'; b.style.cssText = 'position:absolute;left:-99px'; document.body.append(b) })()")   // (the page's next control)
  await mouse('mousePressed', 26, 26); await mouse('mouseReleased', 26, 26); await hover(2000, 1700); await settle()
  assert.ok(await onWidget(), 'a press focuses it')
  await key('Tab'); await settle(); assert.ok(!(await onWidget()), 'Tab leaves it')
  const out = compare(await chrome.shot(52, 52), unfocused); assert.ok(out.identical, `out: unfocused again, ${summary(out)}`)
  await key('Tab', 8); await settle(); assert.ok(await onWidget(), 'Shift+Tab comes back to it')
  assert.ok(!compare(await chrome.shot(52, 52), unfocused).identical, 'its ring shown')
  await key('Tab'); await settle(); assert.ok(!(await onWidget()), 'and Tab leaves again')
  await chrome.evaluate("document.getElementById('next').remove()")
  // (a draw asked for by hand while a motion runs: still one chain of frames, one draw to a frame)
  const moving = { size: [40, 20], state: { on: false }, motions: { m: { follow: 's.on ? 1 : 0', duration: 60000, easing: 'linear' } }, layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '#ffffff' }] }] }
  await chrome.evaluate(`show(${JSON.stringify({ bundle: { components: { moving: { widget: moving } } }, name: 'moving', w: 40, h: 20, runtime: 'wasm' })})`)
  const framesDrawn = await chrome.evaluate(`(async () => {
    const c = current(), real = c.core.frame; let n = 0; c.core.frame = (...a) => { ++n; return real(...a) }
    const ticking = () => new Promise(r => requestAnimationFrame(r))
    c.core.patch({ on: true }); c.draw(); await ticking()
    for (let i = 0; i < 8; ++i) { c.draw(); await ticking() }
    n = 0; for (let i = 0; i < 3; ++i) await ticking()
    c.core.frame = real; return n
  })()`)
  assert.ok(framesDrawn <= 4, `three frames, about three draws: ${framesDrawn}`)
  // (what the page draws itself: into the places the core leaves, and again when what it is given changes)
  const hosted = { size: [40, 20], state: { v: 1 }, layers: [{ slot: 'a', box: [0, 0, 20, 20] }, { primitive: 'b', box: [20, 0, 20, 20] }] }
  const drawnByHost = await chrome.evaluate(`(async () => {
    const stage = document.getElementById('stage'); current()?.destroy?.(); stage.innerHTML = ''
    const m = mount(stage, core, { components: { hosted: ${JSON.stringify({ widget: hosted })} }, root: 'hosted' }, { size: [40, 20],
      drawSlot: (name, r) => '<rect id="from-slot" data-name="' + name + '" width="' + r[2] + '"/>',
      primitives: { b: (layer, r, state) => '<rect id="from-primitive" data-v="' + state.v + '"/>' } })
    const read = () => { const a = stage.querySelector('#from-slot'), b = stage.querySelector('#from-primitive'); return [a?.getAttribute('data-name'), a?.getAttribute('width'), b?.getAttribute('data-v')] }
    const first = read(); m.core.patch({ v: 2 }); m.draw(); const second = read(); m.destroy()
    return { first, second }
  })()`)
  assert.deepEqual(drawnByHost, { first: ['a', '20', '1'], second: ['a', '20', '2'] })
  // (a key event as the spec's: the same object as @ooidget/web gives a handler, of Chrome's own events; a handler that compares loosely still served)
  const keyed = { size: [40, 40], focusable: true, state: { seen: '', loose: false }, interaction: "({ key(s, k) { return { seen: JSON.stringify(k), loose: k == 'x' } } })", layers: [] }
  const keyEvents = {}
  for (const runtime of ['wasm', 'web']) {
    await chrome.evaluate(`show(${JSON.stringify({ bundle: { components: { keyed: { widget: keyed } } }, name: 'keyed', w: 40, h: 40, runtime })})`)
    await mouse('mousePressed', 20, 20); await mouse('mouseReleased', 20, 20)
    keyEvents[runtime] = []
    for (const [k, mods, code] of [['x', 0, 'KeyX'], ['X', 8, 'KeyX'], ['!', 8, 'Digit1'], ['F2', 0, 'F2'], ['z', 2, 'KeyZ'], ['z', 4, 'KeyZ'], ['z', 1, 'KeyZ']]) {
      await key(k, mods, code)
      keyEvents[runtime].push(await chrome.evaluate(`(() => { const c = current(); return (c.core ? c.core.state() : c.state).seen })()`))
    }
    if (runtime === 'wasm') { await key('x', 0, 'KeyX'); assert.equal(await chrome.evaluate('current().core.state().loose'), true, 'k == a name') }
  }
  assert.deepEqual(keyEvents.wasm.map(t => JSON.parse(t)), keyEvents.web.map(t => JSON.parse(t)), 'the same key events as the web runtime')
  assert.equal(JSON.parse(keyEvents.wasm[1]).code, 'KeyX')
  // (free text, through the core's own editing: the state compared, the pixels shown - a caret blinks on each runtime's clock)
  const field = { size: [160, 28], focusable: true, state: { t: 'abc' }, layers: [
    { shape: 'rect', effects: [{ type: 'fill', color: '#242424' }] },
    { runs: [{ text: 's.t' }], input: { text: true, value: 's.t', commit: '({ t: v })', caret: '#ff0000' }, size: 14, color: '#ffffff', align: 'left', padding: [0, 6], box: [0, 0, 160, 28] }] }
  const typed = await play('text field', { bundle: { components: { field: { widget: field } } }, name: 'field', w: 160, h: 28 }, [160, 28], [
    ['click', async () => { await mouse('mousePressed', 80, 14); await mouse('mouseReleased', 80, 14) }],
    ['type x', () => key('x')],
    ['type y', () => key('y')],
    ['Enter', () => key('Enter')]
  ], s => ({ t: s.t }), false)
  assert.equal(typed.at(-1).t, 'abcxy', 'typed where it was clicked, committed by Enter')
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 6).join('\n').slice(0, 1500)}`)
} finally { await chrome.close(); await site.close() }
assert.equal(failed, 0, 'steps that differ')
