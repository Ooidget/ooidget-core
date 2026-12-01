// Page-host behavior against the shipped web-package adapter: following its element, fonts,
// ARIA, clipboard, tooltips, the touch keyboard, slots, baked uses, cursor, tokens, reduced motion, describe and runTests.
//   node wasm/tests/host.test.mjs [--variant os-lto]
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { compare, coreDir, serve, sleep, startChrome, summary } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const site = await serve(), chrome = await startChrome()
const js = (f, ...args) => chrome.evaluate(`(${f})(${args.map(a => JSON.stringify(a)).join(', ')})`)
const hover = (x, y) => chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, buttons: 0 })
const mouse = (type, x, y) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button: 'left', buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1 })
const click = async (x, y) => { await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y) }
const press = async (key, code = key, modifiers = 0) => { const text = key.length === 1 && !(modifiers & 6) ? key : undefined, vk = { Enter: 13, Backspace: 8, Tab: 9 }[key] ?? key.toUpperCase().charCodeAt(0); await chrome.send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key, code, windowsVirtualKeyCode: vk, modifiers, ...(text ? { text } : {}) }); await chrome.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk, modifiers }) }
const settle = () => chrome.evaluate('new Promise(r => setTimeout(r, 300)).then(() => rafs(2))')
const show = (name, widget, runtime, { components = {}, bundle = {}, ...rest } = {}) => chrome.evaluate(`show(${JSON.stringify({ bundle: { components: { [name]: { widget }, ...components }, ...bundle }, name, w: widget.size[0], h: widget.size[1], runtime, ...rest })})`)
const both = async (label, run, other = 'web') => {   // Compare the direct core mount with the shipped web-package adapter.
  const out = {}
  for (const runtime of ['wasm', other]) out[runtime] = await run(runtime)
  assert.deepEqual(out.wasm, out[other], label)
  console.log(`ok ${label}: ${JSON.stringify(out.wasm).slice(0, 160)}`)
  return out.wasm
}
const box = { type: 'fill', color: '#808080' }

try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)

  // --- a declared face's glyphs placed by its outlines (the core's, as natively): at twice the zoom, each glyph twice as far - not by the
  // canvas's ink, whole pixels at the size asked
  const placed = await js(async () => {
    const def = { size: [120, 30], state: { t: '130.5%' }, layers: [{ runs: [{ text: 's.t' }], box: [0, 0, 120, 30], size: 17, font: 'Outline Test', kern: 'optical', align: 'left' }] }
    const out = []
    for (const scale of [1, 2]) {
      const el = document.getElementById('stage'); current()?.destroy?.(); el.innerHTML = ''
      const w = mount(el, core, { components: { t: { widget: def } }, fonts: [{ family: 'Outline Test', src: '/core-wasm-kit/fonts/InterVariable.ttf', weight: '100 900' }], root: 't' }, { scale })
      await w.fontsReady; w.draw()
      out.push([...el.querySelectorAll('text')].map(t => +t.getAttribute('x'))); w.destroy()
    }
    return out
  })
  assert.equal(placed[0].length, 6, 'six glyphs')
  for (let i = 1; i < 6; i++) assert.ok(Math.abs((placed[1][i] - placed[1][0]) - (placed[0][i] - placed[0][0])) < 2e-3, `glyph ${i} as far at zoom 2 as at 1, in design units: ${JSON.stringify(placed)}`)
  console.log('ok glyphs placed by the outlines: the same at any zoom')

  // --- a filmstrip's frame cut even when its elements are written again before its picture has loaded (a face arriving: fresh)
  const cutAfterFresh = await js(async () => {
    const c = document.createElement('canvas'); c.width = 4; c.height = 16; const g = c.getContext('2d'); ['#f00', '#0f0', '#00f', '#fff'].forEach((k, i) => { g.fillStyle = k; g.fillRect(0, i * 4, 4, 4) })
    const strip = c.toDataURL('image/png') + '#fresh'   // (a source of its own: no cut kept from before)
    const el = document.getElementById('stage'); current()?.destroy?.(); el.innerHTML = ''
    const w = mount(el, core, { components: { t: { widget: { size: [40, 40], state: { v: 1 }, layers: [{ image: strip, frames: 4, frameBy: 'v' }] } } }, root: 't' }, {})
    w.core.fresh(); w.draw()   // (written anew at once: the first elements gone before the picture loads)
    await new Promise(r => setTimeout(r, 400))
    const im = el.querySelector('image'); const out = { href: (im.getAttribute('href') || '').slice(0, 22), height: im.getAttribute('height') }; w.destroy(); return out
  })
  assert.ok(cutAfterFresh.href.startsWith('data:image/png') && !cutAfterFresh.href.includes('#') && cutAfterFresh.height === '1', `the frame cut: ${JSON.stringify(cutAfterFresh)}`)
  console.log('ok filmstrip: cut after its elements were written again')

  // --- its element followed: laid out at the new size, with a fitted root, the same boxes as @ooidget/web's when it has glided ------------
  const fitted = { size: [100, 50], layout: { dir: 'row' }, children: [{ use: 'cell', flex: 1 }, { use: 'cell', flex: 1 }] }
  const cell = { widget: { size: [10, 10], layers: [{ shape: 'rect', effects: [box] }] } }
  await both('fit: follows its element', async runtime => {
    await show('fitted', fitted, runtime, { components: { cell }, fit: true })
    await js(() => { const s = document.getElementById('stage'); s.style.width = '240px'; s.style.height = '90px' })
    await chrome.evaluate('new Promise(r => setTimeout(r, 500)).then(() => rafs(2))')
    return js(() => { const b = document.querySelector('#stage svg').getBoundingClientRect(); return [b.width, b.height] })
  })
  const before = await chrome.shot(240, 90)   // (@ooidget/web's, the last drawn)
  await show('fitted', fitted, 'wasm', { components: { cell }, fit: true })
  await js(() => { const s = document.getElementById('stage'); s.style.width = '240px'; s.style.height = '90px' })
  await chrome.evaluate('new Promise(r => setTimeout(r, 500)).then(() => rafs(2))')
  const c = compare(await chrome.shot(240, 90), before); console.log(`fit pixels: ${summary(c)}`); assert.ok(c.passes)

  // --- its svg styled as @ooidget/web's: not selectable (a press would select it), fitted to its container's width ----------
  const fractional = { size: [70.64, 24], layers: [{ shape: 'rect', radius: 5, effects: [{ type: 'fill', linear: { angle: 180, stops: [[0, '#fff4d6'], [1, '#c9781e']] } }] }] }
  await both('svg style: the span of the page its svg takes', async runtime => {
    await show('fractional', fractional, runtime)
    return js(() => { const s = document.querySelector('#stage svg'), c = getComputedStyle(s); return [c.userSelect, c.maxWidth, s.style.height] })
  })
  const rendered = {}
  for (const runtime of ['wasm', 'web']) {   // (a fractional width laid out as the browser lays out the web runtime's: the same pixels)
    await show('fractional', fractional, runtime); await settle(); rendered[runtime] = await chrome.shot(71, 24)
  }
  const frac = compare(rendered.wasm, rendered.web); console.log(`fractional width pixels: ${summary(frac)}`); assert.ok(frac.identical)

  // --- fonts: every declared face usable before text is seen, its text laid out in it ---------------------------------------
  const fontBundle = { fonts: [{ family: 'SpecFace', src: 'fonts/InterVariable.ttf', weight: '100 900' }] }
  const texty = { size: [200, 40], layers: [{ text: "'Fonts'", font: 'SpecFace', size: 24, color: '#ffffff', box: [0, 0, 200, 40], align: 'left' }] }
  await both('fonts: the declared face loaded', async runtime => {
    await show('texty', texty, runtime, { bundle: fontBundle, assetBase: '/core-wasm-kit/' })
    await chrome.evaluate('new Promise(r => setTimeout(r, 400))')
    return js(() => [document.fonts.check("24px 'SpecFace'"), document.querySelector('#stage svg').style.visibility])
  })
  const hidden = await js(async () => {   // (not shown while it loads)
    document.getElementById('stage').innerHTML = ''
    const m = mount(document.getElementById('stage'), core, { components: { t: { widget: { size: [40, 20], layers: [] } } }, root: 't', fonts: [{ family: 'Later', src: 'fonts/InterVariable.ttf' }] }, { assetBase: '/core-wasm-kit/', size: [40, 20] })
    const during = m.svg.style.visibility; await m.fontsReady; const after = m.svg.style.visibility; m.destroy(); return [during, after]
  })
  assert.deepEqual(hidden, ['hidden', ''], 'hidden while its faces load, shown after')

  // --- ARIA, from the core's accessibility tree ---------------------------------------------------------------------------
  const slider = { size: [80, 20], role: 'slider', focusable: true, label: "'Gain'", state: { value: 0.5, min: 0, max: 1 }, aria: { valuenow: 's.value', valuemin: 's.min', valuemax: 's.max' }, layers: [{ shape: 'rect', effects: [box] }] }
  const panel = { size: [100, 40], role: 'group', label: "'Mixer'", children: [{ use: 'slider', x: 0, y: 0 }, { use: 'switch', x: 0, y: 20 }] }
  const toggle = { size: [80, 20], role: 'switch', focusable: true, label: "'Mute'", state: { on: true }, aria: { checked: 's.on' }, layers: [{ shape: 'rect', effects: [box] }] }
  const read = () => {
    const svg = document.querySelector('#stage svg')
    const of = e => ({ role: e.getAttribute('role'), label: e.getAttribute('aria-label'), now: e.getAttribute('aria-valuenow'), min: e.getAttribute('aria-valuemin'), max: e.getAttribute('aria-valuemax'), checked: e.getAttribute('aria-checked') })
    const owned = svg.getAttribute('aria-owns'), holder = owned && document.getElementById(owned)
    return { root: of(svg), parts: holder ? [...holder.querySelectorAll('[role]')].map(of) : [] }
  }
  await both('ARIA: roles, names, values', async runtime => { await show('panel', panel, runtime, { components: { slider: { widget: slider }, switch: { widget: toggle } } }); await settle(); return js(read) })
  const supplemented = { ...slider, state: { value: 0.5, min: 0, max: 1, disabled: true }, aria: { disabled: 'String(s.disabled)' } }
  const supplementedRead = () => { const e=document.querySelector('#stage svg');return ['aria-disabled','aria-valuenow','aria-valuemin','aria-valuemax'].map(k=>e.getAttribute(k)) }
  const supplementedResult = await both('ARIA: explicit state preserves automatic range properties',async runtime=>{
    await show('slider',supplemented,runtime);await settle();const initial=await js(supplementedRead)
    await js(()=>current().setState({value:0.75,disabled:false}));await settle();return {initial,updated:await js(supplementedRead)}
  })
  assert.deepEqual(supplementedResult,{initial:['true','0.5','0','1'],updated:['false','0.75','0','1']})
  await both('ARIA: the active descendant follows focus', async runtime => {
    await show('panel', panel, runtime, { components: { slider: { widget: slider }, switch: { widget: toggle } } }); await settle()
    await js(() => document.activeElement?.blur()); await press('Tab'); await settle()   // (the page's Tab, into it: its first)
    return js(() => { const svg = document.querySelector('#stage svg'), a = svg.getAttribute('aria-activedescendant'); return a && document.getElementById(a)?.getAttribute('aria-label') })
  })

  // (a list that holds the focus itself: its selected option is the one a screen reader is at, as the selection moves)
  const option = { size: [80, 20], role: 'option', state: { index: 0, selected: 0, name: '' }, label: 's.name', aria: { selected: 's.index === s.selected' }, layers: [] }
  const list = { size: [80, 60], role: 'listbox', focusable: true, virtual: true, label: "'Books'", state: { selected: 1, rows: [{ name: 'a' }, { name: 'b' }, { name: 'c' }] }, layout: { dir: 'column' }, children: [{ use: 'option', each: 'rows', basis: 20, bind: { selected: 'selected' }, bindItem: { name: 'name' } }] }
  const selected = await both('ARIA: a focused list is at its selected option', async runtime => {
    await show('list', list, runtime, { components: { option: { widget: option } } }); await settle()
    await js(() => document.activeElement?.blur()); await press('Tab'); await settle()
    const at = () => { const svg = document.querySelector('#stage svg'), e = document.getElementById(svg.getAttribute('aria-activedescendant')); return e && [e.getAttribute('aria-label'), e.getAttribute('aria-selected')] }
    const first = await js(at)
    await js(() => current().setState({ selected: 2 })); await settle()
    return [first, await js(at)]
  })
  assert.deepEqual(selected, [['b', 'true'], ['c', 'true']])

  // --- the clipboard, through the page's -----------------------------------------------------------------------------------
  const field = { size: [160, 28], focusable: true, state: { t: 'hello' }, layers: [{ runs: [{ text: 's.t' }], input: { text: true, value: 's.t', commit: '({ t: v })' }, size: 14, color: '#ffffff', align: 'left', box: [0, 0, 160, 28] }] }
  const stubClipboard = () => { window.clip = 'PASTED'; Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: async t => { window.clip = t }, readText: async () => window.clip } }) }
  await js(stubClipboard)
  await both('clipboard: copy all, paste', async runtime => {
    await js(() => { window.clip = 'PASTED' })
    await show('field', field, runtime); await click(80, 14); await settle()
    await press('a', 'KeyA', 2); await press('c', 'KeyC', 2); await settle()
    const copied = await js(() => window.clip)
    await press('v', 'KeyV', 2); await settle(); await press('v', 'KeyV', 2); await settle(); await press('Enter'); await settle()
    return [copied, await js(() => { const c = current(); return (c.core ? c.core.state() : c.state).t })]
  })

  // --- tooltips ------------------------------------------------------------------------------------------------------------
  const tipped = { size: [120, 40], tooltip: "'Cut ' + s.n", state: { n: 3 }, layers: [{ shape: 'rect', effects: [box] }] }
  await both('tooltip: after its moment, under its part', async runtime => {
    await show('tipped', tipped, runtime); await hover(1000, 1000); await hover(60, 20); await hover(61, 20)
    await chrome.evaluate('new Promise(r => setTimeout(r, 1200))')
    const seen = await js(() => { const t = document.querySelector('[role=tooltip]'); if (!t) return null; const b = t.getBoundingClientRect(); return { text: t.textContent, top: b.top, left: b.left, display: t.style.display, described: !!document.querySelector('#stage svg').getAttribute('aria-describedby') } })
    await hover(1000, 1000); await settle()
    return { seen, after: await js(() => { const t = document.querySelector('[role=tooltip]'); return t ? t.style.display : 'none' }) }
  })

  const barBundle = { components: { bar: { widget: { size: [120, 40], tooltip: "'Value ' + s.v", tooltipLive: true, state: { v: 3 }, interaction: '({ drag (s, dx) { return { v: s.v + dx } } })', layers: [{ shape: 'rect', effects: [box] }] } } } }
  const tipSeen = () => { const t = document.querySelector('[role=tooltip]'); if (!t) return null; const b = t.getBoundingClientRect(); return { text: t.textContent, top: b.top, left: b.left, display: t.style.display, opacity: t.style.opacity } }
  await both('tooltipLive: at once, kept and following while pressed, its x the pointer', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: barBundle, name: 'bar', w: 120, h: 40 })})`); await js(() => { document.getElementById('stage').style.top = '50px'; document.getElementById('stage').style.left = '100px' })
    await settle(); await hover(1000, 1000); await hover(160, 70); await settle(); const rest = await js(tipSeen)
    await mouse('mousePressed', 160, 70); await chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 180, y: 70, button: 'left', buttons: 1 }); await settle(); const dragged = await js(tipSeen)
    await mouse('mouseReleased', 180, 70); await js(() => { document.getElementById('stage').style.top = ''; document.getElementById('stage').style.left = '' })
    return { rest, dragged }
  })
  const regionBundle = { components: { reg: { widget: { size: [200, 40], tooltip: "ui.region === 'b' ? 'B' : 'whole'", regions: { b: [100, 5, 40, 20] }, interaction: '({})', layers: [{ shape: 'rect', effects: [box] }] } } } }
  await both('tooltip: under its region', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: regionBundle, name: 'reg', w: 200, h: 40 })})`); await settle()
    await hover(1000, 1000); await hover(110, 10); await hover(111, 10); await chrome.evaluate('new Promise(r => setTimeout(r, 1000))')
    const seen = await js(tipSeen); await hover(1000, 1000); return seen
  })
  const themedTokens = { $themes: [{ name: 't', selectedTokenSets: { x: 'enabled' } }], $metadata: { activeThemes: ['t'], tokenSetOrder: ['x'] }, x: { tooltip: { fill: { $value: '#102030', $type: 'color' }, text: { $value: '#e0e0e0', $type: 'color' }, radius: { $value: 3, $type: 'number' }, padX: { $value: 7, $type: 'number' }, padY: { $value: 2, $type: 'number' }, fontSize: { $value: 13, $type: 'number' }, borderWidth: { $value: 0, $type: 'number' }, shadowBlur: { $value: 0, $type: 'number' } } } }
  await both('tooltip: a theme\'s own look', async runtime => {
    const bundle = { components: { tipped: { widget: tipped } }, ...(runtime === 'wasm' ? { tokenFile: themedTokens } : { tokens: themedTokens }) }
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle, name: 'tipped', w: 120, h: 40 })})`); await settle()
    await hover(1000, 1000); await hover(60, 20); await hover(61, 20); await chrome.evaluate('new Promise(r => setTimeout(r, 1000))')
    const seen = await js(() => { const s = document.querySelector('[role=tooltip]').style; return [s.background, s.color, s.borderRadius, s.padding, s.boxShadow, document.querySelector('[role=tooltip] div').style.display] }); await hover(1000, 1000); return seen
  })

  // --- the touch keyboard: a hidden input takes what is typed, and it reaches the state ---------------------------------------
  await both('touch keyboard: typed into its hidden input, into the state', async runtime => {
    await show('field', field, runtime)
    await chrome.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: 150, y: 14 }] }); await chrome.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }); await settle()
    const inFocus = await js(() => document.activeElement?.tagName), inputmode = await js(() => document.activeElement?.getAttribute('inputmode'))
    await chrome.send('Input.insertText', { text: 'x' }); await settle()
    await chrome.evaluate('new Promise(r => setTimeout(r, 900))')
    await chrome.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 }); await chrome.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 }); await settle()
    const text = await js(() => { const c = current(); return (c.core ? c.core.state() : c.state).t })
    assert.ok(text.includes('x'), `typed text in state: ${text}`)
    return { inFocus, inputmode, text }
  })

  // --- the handle: state, setState, set, call, forceState, stats, profile ---------------------------------------------------------
  const counter = { size: [40, 20], state: { n: 1, tag: 'a' }, layers: [{ shape: 'rect', effects: [{ type: 'fill', color: "s.n > 1 ? '#ffffff' : '#000000'" }] }, { shape: 'rect', when: 'ui.hover', effects: [{ type: 'fill', color: '#ff0000' }] }] }
  const counted = { components: { counter: { widget: counter, interface: { props: { n: { type: 'number', minimum: 0 } }, methods: { mul: { source: '(s, a) => ({ n: s.n * a })', params: { type: 'number' } }, bare: {} } } } } }
  counted.components.counter.widget.interaction = '({ bare (s) { return { n: 100 } } })'
  await both('handle: state, setState silent or told, set refusing, call', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: counted, name: 'counter', w: 40, h: 20, options: { state: { n: 2, extra: 'kept' } } })})`); await settle()
    return js(async () => {
      const c = current(), out = [c.state.n, c.state.tag, c.state.extra]
      c.setState({ n: 3 }, { silent: true }); out.push(c.state.n, told.length)
      c.setState({ n: 4 }); await rafs(2); out.push(c.state.n, told.length)
      c.setState({ n: 4 }); out.push(told.length)
      out.push(c.set({ n: -1 })?.length, c.state.n, c.set({ n: 5 }), c.state.n)
      c.call('mul', 2); await rafs(2); out.push(c.state.n)
      c.call('bare'); await rafs(2); out.push(c.state.n)
      let refused = ''; try { c.call('mul', 'x') } catch (e) { refused = e.message }
      let none = ''; try { c.call('nope') } catch (e) { none = e.message }
      out.push(refused, none)
      const st = c.stats(), again = c.stats(); out.push(st.renders > 0, typeof st.ms, typeof st.max, again.renders)
      out.push(c.profile(true) === undefined, typeof c.profile(false))
      return out
    }).then(o => { o[o.length - 2] = 'profile asked'; return o })
  })
  const forced = {}
  for (const runtime of ['wasm', 'web']) {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: counted, name: 'counter', w: 40, h: 20 })})`); await settle()
    await js(() => current().forceState({ '*': { hover: true } })); await settle(); forced[runtime] = await chrome.shot(40, 20)
    assert.equal(forced[runtime].px[0], 255, 'forced hover drawn'); assert.equal(forced[runtime].px[1], 0)
  }
  assert.ok(compare(forced.wasm, forced.web).passes, 'forceState')

  // --- menus: the host's, a component's, a field's -------------------------------------------------------------------------------
  const opener = { size: [120, 60], state: { picked: '' }, focusable: true, interaction: "({ context () { return { $menu: [{ id: 'cut', label: 'Cut', shortcut: 'Ctrl+X' }, { separator: true }, { id: 'off', label: 'Off', disabled: true }, { id: 'all', label: 'All' }] } }, menu (s, id) { return { picked: id } } })", layers: [{ shape: 'rect', effects: [box] }] }
  const rightClick = async (x, y) => { await chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y }); await chrome.send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'right', buttons: 2, clickCount: 1 }); await chrome.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'right', buttons: 0, clickCount: 1 }) }
  await both('onMenu: items and place asked of the host, its answer to menu(s, id)', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { opener: { widget: opener } } }, name: 'opener', w: 120, h: 60, menuAnswer: 'all' })})`); await settle()
    await rightClick(30, 20); await settle()
    return js(() => [told.filter(t => t[0] === 'menu'), current().state.picked])
  })
  await both('a right click the widget did not use is left to the browser', async runtime => {
    const asked = () => js(() => { const r = document.querySelector('#stage svg').getBoundingClientRect(), e = new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: r.left + 10, clientY: r.top + 10 }); document.querySelector('#stage svg').dispatchEvent(e); return e.defaultPrevented })
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { opener: { widget: opener } } }, name: 'opener', w: 120, h: 60, menuAnswer: 'all' })})`); await settle()
    const used = await asked()
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { plain: { widget: { size: [120, 60], layers: [{ shape: 'rect', effects: [box] }] } } } }, name: 'plain', w: 120, h: 60 })})`); await settle()
    return { used, unused: await asked() }
  })
  const menuWidget = { size: [160, 100], menu: { row: 20, separator: 7, pad: 4 }, state: { items: [], hover: -1 }, layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '#303030' }] }] }
  await both('a menu component: over the widget, its ARIA; a pick; Escape', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { opener: { widget: opener }, menu: { widget: menuWidget } } }, name: 'opener', w: 120, h: 60 })})`); await settle()
    await js(() => { document.getElementById('stage').style.width = '400px'; document.getElementById('stage').style.height = '200px' })
    const items = () => [...document.querySelectorAll('[role=menu] > *')].map(e => [e.getAttribute('role'), e.getAttribute('aria-label'), e.getAttribute('aria-disabled'), e.getAttribute('aria-keyshortcuts')])
    const hasMenu = () => !!document.querySelector('[role=menu]')
    await rightClick(10, 10); await settle(); const shown = await js(items)
    await chrome.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }); await chrome.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }); await settle(); const closed = await js(hasMenu)
    await rightClick(10, 10); await settle(); await hover(30, 55); await settle(); await click(30, 55); await settle()
    return { shown, closed, picked: await js(() => current().state.picked), gone: await js(hasMenu) }
  })
  await both('a field\'s menu: input.menu to the host; editCommand with a given clipboard; menuClosed', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { field: { widget: field } } }, name: 'field', w: 160, h: 28 })})`); await settle()
    await rightClick(80, 14); await settle()
    const menu = await js(() => { const c = told.find(t => t[1] === 'input.menu'); return c && { method: c[1], cut: c[2].cut, copy: c[2].copy, paste: c[2].paste, selectAll: c[2].selectAll, undo: c[2].undo, from: c[3] } })
    const out = await js(async () => {
      const c = current(), got = [c.editing, c.editCommand('selectAll'), c.editCommand('paste', 'ZZ'), c.editing]; await rafs(2)
      c.menuClosed(); return got
    })
    await press('Enter'); await settle()
    return { menu, out, t: await js(() => current().state.t) }
  })

  // --- ARIA: a list's parts and the current one, a textbox's text -----------------------------------------------------------------
  const tabsWidget = { size: [120, 30], role: 'tablist', focusable: true, state: { tabs: ['One', 'Two'], at: 1 }, ariaItems: "s.tabs.map((t, i) => ({ role: 'tab', label: t, selected: i === s.at }))", ariaActive: 's.at', layers: [{ shape: 'rect', effects: [box] }] }
  const ariaParts = { size: [200, 60], children: [{ use: 'tabs', x: 0, y: 0 }, { use: 'text', x: 0, y: 30 }] }
  const textWidget = { ...field, role: 'textbox', label: "'Name'" }
  await both('ARIA: ariaItems, ariaActive, a textbox\'s text as shown and as edited', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { p: { widget: ariaParts }, tabs: { widget: tabsWidget }, text: { widget: textWidget } } }, name: 'p', w: 200, h: 60 })})`); await settle()
    const read = () => { const list = document.querySelector('[role=tablist]'); return { tabs: [...list.children].map(e => [e.getAttribute('role'), e.getAttribute('aria-label'), e.getAttribute('aria-selected')]), text: document.querySelector('[role=textbox]').textContent } }
    const rest = await js(read)
    await js(() => document.activeElement?.blur()); await press('Tab'); await settle()
    const active = await js(() => { const a = document.querySelector('#stage svg').getAttribute('aria-activedescendant'); return a && document.getElementById(a)?.getAttribute('aria-label') })
    await click(80, 44); await settle(); await press('Q', 'KeyQ'); await settle()
    const edited = await js(() => document.querySelector('[role=textbox]').textContent.includes('Q'))
    await press('Enter'); await settle()
    return { rest, active, edited }
  })

  // --- env in expressions (expressions.md) ------------------------------------------------------------------------------------------
  const envWidget = { size: [40, 20], layers: [{ shape: 'rect', when: 'env.reducedMotion', effects: [{ type: 'fill', color: '#00ff00' }] }, { shape: 'rect', when: '!env.reducedMotion', effects: [{ type: 'fill', color: '#ff0000' }] }] }
  const envPixel = async runtime => { await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { e: { widget: envWidget } } }, name: 'e', w: 40, h: 20 })})`); await settle(); return [...(await chrome.shot(40, 20)).px.subarray(0, 3)] }
  assert.deepEqual(await envPixel('wasm'), [255, 0, 0], 'env: no preference')
  await chrome.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] })
  assert.deepEqual(await envPixel('wasm'), [0, 255, 0], 'env.reducedMotion')
  await settle(); await chrome.send('Emulation.setEmulatedMedia', { features: [] }); await settle()
  assert.deepEqual([...(await chrome.shot(40, 20)).px.subarray(0, 3)], [255, 0, 0], 'env.reducedMotion followed as it changes')
  console.log('ok env: as it changes')

  // --- the resize glide: as @ooidget/web's, 220 ms, ease-out cubic -----------------------------------------------------------------
  const secondAt = await both('resize glide: moving on the way, at its place after', async runtime => {
    await chrome.evaluate(`place(${JSON.stringify({ runtime, bundle: { components: { fitted: { widget: fitted }, cell } }, name: 'fitted', w: 100, h: 50, options: { fit: true } })})`)
    await chrome.evaluate('new Promise(r => setTimeout(r, 500))')
    return js(async () => {
      const paths = () => [...document.querySelectorAll('#stage svg path, #stage svg rect')].map(e => e.getBoundingClientRect().left).sort((a, b) => a - b).at(-1)
      const s = document.getElementById('stage'), before = paths(); s.style.width = '200px'; const seen = []
      const t0 = performance.now(); while (performance.now() - t0 < 300) { await rafs(1); seen.push(paths()) }
      const end = seen.at(-1); return { before, between: seen.some(v => v > before + 1 && v < end - 1), end }
    })
  })
  assert.ok(secondAt.between)

  // --- slots() and primitives through hooks -------------------------------------------------------------------------------
  const slotted = { size: [80, 40], layers: [{ slot: 'stage', box: [10, 5, 30, 20] }] }
  await both('slots(): each by name, in design units', async runtime => { await show('slotted', slotted, runtime); return js(() => current().slots()) })

  // --- baked uses ---------------------------------------------------------------------------------------------------------
  const flat = { w: 10, h: 10, svg: '<svg viewBox="0 0 10 10"><defs><linearGradient id="g"><stop offset="0" stop-color="#ff0000"/><stop offset="1" stop-color="#0000ff"/></linearGradient></defs><rect width="10" height="10" fill="url(#g)"/></svg>' }
  const rgba = Buffer.alloc(4 * 4 * 4); for (let i = 0; i < 16; ++i) rgba.writeUInt32LE(0xff00ff00, i * 4)
  const raster = { w: 4, h: 4, rgba: rgba.toString('base64') }
  const uses = { size: [100, 50], layers: [{ use: 'baked', box: [0, 0, 50, 50] }, { use: 'rendered', box: [50, 0, 50, 50] }] }
  const shots = {}
  for (const runtime of ['wasm', 'web']) { await show('uses', uses, runtime, { components: { baked: { flat }, rendered: { raster } } }); await settle(); shots[runtime] = await chrome.shot(100, 50) }
  const baked = compare(shots.wasm, shots.web); console.log(`baked uses: ${summary(baked)}`); assert.ok(baked.passes, 'flat and raster uses')
  assert.ok(shots.wasm.px[(25 * 100 + 75) * 4 + 1] > 200, 'the raster use drawn')

  // --- cursor -----------------------------------------------------------------------------------------------------------
  const cursors = { size: [100, 40], cursor: "s.busy ? 'wait' : 'grab'", state: { busy: false }, children: [{ use: 'kid', x: 50, y: 0 }], layers: [{ shape: 'rect', effects: [box] }] }
  const kid = { widget: { size: [50, 40], cursor: "ui.down ? 'grabbing' : 'pointer'", layers: [{ shape: 'rect', effects: [box] }], interaction: '({ press() {} })' } }
  await both('cursor: of the part under it, the nearest above with one, the pressed', async runtime => {
    await show('cursors', cursors, runtime, { components: { kid } })
    const at = () => js(() => document.querySelector('#stage svg').style.cursor), seen = []
    await hover(20, 20); await settle(); seen.push(await at())
    await hover(70, 20); await settle(); seen.push(await at())
    await mouse('mousePressed', 70, 20); await settle(); seen.push(await at()); await mouse('mouseReleased', 70, 20); await settle()
    await hover(1000, 1000); await settle(); seen.push(await at())
    return seen
  })

  // --- tokens and themes at run time --------------------------------------------------------------------------------------
  const toned = { size: [20, 20], layers: [{ shape: 'rect', effects: [{ type: 'fill', color: '{ink}' }] }] }
  const inks = { $themes: [{ name: 'dark', selectedTokenSets: { d: 'enabled' } }, { name: 'light', selectedTokenSets: { l: 'enabled' } }], $metadata: { activeThemes: ['dark'], tokenSetOrder: ['d', 'l'] }, d: { ink: { $value: '#102030', $type: 'color' } }, l: { ink: { $value: '#e0d0c0', $type: 'color' } } }
  const pixel = async () => { await settle(); const s = await chrome.shot(20, 20); return [...s.px.subarray((10 * 20 + 10) * 4, (10 * 20 + 10) * 4 + 3)] }
  const tones = await both('setThemes, setTokens: redrawn in the new values', async runtime => {
    await chrome.evaluate(`show(${JSON.stringify({ bundle: { components: { toned: { widget: toned } }, tokens: runtime === 'wasm' ? undefined : inks, ...(runtime === 'wasm' ? { tokenFile: inks } : {}) }, name: 'toned', w: 20, h: 20, runtime })})`)
    const seen = [await pixel()]
    await js(() => current().setThemes(['light'])); seen.push(await pixel())
    await js(() => current().setTokens({ ink: { $value: '#00ff00', $type: 'color' } })); seen.push(await pixel())
    return seen
  })
  assert.deepEqual(tones, [[0x10, 0x20, 0x30], [0xe0, 0xd0, 0xc0], [0, 255, 0]])

  // --- reduced motion: each motion at its target at once (motion.md) ---------------------------------------------------------
  const moving = { size: [40, 20], state: { on: false }, motions: { m: { follow: 's.on ? 1 : 0', duration: 60000, easing: 'linear' } }, layers: [{ shape: 'rect', boxExpr: '[0, 0, 40 * m.m, 20]', effects: [{ type: 'fill', color: '#ffffff' }] }] }
  await chrome.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] })
  const moved = await js(async widget => {
    const stage = document.getElementById('stage'); current()?.destroy?.(); stage.innerHTML = ''
    const m = mount(stage, core, { components: { moving: { widget } }, root: 'moving' }, { size: [40, 20] })
    m.core.patch({ on: true }); m.draw(); const w = m.core.boxes(), animating = m.core.animating(), width = stage.querySelector('path')?.getAttribute('d'); m.destroy(); return { animating, width }
  }, moving)
  await chrome.send('Emulation.setEmulatedMedia', { features: [] })
  assert.equal(moved.animating, false, 'no motion left running'); assert.ok(moved.width.includes('L40 '), `at its target: ${moved.width}`)

  // --- describe, runTests, schema checks, against @ooidget/web's --------------------------------------------------------------
  const tested = { about: 'a counter', interface: { props: { n: { type: 'number', minimum: 0 } }, events: { hit: {} }, methods: { bump: { source: '(s, a) => ({ n: s.n + a })', params: { type: 'number' } } } },
    widget: { size: [20, 20], state: { n: 1 }, focusable: true, interaction: "({ click (s) { return { n: s.n + 1, $cmd: 'hit' } }, wheel (s, d) { return { n: s.n + d } }, key (s, k) { if (k.key === 'x') return { n: 0 } } })", layers: [{ shape: 'rect', effects: [box] }] },
    tests: [
      { name: 'click', steps: [{ click: [5, 5], expect: { n: 2 }, commands: [{ method: 'hit' }] }] },
      { name: 'set and wheel', state: { n: 4 }, steps: [{ set: { n: 7 }, expect: { n: 7 } }, { wheel: [5, 5, 2], expect: { n: 9 } }] },
      { name: 'key', steps: [{ key: { key: 'Tab', code: 'Tab' } }, { key: { key: 'x', code: 'KeyX' }, expect: { n: 0 } }] },
      { name: 'bad on purpose', steps: [{ click: [5, 5], expect: { n: 99 } }] },
      { name: 'bad set', steps: [{ set: { n: -1 } }] },
      { name: 'called', steps: [{ call: ['bump', 5], expect: { n: 6 } }] },
      { name: 'called wrong', steps: [{ call: ['bump', 'x'] }] }
    ] }
  const interfaceResults = await js(async c => {
    const { describe, runTests, schemaErrors } = await import('/core-wasm/interface.mjs')
    const bundle = { components: { c } }, name = 'c', ours = { d: describe(bundle, name), t: runTests(core, bundle, name), s: schemaErrors({ type: 'array', items: { type: 'integer' }, minItems: 2 }, [1.5]) }
    const theirs = { d: web.describe(bundle, name), t: web.runTests(bundle, name), s: web.schemaErrors({ type: 'array', items: { type: 'integer' }, minItems: 2 }, [1.5]) }
    return { ours, theirs }
  }, tested)
  assert.deepEqual(interfaceResults.ours.d, interfaceResults.theirs.d, 'describe')
  assert.deepEqual(interfaceResults.ours.s, interfaceResults.theirs.s, 'schema errors')
  assert.equal(interfaceResults.ours.t.passed, interfaceResults.theirs.t.passed, 'tests passed'); assert.deepEqual(interfaceResults.ours.t.failed.map(f => f.name), interfaceResults.theirs.t.failed.map(f => f.name), 'tests failed')
  console.log('ok interface:', JSON.stringify(interfaceResults.ours.t).slice(0, 200))
  if (chrome.logs.length) console.log(`page errors:\n${[...new Set(chrome.logs)].slice(0, 8).join('\n').slice(0, 1500)}`)
  await sleep(0)
} finally { await chrome.close(); await site.close() }
console.log('host: all held')
