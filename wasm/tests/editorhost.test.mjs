// What the authoring tool's page asks of the wasm mount beyond what @ooidget/web has, so held on wasm alone: takes, tooltipBeside, ui.ctrl, ui.alt, ui.button.
//   node wasm/tests/editorhost.test.mjs [--variant os-lto]
import assert from 'node:assert/strict'
import { serve, sleep, startChrome } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const site = await serve(), chrome = await startChrome()
const box = { type: 'fill', color: '#808080' }
const place = (name, components, w, h, options = {}) => chrome.evaluate(`place(${JSON.stringify({ runtime: 'wasm', bundle: { components }, name, w, h, options })})`)
const hover = (x, y) => chrome.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, buttons: 0 })
const CTRL = 2, ALT = 1
const mouse = (type, x, y, button = 'left', modifiers = 0) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button, buttons: type !== 'mousePressed' ? 0 : button === 'middle' ? 4 : 1, clickCount: 1, modifiers })

try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)

  // takes: a control, not the root
  await place('shell', {
    shell: { widget: { size: [200, 60], layers: [], children: [{ use: 'control', frame: { l: 10, t: 10, w: 40, h: 40 } }] } },
    control: { widget: { size: [40, 40], interaction: '({ click () {} })', layers: [{ shape: 'rect', effects: [box] }] } }
  }, 200, 60)
  assert.equal(await chrome.evaluate('current().takes(20, 20)'), true, 'a control takes a press')
  assert.equal(await chrome.evaluate('current().takes(150, 20)'), false, 'the root does not')

  // tooltipBeside: past its right edge, centred on it; no number, under it
  const tipped = beside => ({ tip: { widget: { size: [40, 40], tooltip: "'Cut'", tooltipBeside: beside, state: { past: 30, none: 'x' }, layers: [{ shape: 'rect', effects: [box] }] } } })
  const tipBox = async () => { await sleep(700); for (let i = 0; i < 100 && !await chrome.evaluate(`!!document.querySelector('[role=tooltip]')`); i++) await sleep(50); return   /* (its delay runs on the page's clock: a loaded machine's is later than 700 ms) */ chrome.evaluate(`(() => { const b = document.querySelector('[role=tooltip]').getBoundingClientRect(); return [b.left, b.top, b.height] })()`) }
  await place('tip', tipped('s.past'), 40, 40); await hover(20, 20)
  const [left, top, height] = await tipBox()
  assert.equal(left, 40 + 30 + 6, 'past its right edge by the expression')
  assert.ok(Math.abs(top + height / 2 - 20) <= 1, `centred on it, top ${top}, height ${height}`)
  await hover(500, 500); await place('tip', tipped('s.none'), 40, 40); await hover(20, 20)
  const [, under] = await tipBox()
  assert.ok(under >= 40, `no number: under it, top ${under}`)
  await hover(500, 500)

  // ui.ctrl, ui.alt, ui.button: as a press reads them, and a drawing that reads them is not kept
  await place('m', { m: { widget: { size: [80, 80], state: { seen: '' }, interaction: "({ press (s, ui) { return { seen: [ui.ctrl, ui.alt, ui.button].join() } } })",
    layers: [{ text: "ui.ctrl ? 'held' : 'free'" }] } } }, 80, 80)
  const seen = () => chrome.evaluate('current().state.seen'), shown = () => chrome.evaluate("rafs(3).then(() => current().svg.textContent)")
  await mouse('mouseMoved', 40, 40, 'none'); assert.equal(await shown(), 'free', 'no Ctrl')
  await mouse('mouseMoved', 41, 40, 'none', CTRL); assert.equal(await shown(), 'held', 'Ctrl held, drawn anew')
  await mouse('mousePressed', 41, 40, 'left', CTRL | ALT); assert.equal(await seen(), 'true,true,0'); await mouse('mouseReleased', 41, 40, 'left', CTRL | ALT)
  await mouse('mousePressed', 41, 40, 'middle'); assert.equal(await seen(), 'false,false,1'); await mouse('mouseReleased', 41, 40, 'middle')
  // a host's own events, under a pointer id the browser does not know (the authoring tool's flat part): the press still lands
  const told = "new PointerEvent('pointerdown', { clientX: 41, clientY: 40, pointerId: 9999, button: 0, buttons: 1 })"
  await chrome.evaluate(`current().svg.dispatchEvent(${told})`); assert.equal(await seen(), 'false,false,0', 'a press by an unknown pointer')
  await chrome.evaluate("current().svg.dispatchEvent(new PointerEvent('pointerup', { clientX: 41, clientY: 40, pointerId: 9999, button: 0 }))")
  assert.equal(await chrome.evaluate("core.tokenMarkup('{c.a}', { 'c.a': '#102030' })"), '#102030', 'the tokens, on wasm')
  // $focus: the page's focus follows it; gone, it returns
  await chrome.evaluate(`(() => { const b = document.body.appendChild(document.createElement('button')); b.id = 'before'; b.focus(); return 1 })()`)
  await place('f', { f: { widget: { size: [60, 40], state: { open: false }, interaction: "({})", layers: [{ shape: 'rect', effects: [box] }], children: [{ use: 'pop', overlay: true, when: 's.open', x: 0, y: 0 }] } }, pop: { widget: { size: [20, 20], focusable: true, interaction: '({ shown () { return { $focus: true } } })', layers: [{ shape: 'rect', effects: [box] }] } } }, 60, 40)
  await chrome.evaluate("document.getElementById('before').focus(), 1")
  await chrome.evaluate("current().setState({ open: true }, { silent: true }), rafs(3)")
  assert.equal(await chrome.evaluate("document.activeElement === current().svg"), true, 'it took the focus of the page')
  await chrome.evaluate("current().setState({ open: false }, { silent: true }), rafs(3)")
  assert.equal(await chrome.evaluate("document.activeElement.id"), 'before', 'back where it was')
  console.log('editor host: takes, tooltipBeside, modifiers and button held')
  if (chrome.logs.length) assert.fail(`page errors: ${chrome.logs.join('\n').slice(0, 800)}`)
} finally { await chrome.close(); await site.close() }
