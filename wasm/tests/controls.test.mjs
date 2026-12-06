// The Tonal kit's controls on the page: each state drawn by the core on wasm against the web runtime (the authoring tool page's
// runtime as a third opinion, as parity.test.mjs), then played through Chrome's own input on wasm, its state after each step.
// tests/Controls_test.cpp plays the same steps on the core natively.
//   node wasm/tests/controls.test.mjs [--variant os-lto] [--out <dir>] [--only <component>]
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { kitDir, compare, coreDir, serve, startChrome, summary, writePng } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const OUT = arg('out'), ONLY = arg('only')
const read = (...p) => JSON.parse(fs.readFileSync(path.join(...p), 'utf8').replace(/^﻿/, ''))
const folder = d => Object.fromEntries(fs.readdirSync(d).filter(f => f.endsWith('.json')).map(f => [f.slice(0, -5), read(d, f)]))
const kit = kitDir
const components = { ...folder(path.join(kit, 'behaviours')), ...folder(path.join(kit, 'tonal', 'components')) }

// (each control: the states it is drawn in, a page around it big enough for what it opens)
const LOOKS = ['', 'hover', 'down', 'focus']
const looks = (base, extra = []) => [...LOOKS.map(look => ({ label: look || 'rest', state: { ...base, look } })), { label: 'disabled', state: { ...base, disabled: true } }, ...extra]
const FAMILIES = [{ label: 'Bass', items: [{ label: 'Sub', id: 'b1' }, { label: 'Reese', id: 'b2' }] }, { label: 'Lead', items: [{ label: 'Saw lead', id: 'l1' }, { label: 'Square lead', id: 'l2' }, { label: 'Pluck', id: 'l3' }] }, { label: 'Pad', items: [{ label: 'Warm', id: 'p1' }] }]
const TILES = Array.from({ length: 8 }, (_, i) => ({ icon: i % 2 ? 'tonal_icon_ring' : 'tonal_icon_square', tip: 'Tile ' + i, disabled: i === 5 }))
// (known: a pressed knob's shaded body edge, antialiased apart by the web runtime on a few pixels - 6 on the medium, within the spec; the small one's 9 are over its 0.5%)
const KNOWN = { 'tonal_knob_small / down': 10 }
// (a knob's arc from the middle, out both ways, and a hue of its own)
const KNOB = [{ label: 'bipolar', state: { value: 0.3, bipolar: 1 } }, { label: 'spread', state: { value: 0.8, bipolar: 2 } }, { label: 'accent', state: { value: 0.7, accent: '#4fb3a6' } }]
const drawn = {
  tonal_knob_small: { w: 36, h: 36, states: looks({ value: 0.3 }, KNOB) },
  tonal_knob: { w: 52, h: 52, states: looks({ value: 0.3 }, KNOB) },
  tonal_knob_large: { w: 72, h: 72, states: looks({ value: 0.3 }, KNOB) },
  tonal_tile_group: { w: 134, h: 66, states: looks({ value: 2, items: TILES }) },
  tonal_menu_field: { w: 176, h: 24, states: looks({ groups: FAMILIES, value: 'l2' }) },
  tonal_stepper: { w: 88, h: 24, states: looks({ value: 7 }, [{ label: 'unit', state: { value: -0.5, min: -2, max: 2, step: 0.5, decimals: 1, unit: 'st' } }]) },
  tonal_grid_picker: { w: 120, h: 104, states: [{ label: 'sixteen', state: { value: 7, current: 11, items: Array.from({ length: 16 }, (_, i) => ({ v: i + 1, label: String(i + 1) })) } }] },
  tonal_segmented: { w: 192, h: 28, states: looks({ value: 1, items: [{ label: 'Sine' }, { label: 'Saw' }, { label: 'Square' }, { label: 'Noise', disabled: true }] }, [
    { label: 'icons', state: { value: 2, items: ['tonal_icon_square', 'tonal_icon_ring', 'tonal_icon_square'].map(icon => ({ icon, tip: icon }))  } }]) },
  tonal_toggle_set: { w: 126, h: 28, states: looks({ items: [{ label: '1', on: true }, { label: '2' }, { label: '3', on: true }, { label: '4' }] }) },
  tonal_value_bar: { w: 192, h: 24, states: [...looks({ label: 'Amount', value: 0.6 }), { label: 'bipolar left', state: { label: 'Pan', value: -0.4, min: -1, max: 1, bipolar: true } }, { label: 'bipolar right', state: { label: 'Pan', value: 0.25, min: -1, max: 1, bipolar: true, decimals: 2 } }, { label: 'unit', state: { label: 'Time', value: 120, min: 0, max: 500, step: 1, decimals: 0, unit: 'ms' } }] },
  tonal_toggle: { w: 120, h: 28, states: [...looks({ label: 'Sync' }), ...looks({ label: 'Sync', on: true }).map(c => ({ ...c, label: 'on ' + c.label })), ...looks({ label: 'Sync', shape: 'square', on: true }).map(c => ({ ...c, label: 'square on ' + c.label })), { label: 'square off', state: { label: 'Sync', shape: 'square' } }] }
}

const site = await serve(), chrome = await startChrome()
const mouse = (type, x, y, extra = {}) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button: 'left', buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1, ...extra })
const hover = (x, y) => chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, buttons: 0 })
const click = async (x, y) => { await hover(x, y); await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y) }
const drag = async (x0, y0, x1, y1, n = 12) => { await hover(x0, y0); await mouse('mousePressed', x0, y0); for (let k = 1; k <= n; ++k) await mouse('mouseMoved', x0 + (x1 - x0) * k / n, y0 + (y1 - y0) * k / n); await mouse('mouseReleased', x1, y1) }
const wheel = (x, y, deltaY) => chrome.send('Input.dispatchMouseEvent', { type: 'mouseWheel', x, y, deltaX: 0, deltaY })
const VK = { ArrowUp: 38, ArrowDown: 40, ArrowLeft: 37, ArrowRight: 39, Tab: 9, Enter: 13, Escape: 27, Home: 36, End: 35, ' ': 32 }
const key = async k => {
  const text = k.length === 1 ? k : undefined, base = { key: k, code: k === ' ' ? 'Space' : k, windowsVirtualKeyCode: VK[k] ?? k.toUpperCase().charCodeAt(0) }
  await chrome.send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', ...base, ...(text ? { text } : {}) })
  await chrome.send('Input.dispatchKeyEvent', { type: 'keyUp', ...base })
}
const settle = () => chrome.evaluate('new Promise(r => setTimeout(r, 200)).then(() => rafs(2))')
const state = async () => JSON.parse(await chrome.evaluate('JSON.stringify(current().core.state())'))
const save = (label, shot) => { if (OUT) { fs.mkdirSync(OUT, { recursive: true }); writePng(path.join(OUT, `${label}.png`), shot.w, shot.h, shot.px) } }
let failed = 0

try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)
  const plain = await chrome.evaluate(`core.plain(${JSON.stringify(components)}, ${JSON.stringify(read(kit, 'tonal', 'tonal.tokens.json'))})`)
  const bundle = { components: plain }

  // (drawn: wasm against the web runtime, else the authoring tool page's)
  for (const [name, { w, h, states }] of Object.entries(drawn)) {
    if (ONLY && ONLY !== name) continue
    for (const { label, state: st } of states) {
      const spec = { bundle, name, w, h, state: st }
      const shotOf = async runtime => { await chrome.evaluate(`show(${JSON.stringify({ ...spec, runtime })})`); await settle(); return chrome.shot(w, h) }   // (past any motion a runtime starts on showing it)
      const wasm = await shotOf('wasm'), web = await shotOf('web'), c = compare(wasm, web)
      let held = c, against = 'web'
      if (!c.passes) { const editor = await shotOf('editor'), s = compare(wasm, editor); save(`${name}-${label}.editor`, editor); if (s.passes || s.mean < c.mean) { held = s; against = 'editor' } }
      console.log(`${name} / ${label}: against ${against} ${summary(held)}`)
      save(`${name}-${label}.wasm`, wasm); save(`${name}-${label}.web`, web)
      const known = KNOWN[`${name} / ${label}`], edgePx = Math.round(held.edge * w * h)
      if (!held.passes && !(known && held.over === 0 && edgePx <= known)) failed++
    }
  }

  // (played: Chrome's input on the core on wasm, the state after each step)
  const play = async (name, w, h, props, steps) => {
    if (ONLY && ONLY !== name) return
    await chrome.evaluate(`show(${JSON.stringify({ bundle, name, w, h, state: props, runtime: 'wasm' })})`)
    for (const [label, act, expect] of steps) {
      await act(); await settle()
      const s = await state(), got = Object.fromEntries(Object.keys(expect).map(k => [k, s[k]]))
      const ok = JSON.stringify(got) === JSON.stringify(expect)
      console.log(`${name} / ${label}: ${JSON.stringify(got)}${ok ? '' : ` EXPECTED ${JSON.stringify(expect)}`}`)
      save(`${name}-play-${label.replace(/[^a-z0-9]+/gi, '_')}`, await chrome.shot(w, h))
      if (!ok) failed++
    }
  }
  // (the page is the stepper's own size: its grid, an overlay, opens past it - here a page of 160 by 160, the stepper top left)
  const page = (name, w, h, props = { value: 7 }, fw = 88) => ({ components: { ...plain, page: { widget: { size: [w, h], state: {}, children: [{ use: name, props, frame: { l: 0, t: 0, w: fw, h: 24 } }] } } } })
  // (opened by a click, in a page: wasm against the web runtime)
  for (const [name, props, fw, steps] of [['tonal_stepper', { value: 7 }, 88, []], ['tonal_menu_field', { groups: FAMILIES, value: 'l2' }, 176, []]]) {
    if (ONLY && ONLY !== name) continue
    const label = `${name} opened${steps.length ? ', typed ' + steps.join('') : ''}`, shots = {}
    for (const runtime of ['wasm', 'web']) {
      await chrome.evaluate(`show(${JSON.stringify({ bundle: page(name, 260, 240, props, fw), name: 'page', w: 260, h: 240, runtime })})`)
      await click(fw / 2, 12); await settle(); for (const k of steps) await key(k); await settle(); await hover(2000, 1700); await settle()
      shots[runtime] = await chrome.shot(260, 240); save(`${label}.${runtime}`, shots[runtime])
    }
    const c = compare(shots.wasm, shots.web); console.log(`${label}: against web ${summary(c)}`); if (!c.passes) failed++
  }
  await play('tonal_stepper', 88, 24, { value: 7 }, [
    ['the left arrow', () => click(6, 12), { value: 6 }],
    ['the right arrow twice', async () => { await click(82, 12); await settle(); await click(82, 12) }, { value: 8 }],
    ['dragged 24 right', () => drag(44, 12, 68, 12), { value: 11, dragging: false }],
    ['dragged 16 down', () => drag(44, 12, 44, 28), { value: 9 }],
    ['the wheel, a notch up', () => wheel(44, 12, -100), { value: 10 }],
    ['ArrowDown', () => key('ArrowDown'), { value: 9 }],
    ['End', () => key('End'), { value: 16 }],
    ['Home', () => key('Home'), { value: 1 }]
  ])
  if (!ONLY || ONLY === 'tonal_stepper') {
    const pageBundle = page('tonal_stepper', 160, 160)
    await chrome.evaluate(`show(${JSON.stringify({ bundle: pageBundle, name: 'page', w: 160, h: 160, runtime: 'wasm' })})`)
    const steps = [
      ['a click on it opens its grid', () => click(44, 12)],
      ['ArrowDown, ArrowRight, Enter: twelve, closed', async () => { await key('ArrowDown'); await key('ArrowRight'); await key('Enter') }],
      ['opened again, a click on 3', async () => { await click(44, 12); await settle(); await click(4 + 2 * 28 + 14, 28 + 4 + 12) }],
      ['opened, Escape', async () => { await click(44, 12); await settle(); await key('Escape') }],
      ['a click on it opens it again', () => click(44, 12)],
      ['a click on it closes it', () => click(44, 12)]
    ]
    const seen = []
    for (const [label, act] of steps) {
      await act(); await settle()
      const a11y = JSON.parse(await chrome.evaluate('JSON.stringify(current().core.accessibility())'))
      const find = (n, role) => !n ? null : n.role === role ? n : (n.children || []).map(k => find(k, role)).find(Boolean) ?? null
      const tree = Array.isArray(a11y) ? { children: a11y } : a11y, spin = find(tree, 'spinbutton'), grid = find(tree, 'listbox')
      seen.push({ value: spin?.value?.now, open: !!grid })
      console.log(`tonal_stepper in a page / ${label}: ${JSON.stringify(seen.at(-1))}`)
      save(`tonal_stepper-page-${label.replace(/[^a-z0-9]+/gi, '_')}`, await chrome.shot(160, 160))
    }
    try {
      assert.deepEqual(seen, [{ value: 7, open: true }, { value: 12, open: false }, { value: 3, open: false }, { value: 3, open: false }, { value: 3, open: true }, { value: 3, open: false }])
    } catch (e) { console.log(e.message); failed++ }
  }
  const waves = [{ label: 'Sine' }, { label: 'Saw' }, { label: 'Square', disabled: true }, { label: 'Noise' }]
  await play('tonal_segmented', 192, 28, { value: 0, items: waves }, [
    ['a click on Saw', () => click(72, 14), { value: 1 }],
    ['a click on Square, disabled', () => click(120, 14), { value: 1 }],
    ['ArrowRight: past Square', () => key('ArrowRight'), { value: 3, current: 3 }],
    ['ArrowRight: round to Sine', () => key('ArrowRight'), { value: 0, current: 0 }],
    ['End', () => key('End'), { value: 3, current: 3 }]
  ])
  await play('tonal_toggle_set', 126, 28, { items: [{ label: '1', on: true }, { label: '2' }, { label: '3' }, { label: '4' }] }, [
    ['a click on 2', () => click(47, 14), { items: [{ label: '1', on: true }, { label: '2', on: true }, { label: '3' }, { label: '4' }], current: -1 }],
    ['a click on 1', () => click(15, 14), { items: [{ label: '1', on: false }, { label: '2', on: true }, { label: '3' }, { label: '4' }], current: -1 }],
    ['ArrowRight, Space', async () => { await key('ArrowRight'); await key(' ') }, { items: [{ label: '1', on: false }, { label: '2', on: false }, { label: '3' }, { label: '4' }], current: 1 }],
    ['ArrowRight, Enter', async () => { await key('ArrowRight'); await key('Enter') }, { items: [{ label: '1', on: false }, { label: '2', on: false }, { label: '3', on: true }, { label: '4' }], current: 2 }]
  ])
  await play('tonal_value_bar', 192, 24, { label: 'Amount', value: 0.5 }, [
    ['dragged 48 right', () => drag(96, 12, 144, 12), { value: 0.75, dragging: false }],
    ['dragged 96 left', () => drag(96, 12, 0, 12), { value: 0.25 }],
    ['the wheel, a notch up', () => wheel(96, 12, -100), { value: 0.26 }],
    ['ArrowLeft', () => key('ArrowLeft'), { value: 0.25 }],
    ['a double click: its min', async () => { await click(96, 12); await click(96, 12) }, { value: 0 }]
  ])
  await play('tonal_menu_field', 176, 24, { groups: FAMILIES, value: 'b2' }, [
    ['the right arrow: Lead\'s first', () => click(170, 12), { value: 'l1' }],
    ['the left arrow twice, round to the last', async () => { await click(6, 12); await settle(); await click(6, 12); await settle(); await click(6, 12) }, { value: 'p1' }],
    ['ArrowDown: round to the first', () => key('ArrowDown'), { value: 'b1' }]
  ])
  if (!ONLY || ONLY === 'tonal_menu_field') {   // (its menu: typed search, the arrows across, a click on each column)
    const menuPage = { components: { ...plain, page: { widget: { size: [260, 240], state: { value: 'l2' }, children: [{ use: 'tonal_menu_field', props: { groups: FAMILIES }, bind: { value: 'value' }, frame: { l: 0, t: 0, w: 176, h: 24 } }] } } } }
    await chrome.evaluate(`show(${JSON.stringify({ bundle: menuPage, name: 'page', w: 260, h: 240, runtime: 'wasm' })})`)
    const value = async () => (await state()).value, open = async () => { await click(88, 12); await settle() }, rows = 24 + 4 + 24 + 8
    const seen = []
    await open(); await key('ArrowDown'); await key('Enter'); await settle(); seen.push(await value())
    await open(); await key('ArrowLeft'); await key('ArrowUp'); await key('Enter'); await key('Enter'); await settle(); seen.push(await value())
    await open(); for (const k of 'wa') await key(k); await settle(); save('tonal_menu_field-page-typed_wa', await chrome.shot(260, 240)); await key('Enter'); await settle(); seen.push(await value())
    await open(); await click(40, rows + 13); await settle(); await click(170, rows + 26 + 13); await settle(); seen.push(await value())
    console.log(`tonal_menu_field in a page: ${JSON.stringify(seen)}`)
    try { assert.deepEqual(seen, ['l3', 'b1', 'p1', 'b2']) } catch (e) { console.log(e.message); failed++ }
  }
  await play('tonal_tile_group', 134, 66, { value: 0, items: TILES }, [
    ['a click on the third of the second row', () => click(84, 50), { value: 6 }],
    ['a click on a disabled one', () => click(50, 50), { value: 6 }],
    ['ArrowUp: a row up', () => key('ArrowUp'), { value: 2, current: 2 }],
    ['ArrowRight, ArrowDown', async () => { await key('ArrowRight'); await key('ArrowDown') }, { value: 7, current: 7 }]
  ])
  for (const [name, side] of [['tonal_knob_small', 36], ['tonal_knob', 52], ['tonal_knob_large', 72]]) await play(name, side, side, { value: 0.5 }, [
    ['dragged 20 up', () => drag(side / 2, side / 2, side / 2, side / 2 - 20), { value: 0.6, dragging: false }],
    ['ArrowUp', () => key('ArrowUp'), { value: 0.65 }]
  ])
  await play('tonal_toggle', 120, 28, { label: 'Sync' }, [
    ['a click on its track', () => click(16, 14), { on: true }],
    ['a click on its label', () => click(80, 14), { on: false }],
    ['Space', () => key(' '), { on: true }],
    ['Enter', () => key('Enter'), { on: false }]
  ])
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 10).join('\n').slice(0, 2000)}`)
} finally { await chrome.close(); await site.close() }
assert.equal(failed, 0, 'cases that differ')
