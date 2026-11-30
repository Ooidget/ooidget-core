// A mount destroyed while what it waits for is still to come - its faces loading, the page's menu open - calls nothing
// of the widget it freed.
//   node wasm/tests/mount-destroy.test.mjs [--variant os-lto]
import assert from 'node:assert/strict'
import { serve, startChrome } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const site = await serve(), chrome = await startChrome()

// (in the page) both mounts destroyed first, then what they waited for arrives: the widget's calls made after its destroy
async function destroyedFirst () {
  const late = []
  const watched = { ...core, widget: (...args) => {   // (each call after destroy recorded, and kept from the freed widget)
    const widget = core.widget(...args)
    let gone = false
    return Object.fromEntries(Object.entries(widget).map(([name, f]) => [name, (...given) => {
      if (gone) return late.push(name)
      if (name === 'destroy') gone = true
      return f(...given)
    }]))
  } }
  const stage = document.getElementById('stage')
  const fonts = mount(stage, watched, { components: { t: { widget: { size: [40, 20], layers: [] } } }, root: 't', fonts: [{ family: 'Slow', src: 'fonts/InterVariable.ttf' }] }, { assetBase: '/core-wasm-kit/', size: [40, 20] })
  fonts.destroy()
  await fonts.fontsReady
  let choose = null
  const item = { size: [40, 20], interaction: "({ context() { return { $cmd: '$menu', $args: { items: [{ id: 'a', label: 'A' }], x: 1, y: 1 } } } })", layers: [{ shape: 'rect' }] }
  const menu = mount(stage, watched, { components: { m: { widget: item } }, root: 'm' }, { size: [40, 20], onMenu: () => new Promise(resolve => { choose = resolve }) })
  menu.draw()
  const box = menu.svg.getBoundingClientRect()
  menu.svg.dispatchEvent(new MouseEvent('contextmenu', { clientX: box.left + 5, clientY: box.top + 5, bubbles: true, cancelable: true }))
  const asked = !!choose
  menu.destroy()
  choose?.('a')
  await new Promise(resolve => setTimeout(resolve, 100))
  return { asked, late }
}

try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)
  assert.deepEqual(await chrome.evaluate(`(${destroyedFirst})()`), { asked: true, late: [] })
  console.log('ok mount destroyed: its faces arriving and its menu answered later touch nothing')
} finally { await chrome.close(); await site.close() }
