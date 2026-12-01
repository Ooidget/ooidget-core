// The module's own promises, headless in Node: the draw list, the 32-bit traps, the script budget, kept drawings not sent twice.
//   node --test wasm/tests/core.test.mjs
import { before, test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { createCore } from '../core.mjs'
import { buildDir, kitDir } from './helpers.mjs'

const dial = { size: [40, 40], state: { value: 0.6 }, layers: [{ shape: 'rect', boxExpr: '[0, 0, 40 * s.value, 40]', effects: [{ type: 'fill', color: '#ffffff' }] }, { text: 's.value', size: 10 }] }
let core
before(async () => { core = await createCore({ moduleUrl: pathToFileURL(path.join(buildDir, process.env.VARIANT || 'os-lto', 'ooidget-core.js')).href, measure: false }) })
const pressable = handlers => core.widget({ components: { t: { widget: { size: [10, 10], state: {}, layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '#ffffff' }] }], interaction: `({ ${handlers} })` } } }, root: 't' })

test('selection, drawn menus and findAll cross the boundary', () => {
  const page = { size: [120, 20], state: { tag: 'page' }, layers: [{ text: "'hello world'", box: [0, 0, 120, 20], selectable: true }] }
  const menu = { size: [200, 100], state: { picked: '' }, layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '#ffffff' }] }], interaction: "({ context() { return { $menu: [{ id: 'drop', label: 'Drop' }] } }, menu(s, id) { return { picked: id } } })" }
  const w = core.widget({ components: { page: { widget: page } }, root: 'page' })
  const range = { anchor: { path: '', layer: 0, offset: 1 }, focus: { path: '', layer: 0, offset: 5 } }
  try {
    assert.equal(w.selection(), null)
    assert.equal(w.selectionText(), '')
    w.list(120, 20, { now: 16 })
    assert.equal(w.select(range), true)
    assert.deepEqual(w.selection(), range)
    assert.equal(w.selectionText(), 'ello')
    assert.equal(w.select({}), false)
    assert.notEqual(w.error(), '')
    assert.deepEqual(w.selection(), range)
    assert.equal(w.select(null), true)
    assert.equal(w.selection(), null)
    assert.equal(w.findAll('tag').length, 1)
  } finally { w.destroy() }
  const m = core.widget({ components: { menu: { widget: menu } }, root: 'menu' })
  try {
    m.list(200, 100, { now: 16 })
    m.contextMenu(20, 10, 17)
    assert.equal(m.commands()[0].method, '$menu')
    m.drawsMenus(true)
    m.contextMenu(20, 10, 18)
    m.list(200, 100, { now: 19 })
    assert.deepEqual(m.commands(), [])
    m.key(0x28, {}, 20); m.key(0x0D, {}, 21)
    assert.equal(m.state().picked, 'drop')
  } finally { m.destroy() }
})

test('retained root bindings refresh nested data, deletion and hidden instances in wasm', () => {
  const literal = { size: [100, 80], children: [{ use: 'control', props: { parameter: 'payload' }, bindRoot: { data: 'payload' }, frame: { l: 0, t: 0, w: 80, h: 60 } }] }
  const dynamic = structuredClone(literal)
  dynamic.children[0].bindRoot.data = { keyExpr: 's.parameter' }
  const w = core.widget({ root: 'root', components: {
    root: { widget: { size: [240, 100], state: { show: true, unrelated: 0 }, children: [
      { use: 'literal', when: 's.show', frame: { l: 0, t: 0, w: 100, h: 80 } },
      { use: 'dynamic', when: 's.show', frame: { l: 120, t: 0, w: 100, h: 80 } }
    ] } },
    literal: { widget: literal }, dynamic: { widget: dynamic },
    control: { widget: { size: [80, 60], state: { data: 'fallback', tag: 'linked' } } }
  } }, { fill: true })
  let now = 0
  const frame = () => w.list(240, 100, { now: ++now * 16 })
  const check = expected => {
    frame()
    const instances = w.findAll('tag')
    assert.equal(instances.length, 2)
    for (const { view } of instances) assert.deepEqual(view.data, expected)
    assert.equal(w.error(), '')
  }
  try {
    const payload = { nested: Array(2048).fill(.25), label: 'first' }
    w.patch({ payload }); check(payload); check(payload)
    payload.nested[19] = .7
    w.patch({ payload }); check(payload)
    w.patch({ unrelated: 1 }); check(payload)
    w.patch({ payload: null }); check(null)
    // Reset retains caches. Replace the bound key without changing root key count.
    w.reset(); w.patch({ replacement: true }); check('fallback')
    w.patch({ payload: [1, 2, 3] }); check([1, 2, 3])
    w.patch({ show: false }); frame(); assert.deepEqual(w.findAll('tag'), [])
    w.patch({ payload: [9, 8] }); frame()
    w.patch({ unrelated: 2 }); frame()
    w.patch({ show: true }); check([9, 8])
  } finally { w.destroy() }
})

test('leading-decimal conditional branches render natively in wasm', () => {
  for (const expression of ['s.disabled>.5?.35:1', 's.disabled ? .35 : 1', 's.disabled?.35:.75']) {
    const w = core.widget({ root: 't', components: { t: { widget: { size: [40, 20], state: { disabled: 0 }, layers: [{ text: expression, size: 10 }] } } } })
    try {
      for (const disabled of [0, .5, 1]) {
        w.patch({ disabled })
        const expected = Function('s', `return (${expression})`)({ disabled })
        assert.equal(w.list(40, 20, { now: 16 }).ops.find(o => o.op === 'text').text, String(expected))
        assert.equal(w.error(), '')
        assert.equal(w.diagnostics().scriptViews, 0, 'the valid decimal conditional does not need the script bridge')
      }
    } finally { w.destroy() }
  }
})

test('a number that differs only in its upper half is another number: 0.3 after 0.6', () => {
  const w = core.widget({ components: { dial: { widget: dial } }, root: 'dial' })
  for (let t = 0; t < 4; ++t) w.frame(40, 40, { zoom: 1, now: t })   // (long enough for what stays to be kept)
  w.patch({ value: 0.3 })
  const { changes } = w.frame(40, 40, { zoom: 1, now: 5 })
  assert.ok(changes.includes('L12 '), `the shape's path follows: ${changes.slice(0, 200)}`)
  w.destroy()
})

test('a token reference to nothing - missing, or a cycle - is an absent member: drawn with its default, nothing thrown', () => {
  const layers = [{ shape: 'rect', radius: '{radius.field}', effects: [{ type: 'fill', color: '{color.none}' }, '{shadow.none}'] },
    { shape: 'rect', box: [0, 0, 10, 10], effects: [{ type: 'fill', colorExpr: "{a.b} || '#123456'" }] },
    { shape: 'rect', box: [0, 0, 10, 10], radius: '{loop.a}', effects: [{ type: 'fill', color: '{loop.b}' }] }]
  const cycle = { loop: { a: { $type: 'dimension', $value: '{loop.b}' }, b: { $type: 'color', $value: '{loop.a}' } } }
  for (const tokens of [undefined, cycle]) {
    const w = core.widget({ components: { t: { widget: { size: [40, 20], layers } } }, root: 't', ...(tokens ? { tokens } : {}) })
    let list; assert.doesNotThrow(() => { w.frame(40, 20, { zoom: 1, now: 0 }); list = w.list(40, 20, { zoom: 1, now: 16 }) })
    assert.equal(w.error(), '')
    const text = JSON.stringify(list)
    assert.doesNotMatch(text, /\{(radius|color|shadow|loop)\./, 'no reference left in what is drawn')
    assert.match(text, /#123456/, 'the expression read the missing token as nothing')
    w.destroy()
  }
})

test('a kept shape\'s colour from ui.ctrl, ui.alt, ui.button follows them', () => {
  const fill = { type: 'fill', colorExpr: "ui.button === 1 ? '#0000ff' : ui.alt ? '#00ff00' : ui.ctrl ? '#ff0000' : '#808080'" }
  const w = core.widget({ components: { t: { widget: { size: [10, 10], layers: [{ shape: 'rect', effects: [fill] }] } } }, root: 't' })
  let now = 0
  const colour = () => { for (let i = 0; i < 3; ++i) w.frame(10, 10, { zoom: 1, now: now += 16 }); return w.list(10, 10, { zoom: 1, now: now += 16 }).ops[0].effects[0].color }
  assert.equal(colour(), '#808080')
  w.modifiers(false, true); assert.equal(colour(), '#ff0000')
  w.modifiers(false, false, true); assert.equal(colour(), '#00ff00')
  w.modifiers(false, false); assert.equal(colour(), '#808080')
  w.button(1); assert.equal(colour(), '#0000ff')
  w.destroy()
})

test('a pointer moving over a part that does not read it: no frame asked, the script asked nothing', () => {
  const w = core.widget({ components: { t: { widget: { size: [40, 40], motions: { k: { follow: 'ui.hover ? 1 : 0', duration: 40 } }, layers: [{ shape: 'rect', opacityExpr: '(() => m.k)()', effects: [{ type: 'fill', color: '#ffffff' }] }] } } }, root: 't' })
  let now = 0; const frames = n => { for (let i = 0; i < n; ++i) w.frame(40, 40, { zoom: 1, now: now += 16 }) }
  frames(2); assert.equal(w.pointerMove(5, 5, now), true); frames(20)
  w.profile(true)
  for (let x = 6; x < 30; ++x) { assert.equal(w.pointerMove(x, 5, now), false); frames(1) }
  assert.deepEqual(w.profile(false).jsCalls, {})
  w.destroy()
})

const SCRIPT_BUDGET = 3500  // (WidgetScript.h's kScriptBudget: the same count as native)
test('a runaway script is stopped by the budget, at the count native stops it, its error named', () => {
  const w = pressable('click () { for (;;) {} }')
  w.frame(10, 10, { zoom: 1, now: 0 }); w.pointerMove(5, 5, 1); w.pointerDown(5, 5, 2); w.pointerUp(5, 5, 3)
  assert.equal(w.error(), 'script budget exceeded')
  assert.equal(w.diagnostics().interruptsPeak, SCRIPT_BUDGET + 1)
  w.frame(10, 10, { zoom: 1, now: 4 })   // (and the module still runs)
  w.destroy()
})

test('deep recursion in a script is an error, not a trap', () => {
  const w = pressable('click () { return (function f (n) { return f(n + 1) + 1 })(0) }')
  w.frame(10, 10, { zoom: 1, now: 0 }); w.pointerMove(5, 5, 1); w.pointerDown(5, 5, 2); w.pointerUp(5, 5, 3)
  w.frame(10, 10, { zoom: 1, now: 4 })   // (and the module still runs)
  w.destroy()
})

test('what stays the same is not sent again', () => {
  const w = core.widget({ components: { dial: { widget: dial } }, root: 'dial' })
  const sizes = []; for (let t = 0; t < 6; ++t) { w.frame(40, 40, { zoom: 1, now: t * 16 }); sizes.push(core.stats.boundaryBytes) }
  assert.ok(sizes[0] > 100, `the first frame is all of it: ${sizes}`)
  assert.equal(sizes[5], 1, `the settled frame says nothing changed: ${sizes}`)
  w.patch({ value: 0.25 }); const { changes } = w.frame(40, 40, { zoom: 1, now: 200 })
  assert.ok(!changes.includes('<path'), `a change in a number is that attribute, no markup: ${changes.slice(0, 200)}`)
  w.destroy()
})

test('a document the writer cannot read is an error said, not a trap', () => {
  const w = core.widget({ components: { t: { widget: { size: [10, 10], layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '#ffffff', opacity: 'no number' }] }] } } }, root: 't' })
  assert.equal(w.frame(10, 10, { zoom: 1, now: 0 }).changes, '')
  assert.notEqual(w.error(), '')
  w.destroy()
})

test('text through the port: non-ASCII survives both ways', () => {
  const w = core.widget({ components: { t: { widget: { size: [80, 20], state: { n: 'Grüße → 日本 😀' }, layers: [{ text: 's.n', size: 10 }] } } }, root: 't' })
  assert.ok(w.frame(80, 20, { zoom: 1, now: 0 }).changes.includes('>Grüße → 日本 😀<')); assert.equal(w.state().n, 'Grüße → 日本 😀')
  w.destroy()
})

test('a slot named "$key" is the view\'s member, as native names it', () => {
  const w = core.widget({ components: { t: { widget: { size: [40, 20], state: { page: 'fx' }, layers: [{ slot: '$page', box: [0, 0, 20, 20] }] } } }, root: 't' })
  const slots = () => w.list(40, 20, { zoom: 1, now: 0 }).ops.filter(o => o.op === 'host').map(o => o.name)
  assert.deepEqual(slots(), ['fx'])
  w.patch({ page: 'init' }); assert.deepEqual(slots(), ['init'])
  w.patch({ page: 3 }); assert.deepEqual(slots(), [])
  w.destroy()
})

// (faces arriving, a field's picture made: nothing the person is doing changes - as a change of themes)
test('laid out and written anew, an edit under way, its selection and the focus go on', () => {
  const field = { size: [100, 20], focusable: true, state: { note: 'abc' }, layers: [{ text: 's.note', box: [0, 0, 100, 20], input: { text: true, value: 's.note', commit: '({ note: v })' } }] }
  const w = core.widget({ components: { t: { widget: field } }, root: 't' })
  try {
    w.list(100, 20, { now: 16 })
    w.pointerDown(50, 10, 20); w.pointerUp(50, 10, 21)
    assert.equal(w.editing(), true)
    w.editCommand('selectAll', 30)
    w.list(100, 20, { now: 40 })
    w.fresh()
    assert.equal(w.editing(), true)
    w.character('y'.charCodeAt(0), 60)   // (before the next frame: over the selection, as before)
    w.list(100, 20, { now: 70 })
    assert.equal(w.editing(), true)
    w.fresh()
    w.list(100, 20, { now: 75 })
    w.character('z'.charCodeAt(0), 80)
    w.list(100, 20, { now: 90 })
    w.key(0x0D, {}, 100)
    assert.equal(w.state().note, 'yz')
  } finally { w.destroy() }
})

test('a host that draws no slots: each slot\'s fallback in its box, as native', () => {
  const w = core.widget({ components: { t: { widget: { size: [40, 20], layers: [{ slot: 'stage', box: [2, 3, 20, 10], fallback: { image: 'stage.svg' } }] } } }, root: 't' })
  const ops = () => w.list(40, 20, { zoom: 1, now: 0 }).ops
  assert.equal(ops()[0].kind, 'slot')
  w.slotFallbacks(true); w.fresh()
  assert.equal(ops()[0].op, 'image'); assert.equal(ops()[0].name, 'stage.svg'); assert.deepEqual(ops()[0].rect, [2, 3, 20, 10])
  w.destroy()
})

// (the spec's Expressions, Globals: no host function beyond token and the colour ones - a drawing that calls the core's
// measure draws nothing on a runtime without it, @ooidget/web's; the focus rect alone may, as the reference draws none)
test('the WinUI kit draws with the spec\'s globals alone in every state but focused', () => {
  const kit = JSON.parse(readFileSync(path.join(kitDir, 'winui.kit.json'), 'utf8'))
  for (const [name, def] of Object.entries(kit.components)) {
    const [w, h] = def.widget.size, states = { rest: [{}, {}], hover: [{}, { hover: true }], pressed: [{}, { hover: true, down: true }], disabled: [{ disabled: true }, {}] }
    for (const [state, [own, ui]] of Object.entries(states)) for (const layer of def.widget.layers.filter(l => l.svgExpr != null)) {
      const draw = new Function('s', 'ui', 'm', 'measure', `'use strict'; return (${layer.svgExpr})`)   // (measure: not there)
      let svg; assert.doesNotThrow(() => { svg = draw({ ...def.widget.state, ...own }, { w, h, ...ui }, {}, undefined) }, `${name} ${state}`)
      assert.equal(typeof svg, 'string', `${name} ${state}: markup`)
    }
  }
})

test('the chrome kit\'s menu draws without the core\'s capHeight, its labels on Inter\'s own caps; with it, on what it says', () => {
  const def = JSON.parse(readFileSync(path.join(kitDir, 'chrome.kit.json'), 'utf8')).components.kit_menu
  const layer = def.widget.layers.find(l => l.svgExpr != null), [w, h] = def.widget.size
  const s = { ...def.widget.state, items: [{ label: 'Cut', id: 1 }] }, ui = { w, h }
  const baseline = svg => +/<text x="[^"]+" y="([^"]+)"/.exec(svg)[1]
  const without = new Function('s', 'ui', 'm', 'capHeight', `'use strict'; return (${layer.svgExpr})`)(s, ui, {}, undefined)
  assert.equal(baseline(without), 16 + 7 + 11 + 12 * 1490 / 2048 / 2)
  const withIt = new Function('s', 'ui', 'm', 'capHeight', `'use strict'; return (${layer.svgExpr})`)(s, ui, {}, () => 10)
  assert.equal(baseline(withIt), 16 + 7 + 11 + 5)
})

test('a component\'s own module is found by its name: another\'s import reaches it, a bare fn finds its export', () => {
  const components = {
    'controls/zones': { module: 'export const half = v => v / 2' },
    t: { module: "import { half } from './controls/zones.js'\nexport const label = s => 'v' + half(s.v)", widget: { size: [40, 20], state: { v: 8 }, layers: [{ text: { fn: 'label' }, size: 10 }] } }
  }
  const w = core.widget({ components, root: 't' })
  const list = w.list(40, 20, { zoom: 1, now: 16 })
  assert.equal(w.error(), '')
  assert.equal(list.ops.find(o => o.op === 'text')?.text, 'v4')
  w.destroy()
})

test('a procedural field\'s picture is the page\'s: asked for at its box\'s size, drawn once it lands', async () => {
  const asked = []; let landed = null
  const fieldCore = await createCore({ moduleUrl: pathToFileURL(path.join(buildDir, process.env.VARIANT || 'os-lto', 'ooidget-core.js')).href, measure: false,
    field: (f, w, h, density, done) => { asked.push({ f, w, h, density }); if (landed) return landed; setTimeout(() => { landed = 'data:image/png;base64,AAAA'; done() }, 0); return '' } })
  const widget = { size: [40, 20], layers: [{ shape: 'rect', box: [4, 2, 30, 16], effects: [{ type: 'fill', field: { field: 'noise' } }] }] }
  const w = fieldCore.widget({ components: { f: { widget } }, root: 'f' })
  let redrawn = 0; const off = fieldCore.onLanded(() => { ++redrawn; w.fresh() })
  assert.ok(!w.frame(40, 20, { zoom: 1, now: 16 }).changes.includes('<image'), 'none while it is made')
  assert.deepEqual(asked[0], { f: { field: 'noise' }, w: 30, h: 16, density: 1 })
  await new Promise(r => setTimeout(r, 5))
  assert.equal(redrawn, 1)
  assert.ok(w.frame(40, 20, { zoom: 1, now: 32 }).changes.includes('data:image/png;base64,AAAA'), 'its picture in the shape once landed')
  off(); w.destroy()
})

test('a bundle\'s tokens as one W3C file - groups, aliases, no themes: resolved, as a flat map would be', () => {
  const tokens = { size: { 12: { $type: 'fontSizes', $value: 12 } }, font: { size: { body: { $type: 'fontSizes', $value: '{size.12}' } } } }
  const w = core.widget({ components: { t: { widget: { size: [40, 20], layers: [{ text: "'' + env.tokens['font.size.body']", size: '{font.size.body}' }] } } }, tokens, root: 't' })
  const text = w.list(40, 20, { zoom: 1, now: 16 }).ops.find(o => o.op === 'text')
  assert.equal(w.error(), '')
  assert.equal(text.text, '12'); assert.equal(text.size, 12)
  w.destroy()
})

test('a flat map of resolved tokens with a composite value - a shadow\'s members - stays a flat map, every token applied', () => {
  const tokens = { 'size.body': 12, 'shadow.raised': { type: 'dropShadow', x: 0, y: 1, blur: 4, spread: 0, color: '#000000', opacity: 0.3 } }
  const w = core.widget({ components: { t: { widget: { size: [40, 20], layers: [{ text: "'' + env.tokens['shadow.raised'].blur", size: '{size.body}' }] } } }, tokens, root: 't' })
  const text = w.list(40, 20, { zoom: 1, now: 16 }).ops.find(o => o.op === 'text')
  assert.equal(w.error(), '')
  assert.equal(text.text, '4'); assert.equal(text.size, 12)
  w.destroy()
})
