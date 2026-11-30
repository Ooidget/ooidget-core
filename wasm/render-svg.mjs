// The core's changes applied to the page's SVG (SvgWrite.h says what they are). Thin: what is drawn, how, and what changed from
// the last frame is all the core's; the markup is written there, one implementation with native's. A host's own slots, primitives
// and uses are drawn here, into the places the core leaves for them.
//   const r = new SvgRenderer(element, { drawSlot, primitives, drawUse }); r.draw(widget.frame(w, h))
import { vkOf } from './core.mjs'
import { callMethod, setChecked } from './interface.mjs'
import { setAttribute, setMarkup } from './safe-markup.mjs'
export { vkOf }

const NS = 'http://www.w3.org/2000/svg'
const el = tag => document.createElementNS(NS, tag)
const FIELD = '\x1f', RECORD = '\x1e'
export class SvgRenderer {
  constructor (element, host = {}) {
    this.host = host; this.svg = el('svg'); this.svg.style.display = 'block'; element.append(this.svg)
    this.els = new Map([['0', this.svg]]); this.stats = { records: 0, ms: 0 }
  }
  hostDrawn ([, id, k, kind, name, rect, layer, state]) {
    const r = JSON.parse(rect), { host } = this, l = JSON.parse(layer)
    const made = kind === 'slot' ? host.drawSlot?.(name, r) : kind === 'primitive' ? host.primitives?.[name]?.(l, r, JSON.parse(state)) : host.drawUse?.(name, r, l)
    const place = this.els.get(id).querySelector(`[oo-host="${k}"]`); if (place) place.innerHTML = made || ''
  }
  draw (frame) {
    const t0 = performance.now(), { els } = this
    const records = frame.changes ? frame.changes.split(RECORD) : []
    for (const record of records) {
      if (!record) continue
      const f = record.split(FIELD), id = f[1]
      switch (f[0]) {
        case 'x': this.svg.replaceChildren(); els.clear(); els.set('0', this.svg); break
        case 's': { const box = `0 0 ${f[1]} ${f[2]}`; this.svg.setAttribute('viewBox', box); this.svg.setAttribute('width', f[1]); this.svg.setAttribute('height', f[2]); break }
        case 'c': els.set(id, el(f[2] || 'g')); break
        case 'd': els.delete(id); break
        case 'o': els.get(id).replaceChildren(...(f[2] ? f[2].split(',').map(k => els.get(k)) : [])); break
        case 'a': if (f.length > 3) setAttribute(els.get(id), f[2], f[3]); else els.get(id).removeAttribute(f[2]); break
        case 'm': setMarkup(els.get(id), f[2]); cutFrames(els.get(id)); break
        case 'h': this.hostDrawn(f); break
        case 'e': { const e = els.get(id).getElementsByTagName('*')[+f[2]]; if (f.length > 4) setAttribute(e, f[3], f[4]); else e.removeAttribute(f[3]); cutFrames(els.get(id)); break }
        case 't': els.get(id).getElementsByTagName('*')[+f[2]].textContent = f[3]; break
      }
    }
    this.stats.records = records.length; this.stats.ms = performance.now() - t0
  }
}

// a filmstrip's frame drawn from a picture of its own: the whole strip scaled would smooth its neighbours' rows into its edges
const frameCuts = new Map()
function cutFrames (root) {
  for (const im of root.querySelectorAll('image[data-frames]')) {
    const src = im.getAttribute('data-src'), n = +im.getAttribute('data-frames'), at = +im.getAttribute('data-frame'), key = `${src}|${at}|${n}`, cut = frameCuts.get(key)
    if (typeof cut === 'object') {   // (the frame cut out, in its own pixels: the strip's preserveAspectRatio - its fit - keeps its proportions)
      if (im.getAttribute('href') !== cut.url) { im.setAttribute('href', cut.url); im.setAttribute('width', cut.w); im.setAttribute('height', cut.h) }
      if (im.parentNode.getAttribute('viewBox') !== cut.view) im.parentNode.setAttribute('viewBox', cut.view)
      continue
    }
    if (cut) continue
    frameCuts.set(key, true); const pic = new Image(); pic.crossOrigin = 'anonymous'
    pic.onload = () => { const h = pic.naturalHeight / n, c = document.createElement('canvas'); c.width = pic.naturalWidth; c.height = Math.max(1, Math.round(h)); c.getContext('2d').drawImage(pic, 0, at * h, pic.naturalWidth, h, 0, 0, c.width, c.height); frameCuts.set(key, { url: c.toDataURL(), w: c.width, h: c.height, view: `0 0 ${c.width} ${c.height}` }); cutFrames(document) }   // (every image of it shown now - the elements may have been written again while it loaded)
    pic.onerror = () => frameCuts.delete(key); pic.src = src
  }
}

// --- what the page shows beside the drawing ----------------------------------------------------------------------------
const loadedFaces = new Map()
function loadFace (core, url, family, descriptors) {   // (resolves once usable - drawn by the browser, measured by the core from its outlines; a face that fails is the fallback's)
  const key = family + '|' + url
  if (!loadedFaces.has(key)) {
    loadedFaces.set(key, fetch(url).then(r => r.arrayBuffer()).then(bytes => {
      core.addFont(family, bytes)
      return new FontFace(family, bytes, descriptors).load().then(f => { document.fonts.add(f) })
    }).catch(() => {}))
  }
  return loadedFaces.get(key)
}
// (document.md's Fonts: no text seen in a fallback face. Drawn hidden until its faces are usable, a second at most, then laid out in them)
function loadFonts (core, bundle, assetBase, svg, then) {
  const named = typeof FontFace === 'function' ? core.faces(bundle) : []   // (its fonts, and any fontFile its layers name)
  if (!named.length) return Promise.resolve()
  svg.style.visibility = 'hidden'
  const declared = bundle.fonts || []
  const faces = Promise.all(named.map(f => { const d = declared.find(x => x && x.family === f.family && x.src === f.src) || {}; return loadFace(core, bundle.assets?.[f.src] || assetBase + f.src, f.family, { weight: String(d.weight ?? 400), style: d.style || 'normal', stretch: d.stretch || 'normal' }) }))
  return Promise.race([faces, new Promise(r => setTimeout(r, 1000))]).then(() => { svg.style.visibility = ''; then() })
}

// WAI-ARIA, from the core's tree: an element per part with a role, over it on the screen; the widget owns them, the focused one its active descendant
let nextAria = 0
function ariaLayer (element, svg, w, openMenu) {
  const holder = document.createElement('div'), id = `oo-aria-${++nextAria}`, els = new Map(); holder.id = id
  Object.assign(holder.style, { position: 'absolute', left: '0', top: '0', width: '0', height: '0', overflow: 'visible', pointerEvents: 'none', opacity: '0' })
  const set = (e, name, v) => { const off = v == null || (v === false && !/-(selected|checked|pressed|expanded)$/.test(name)); if (off) e.removeAttribute(name); else if (e.getAttribute(name) !== String(v)) e.setAttribute(name, String(v)) }
  const ariaKeys = new WeakMap()
  const attrs = (e, part) => {
    set(e, 'role', part.role); set(e, 'aria-label', part.name ?? null)
    const values = { checked: part.checked, valuenow: part.value?.now, valuemin: part.value?.min, valuemax: part.value?.max, ...part.aria }
    const keys = new Set(Object.keys(values))
    for (const key of ariaKeys.get(e) || []) if (!keys.has(key)) set(e, 'aria-' + key, null)
    for (const [key, value] of Object.entries(values)) set(e, 'aria-' + key, value)
    ariaKeys.set(e, keys)
  }
  const parts = (e, id, items, each) => {   // (the element's own children: a tab list's tabs, a menu's items)
    while (e.children.length > items.length) e.lastChild.remove()
    items.forEach((it, i) => { let c = e.children[i]; if (!c) { c = document.createElement('div'); c.id = `${id}_${i}`; e.append(c) } each(c, it) })
  }
  const item = (c, it) => { set(c, 'role', it.role || 'option'); set(c, 'aria-label', it.label); for (const [k, v] of Object.entries(it)) if (k !== 'role' && k !== 'label') set(c, 'aria-' + k, v) }
  const menuItem = (c, it) => {
    set(c, 'role', it.separator ? 'separator' : 'menuitem'); set(c, 'aria-label', it.separator ? null : it.label); set(c, 'aria-disabled', !it.separator && it.disabled ? 'true' : null)
    set(c, 'aria-keyshortcuts', !it.separator && it.shortcut ? String(it.shortcut).replace('\u2318', 'Meta+') : null)
  }
  return {
    sync () {
      const tree = w.accessibility(); if (!tree || !tree.children) return
      if (!holder.isConnected) { if (getComputedStyle(element).position === 'static') element.style.position = 'relative'; element.append(holder) }
      const seen = new Set(); let active = null
      const b = svg.getBoundingClientRect(), o = element.getBoundingClientRect()
      const walk = part => {
        const key = part.path; seen.add(key); let e = els.get(key)
        if (!e) { e = document.createElement('div'); e.id = `${id}-${els.size}`; e.style.position = 'absolute'; e.style.pointerEvents = 'none'; holder.append(e); els.set(key, e) }
        Object.assign(e.style, { left: `${b.left - o.left + part.rect[0]}px`, top: `${b.top - o.top + part.rect[1]}px`, width: `${part.rect[2]}px`, height: `${part.rect[3]}px` })
        attrs(e, part); if (part.focused) active = e
        if (part.text != null && e.textContent !== part.text) e.textContent = part.text
        if (part.items) { parts(e, e.id, part.items, item); if (part.focused && !w.editing() && e.children[part.active]) active = e.children[part.active] }
        part.children.forEach(walk)
      }
      tree.children.forEach(walk)
      const menu = openMenu()
      if (menu) {
        seen.add('$menu'); let e = els.get('$menu')
        if (!e) { e = document.createElement('div'); e.id = `${id}-menu`; e.style.position = 'absolute'; holder.append(e); els.set('$menu', e) }
        set(e, 'role', 'menu'); parts(e, e.id, menu.items, menuItem); active = menu.hover >= 0 && e.children[menu.hover] ? e.children[menu.hover] : e
      }
      for (const [key, e] of els) if (!seen.has(key)) { e.remove(); els.delete(key) }
      if (tree.role !== 'group' || tree.name != null) attrs(svg, tree)
      if (els.size) svg.setAttribute('aria-owns', id)
      if (active) svg.setAttribute('aria-activedescendant', active.id); else svg.removeAttribute('aria-activedescendant')
    },
    destroy () { holder.remove() }
  }
}

// A part's tooltip: after the pointer has rested on it a moment, a small raised label under it; a live one (a value's) at once, above, kept while pressed
const TIP_WAIT = 700, TIP_SHOWN = 3500
let nextTip = 0
function tooltips (svg, w) {
  let box = null, label = null, timer = 0, forKey = '', mode = ''   // ('' none, 'wait', 'on', 'done')
  const make = () => {
    if (box) return box
    box = document.createElement('div'); box.id = `oo-tip-${++nextTip}`; box.setAttribute('role', 'tooltip')
    Object.assign(box.style, { position: 'fixed', zIndex: 1000, pointerEvents: 'none', display: 'none', opacity: 0, transition: 'opacity 140ms ease-out', padding: '5px 9px', borderRadius: '6px', whiteSpace: 'pre', background: '#1c1d21', color: '#e8e8ec', font: '500 11.5px/16px Inter, system-ui, sans-serif', border: '1px solid rgba(255,255,255,.09)', boxShadow: '0 6px 18px rgba(0,0,0,.38), 0 1px 3px rgba(0,0,0,.3)', fontOpticalSizing: 'none' })
    const arrow = document.createElement('div')
    Object.assign(arrow.style, { position: 'absolute', top: '-5px', left: 'var(--tip-arrow, 12px)', width: '8px', height: '8px', background: '#1c1d21', borderLeft: '1px solid rgba(255,255,255,.09)', borderTop: '1px solid rgba(255,255,255,.09)', transform: 'rotate(45deg)' })
    label = document.createElement('span'); box.append(arrow, label); document.body.append(box)
    themed(arrow); return box
  }
  const themed = arrow => {   // (a theme's tooltip: its own look from the tokens, no triangle)
    const t = w.tokens(); if (t['tooltip.fill'] == null) return
    const px = v => `${+v || 0}px`
    Object.assign(box.style, { background: t['tooltip.fill'], color: t['tooltip.text'], borderRadius: px(t['tooltip.radius']), padding: `${px(t['tooltip.padY'])} ${px(t['tooltip.padX'])}`, border: `${px(t['tooltip.borderWidth'])} solid ${t['tooltip.border'] || 'transparent'}`, font: `400 ${px(t['tooltip.fontSize'])}/1.35 ${t['font.family'] ? `'${t['font.family']}', ` : ''}system-ui, sans-serif`, boxShadow: +t['tooltip.shadowBlur'] > 0 ? `0 ${px(t['tooltip.shadowY'])} ${px(t['tooltip.shadowBlur'])} ${t['tooltip.shadowColor']}` : 'none' })
    arrow.style.display = 'none'
  }
  const hide = () => {
    svg.removeAttribute('aria-describedby'); clearTimeout(timer); if (mode === 'wait') mode = ''
    if (!box || box.style.display === 'none') return
    box.style.opacity = 0; timer = setTimeout(() => { if (box && box.style.opacity === '0') box.style.display = 'none' }, 160)
  }
  const place = (tip, fresh) => {
    make(); const r = svg.getBoundingClientRect(), [x, y, bw, bh] = tip.rect
    if (fresh) {
      label.textContent = tip.text; box.style.display = 'block'; box.style.transition = 'opacity 140ms ease-out'; svg.setAttribute('aria-describedby', box.id)
      requestAnimationFrame(() => { if (box && mode === 'on') box.style.opacity = 1 })
      clearTimeout(timer); timer = setTimeout(() => { mode = 'done'; hide() }, TIP_SHOWN)
    }
    if (tip.beside >= 0) {   // (tooltipBeside: past what is beside it, centred on the part)
      box.style.left = `${Math.max(0, Math.min(r.left + x + bw + tip.beside + 6, innerWidth - box.offsetWidth - 6))}px`; box.style.top = `${r.top + y + (bh - box.offsetHeight) / 2}px`
      return
    }
    const tw = box.offsetWidth, ax = r.left + x + Math.min(bw / 2, 16), left = Math.max(4, Math.min(ax - 16, innerWidth - tw - 6))
    box.style.left = `${left}px`; box.style.top = `${r.top + y + bh + 8}px`; box.style.setProperty('--tip-arrow', `${Math.max(6, Math.min(tw - 14, ax - left - 4))}px`)
  }
  const live = tip => {
    make(); const r = svg.getBoundingClientRect(), [, y] = tip.rect
    if (box.style.display !== 'block') { box.style.display = 'block'; box.style.transition = 'none'; box.style.opacity = 1 }
    svg.setAttribute('aria-describedby', box.id); if (label.textContent !== tip.text) label.textContent = tip.text
    box.style.left = `${Math.max(4, Math.min(r.left + tip.px - box.offsetWidth / 2, innerWidth - box.offsetWidth - 6))}px`; box.style.top = `${r.top + y - box.offsetHeight - 4}px`
  }
  return {
    update () {
      const tip = w.tooltip(); if (!tip) { hide(); forKey = ''; mode = ''; return }
      const key = tip.rect.join() + '\0' + tip.text
      if (tip.live) { forKey = key; mode = 'on'; clearTimeout(timer); live(tip); return }
      if (key !== forKey) { hide(); forKey = key; mode = 'wait'; clearTimeout(timer); timer = setTimeout(() => { if (forKey === key) { mode = 'on'; place(tip, true) } }, TIP_WAIT) } else if (mode === 'on') place(tip, false)
    },
    destroy () { clearTimeout(timer); box?.remove() }
  }
}

// The keyboard a touch screen brings up: an input of its own, invisible; it always holds one character, so its delete has something to delete
const SENTINEL = '\u200b'
function touchKeyboard (element, svg, w, then) {
  const keys = document.createElement('input'); let touch = false, started = 0
  keys.setAttribute('aria-label', 'Value'); keys.autocomplete = 'off'; keys.tabIndex = -1   // (no stop in the page's Tab order: the core's focus goes on past it)
  Object.assign(keys.style, { position: 'absolute', opacity: '0', width: '1px', height: '1px', fontSize: '16px', pointerEvents: 'none', left: '0', top: '0' })   // (16px: iOS zooms into a smaller one)
  if (getComputedStyle(element).position === 'static') element.style.position = 'relative'
  element.append(keys)
  const type = ch => w.character((ch === ',' && !w.editingFree() ? '.' : ch).charCodeAt(0))
  const keyOf = (key, vk) => w.key(vk, { key, code: key })
  keys.addEventListener('focus', () => { if (!touch) return; const fit = () => svg.scrollIntoView({ block: 'center', behavior: 'smooth' }); window.visualViewport?.addEventListener('resize', fit, { once: true }); setTimeout(fit, 300) })
  keys.addEventListener('keydown', e => { const vk = vkOf(e.key); if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'PageUp', 'PageDown', 'Home', 'End', 'Enter', 'Escape'].includes(e.key) && w.editing()) { keyOf(e.key, vk); e.preventDefault(); then() } })
  keys.addEventListener('beforeinput', e => {
    if (!w.editing()) return
    if (e.inputType === 'deleteContentBackward') keyOf('Backspace', 0x08)
    else if (e.inputType === 'deleteContentForward') keyOf('Delete', 0x2E)
    else if (e.inputType === 'insertLineBreak') keyOf('Enter', 0x0D)
    else if (e.data) for (const ch of e.data) type(ch)
    e.preventDefault(); then()
  })
  keys.addEventListener('input', () => {   // (where beforeinput is not sent: what was typed read back)
    if (!w.editing()) return
    if (!keys.value.includes(SENTINEL)) keyOf('Backspace', 0x08)
    for (const ch of keys.value.replace(SENTINEL, '')) type(ch)
    keys.value = SENTINEL; then()
  })
  keys.addEventListener('blur', () => {
    if (!w.editing() || !touch) return
    if (Date.now() - started < 800) { setTimeout(() => keys.focus({ preventScroll: true }), 0); return }   // (the tap's own aftermath: still editing)
    keyOf('Enter', 0x0D); then()
  })
  let was = false
  return {
    keys,
    pointer (type) { touch = type === 'touch' },
    update () {
      const now = w.editing()
      if (now && !was) { started = Date.now(); if (touch) { keys.setAttribute('inputmode', w.editingFree() ? 'text' : 'decimal'); keys.value = SENTINEL; keys.focus({ preventScroll: true }) } }
      was = now
    },
    destroy () { keys.remove() }
  }
}

// a use baked to flat markup or to rendered pixels (baked.md): the page's to draw, from the bundle
const rasterUrls = new WeakMap()
function rasterUrl (r) {
  if (rasterUrls.has(r)) return rasterUrls.get(r)
  const bytes = Uint8Array.from(atob(r.rgba), ch => ch.charCodeAt(0)), words = new Uint32Array(bytes.buffer), c = document.createElement('canvas'); c.width = r.w; c.height = r.h
  const x = c.getContext('2d'), img = x.createImageData(r.w, r.h)
  for (let i = 0; i < words.length; ++i) {   // (premultiplied ARGB words to straight RGBA)
    const v = words[i], a = v >>> 24, un = a ? 255 / a : 0, o = i * 4
    img.data[o] = ((v >> 16) & 255) * un; img.data[o + 1] = ((v >> 8) & 255) * un; img.data[o + 2] = (v & 255) * un; img.data[o + 3] = a
  }
  x.putImageData(img, 0, 0); const url = c.toDataURL(); rasterUrls.set(r, url); return url
}
const scopedIds = (svg, prefix) => svg.replace(/(\sid="|url\(#|href="#)/g, m => m + prefix)
const innerOf = svg => { const m = /^\s*<svg[^>]*>([\s\S]*)<\/svg>\s*$/.exec(svg); return m ? m[1] : svg }
function bakedUse (components, prefix) {
  return (name, [x, y, w, h]) => {
    const c = components?.[name]; if (!c) return null
    if (c.flat) return `<svg x="${x}" y="${y}" width="${w}" height="${h}" viewBox="0 0 ${c.flat.w} ${c.flat.h}">${scopedIds(innerOf(c.flat.svg), `${prefix}${name}_`)}</svg>`
    if (c.raster) return `<image x="${x}" y="${y}" width="${w}" height="${h}" href="${rasterUrl(c.raster)}"/>`
    return null
  }
}

// A context menu ($menu): the bundle's menu component (the root's "menu" names it, else "menu") over the widget at the pointer, its state
// { items, hover, row, separator, pad }; a press outside or Escape closes it. No such component: the host's onMenu(items, [x, y], from), answering with the id.
function menuLayer (element, core, bundle, w, name, svg, onMenu, then) {
  let open = null, gone = false   // ({ from, items, hover, widget, renderer, el }; gone: destroyed, its widget with it)
  const close = () => { if (!open) return; open.el.remove(); open.widget.destroy(); open = null; document.removeEventListener('pointerdown', outside, true); document.removeEventListener('keydown', escape, true); then() }
  const outside = e => { if (open && !open.el.contains(e.target)) close() }
  const escape = e => { if (e.key === 'Escape' && open) { e.preventDefault(); e.stopPropagation(); close() } }
  const tokenNum = (tokens, v) => typeof v === 'string' ? +tokens[v.replace(/[{}]/g, '')] || 0 : v
  const show = ({ params: { items, x, y }, from }) => {
    close()
    const menuName = bundle.components?.[name]?.widget?.menu || 'menu', def = bundle.components?.[menuName]?.widget
    if (!def) {
      if (onMenu) Promise.resolve(onMenu(items, [x, y], from)).then(id => { if (id != null && !gone) { w.menuChosen(from, id); then() } })
      return
    }
    const tokens = w.tokens(), m = def.menu || {}, row = tokenNum(tokens, m.row) || 26, separator = tokenNum(tokens, m.separator) || 9, pad = tokenNum(tokens, m.pad) || 6
    const h = pad * 2 + items.reduce((a, it) => a + (it.separator ? separator : row), 0); let width = def.size[0]
    if (m.fit && core.ports.textWidth) {   // (as wide as its longest item needs, no wider than its own)
      const f = m.fit, font = f.font || 'Inter', wide = (text, size, weight) => core.ports.textWidth(`${weight} ${size}px ${font}, Inter, sans-serif`, String(text))
      const need = Math.max(...items.filter(it => !it.separator).map(it => wide(it.label ?? '', f.label || 13, 500) + (it.shortcut ? (f.gap || 24) + wide(it.shortcut, f.shortcut || 12, 400) : 0)))
      width = Math.min(width, Math.ceil(2 * pad + (f.inset || 24) + need + (f.end || 12)))
    }
    const area = svg.getBoundingClientRect(), left = x + width > area.width ? Math.max(0, x - width) : x, top = y + h > area.height ? Math.max(0, y - h) : y
    const el = document.createElement('div'); Object.assign(el.style, { position: 'absolute', left: `${left}px`, top: `${top}px`, zIndex: 999 }); element.append(el)
    const widget = core.widget({ ...bundle, root: menuName }); widget.page({}); const renderer = new SvgRenderer(el, {})
    const state = { items, hover: -1, row, separator, pad }, draw = () => { widget.patch(state); const f = widget.frame(width, h, { zoom: 1 }); renderer.draw(f); if (f.animating) requestAnimationFrame(() => { if (open?.widget === widget) draw() }) }
    open = { from, items, get hover () { return state.hover }, widget, renderer, el }
    const rowAt = e => { const py = e.clientY - el.getBoundingClientRect().top; let at = pad; for (let i = 0; i < items.length; ++i) { const rh = items[i].separator ? separator : row; if (py >= at && py < at + rh) return items[i].separator ? -1 : i; at += rh } return -1 }
    el.addEventListener('pointermove', e => { const r = rowAt(e); if (r !== state.hover) { state.hover = r; draw(); then() } })
    el.addEventListener('pointerleave', () => { if (state.hover !== -1) { state.hover = -1; draw(); then() } })
    el.addEventListener('pointerup', e => { const it = items[rowAt(e)]; if (!it || it.disabled) return; close(); w.menuChosen(from, it.id); then() })
    if (m.closeOutside !== false) document.addEventListener('pointerdown', outside, true)
    document.addEventListener('keydown', escape, true)
    draw(); then()
  }
  return { show, close, destroy () { gone = true; close() }, get open () { return open } }
}

// --- a widget in an element: the core, this renderer, the browser's input and frames ---------------------------------------
let nextMount = 0
export function mount (element, core, bundle, { fit = false, size, scale = 1, occlusion = true, state: initial, onChange, onCommand, onMenu, tokens: hostTokens, themes, fontBase, slotFallbacks, ...host } = {}) {
  const w = core.widget(bundle, { fill: fit, fit, occlusion })
  if (slotFallbacks) w.slotFallbacks(true)
  if (fontBase != null && host.assetBase == null) host.assetBase = fontBase
  if (hostTokens) w.setTokens(hostTokens)
  if (themes) w.setThemes(themes)
  if (initial) w.patch(initial)
  const baked = bakedUse(bundle.components, `oo-use${++nextMount}-`), hasBaked = Object.values(bundle.components || {}).some(c => c.flat || c.raster)
  if (hasBaked) { const drawUse = host.drawUse; host = { ...host, drawUse: (name, r, l) => baked(name, r) ?? drawUse?.(name, r, l) } }
  w.page(host)
  const r = new SvgRenderer(element, host)
  const designSize = (s => s && core.applyTokens(s, w.tokens()))(bundle.components?.[bundle.root]?.widget?.size)   // (its size may be tokens)
  const sized = size || (!fit && designSize ? [designSize[0] * scale, designSize[1] * scale] : null)
  const area = () => fit || !sized ? [element.clientWidth || sized?.[0] || 300, element.clientHeight || sized?.[1] || 150] : sized
  const zoomOf = () => fit ? 0 : scale
  let queued = 0, alive = true, last = '', ariaTimer = 0, lastW = 0, lastH = 0, stateNow = null, menuPending = false
  const stats = { renders: 0, ms: 0, max: 0, records: 0 }
  const stateOf = () => stateNow ??= w.state()
  const svg = r.svg
  if (fit) {   // (the element's size is the host's: the picture fills it, centred, taking no part in its size - else a shrink would set a
    // smaller height the picture then keeps; an element with no height of its own takes the root's proportions)
    if (!element.style.position && getComputedStyle(element).position === 'static') element.style.position = 'relative'
    Object.assign(svg.style, { position: 'absolute', left: '50%', top: '50%', transform: 'translate(-50%, -50%)' })
    if (!element.clientHeight && designSize) element.style.aspectRatio = `${designSize[0]} / ${designSize[1]}`
  }
  const menu =menuLayer(element, core, bundle, w, bundle.root, svg, onMenu, () => after())
  const aria = ariaLayer(element, svg, w, () => menu.open), tips = tooltips(svg, w)
  const syncAria = () => { if (!ariaTimer && alive) ariaTimer = setTimeout(() => { ariaTimer = 0; if (alive) aria.sync() }, 100) }
  let cursorNow = ''
  const draw = (now = performance.now()) => {
    cancelAnimationFrame(queued); queued = 0; if (!alive) return   // (drawn by hand too: one chain of frames)
    const [W, H] = area(); lastW = W; lastH = H
    const t0 = performance.now(); stateNow = null
    // (the page's device pixels a unit: what dithered gradients and snapped strokes are made on - the SVG itself laid on whole device
    // pixels by the engine, wherever the page puts it, so its origin needs no fraction)
    const frame = w.frame(W, H, { zoom: zoomOf(), now, device: globalThis.devicePixelRatio || 1 })
    r.draw(frame)
    const ms = performance.now() - t0; stats.renders++; stats.ms += ms; stats.max = Math.max(stats.max, ms); stats.records += r.stats.records
    if (frame.changes) syncAria()
    settle()
    const c = w.cursor(); if (c !== cursorNow) svg.style.cursor = cursorNow = c
    if (frame.animating) request()
  }
  const request = () => { if (!queued && alive) queued = requestAnimationFrame(t => draw(t)) }
  // (a behaviour's $focus, a frame's overlay hearing shown: the page's focus follows it, and returns to where it was)
  const returns = []
  const pageFocus = () => { const asked = w.focusRequest(); if (asked == null) return
    if (returns.length && returns.at(-1).owner !== asked) { const { dom } = returns.pop(); if (dom?.isConnected) dom.focus({ preventScroll: true }); else if (dom === null) svg.blur(); return }
    if (!asked) return
    if (document.activeElement !== svg) { returns.push({ owner: asked, dom: document.activeElement === document.body ? null : document.activeElement }); own(() => svg.focus({ preventScroll: true })) }
  }
  let ownFocus = false
  const own = act => { ownFocus = true; try { act() } finally { ownFocus = false } }   // (the host's, or $focus's: no entering by Tab)
  const settle = () => { pageFocus(); let told = false; for (const c of w.commands()) { told = true; handled(c) } if (told) after() }
  const touch = touchKeyboard(element, svg, w, () => after())
  const handled = c => {
    if (c.method === '$menu') { menu.show(c); return }
    if (c.method === 'input.menu') { menuPending = true; c.params.paste = true }   // (the page's clipboard answers only when asked: always offered, as @ooidget/web's)
    onCommand?.(c)
  }
  const after = () => {
    stateNow = null
    for (const c of w.commands()) handled(c)
    pageFocus()
    if (onChange) { const t = JSON.stringify(w.state()); if (t !== last) { last = t; onChange(JSON.parse(t)) } }
    tips.update(); touch.update(); syncAria()
    request()
  }
  svg.setAttribute('tabindex', '0'); svg.style.outline = 'none'; svg.style.touchAction = 'none'
  svg.style.userSelect = 'none'; svg.style.maxWidth = '100%'; svg.style.height = 'auto'   // (as @ooidget/web's: a press does not select it, it fits its container's width)
  const point = e => { const b = svg.getBoundingClientRect(); return [e.clientX - b.left, e.clientY - b.top] }
  let heldNow = 0
  const modifiers = e => { const was = heldNow; heldNow = e.shiftKey | e.ctrlKey << 1 | e.altKey << 2; w.modifiers(e.shiftKey, e.ctrlKey, e.altKey); return heldNow !== was }
  const paste = e => {   // (the page's clipboard answers later: the edit takes it then)
    if (!navigator.clipboard) return true
    e.preventDefault(); navigator.clipboard.readText().then(t => { if (alive && t && w.editing()) { w.paste(t); after() } }).catch(() => {})
    return false
  }
  const listeners = {
    pointermove: e => {   // (nothing it shows changed - the same part, whose drawing does not read the pointer: no frame; its tooltip's clock goes on)
      const held = modifiers(e), moved = w.pointerMove(...point(e))
      if (held || moved) after(); else tips.update()
    },
    pointerdown: e => { touch.pointer(e.pointerType); if (e.button === 2) return; try { svg.setPointerCapture?.(e.pointerId) } catch {} w.modifiers(e.shiftKey, e.ctrlKey, e.altKey); w.button(e.button); w.pointerDown(...point(e)); after() },
    pointerup: e => { if (e.button === 2) return; w.pointerUp(...point(e)); after() },
    pointerleave: () => { w.pointerMove(-1e6, -1e6); after() },
    pointercancel: () => { w.pointerCancel(); after() },   // (a touch taken by the page - a scroll, a gesture: released, nowhere, so nothing is clicked)
    contextmenu: e => { if (w.contextMenu(...point(e))) e.preventDefault(); after() },   // (the browser's own menu stays where nothing here used the click)
    wheel: e => { e.preventDefault(); w.modifiers(e.shiftKey, e.ctrlKey, e.altKey); w.wheel(...point(e), -e.deltaY / 100); after() },
    keydown: e => {
      if ((e.ctrlKey || e.metaKey) && !e.altKey && e.key.toLowerCase() === 'v' && w.editing() && !paste(e)) return
      let used = w.key(vkOf(e.key), { key: e.key, code: e.code, shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey, meta: e.metaKey })
      if (e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey && w.editing()) for (let i = 0; i < e.key.length; ++i) used = w.character(e.key.charCodeAt(i)) || used
      if (used && !w.focusLeft()) e.preventDefault()   // (out of the widget: the browser's Tab goes on to the page's next)
      after(); draw()   // (now, not at the next frame: what it opened hears shown, its focus taken, before the next key)
    },
    keyup: e => { if (w.keyUp(vkOf(e.key), { key: e.key, code: e.code, shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey, meta: e.metaKey })) e.preventDefault(); after() },
    focus: () => { if (!pressing && !ownFocus && w.focusIn(tabBack)) after() },   // (the page's Tab, into it: its first, or its last coming back)
    blur: e => { if (e.relatedTarget === touch.keys || menuPending) return; w.focusOut(); after() }   // (its menu open, the app's, elsewhere: the edit kept for its pick)
  }
  let tabBack = false, pressing = false
  const onTab = e => { if (e.key === 'Tab') tabBack = e.shiftKey }
  const onPress = () => { pressing = true; setTimeout(() => { pressing = false }, 0) }
  document.addEventListener('keydown', onTab, true); svg.addEventListener('pointerdown', onPress, true)
  for (const [k, f] of Object.entries(listeners)) svg.addEventListener(k, f, k === 'wheel' ? { passive: false } : undefined)
  // (the element's size is the host's: a fitted root follows it)
  const resized = fit && typeof ResizeObserver === 'function' ? new ResizeObserver(() => { if (element.clientWidth !== lastW || element.clientHeight !== lastH) draw() }) : null
  resized?.observe(element)
  // (motion.md: reduced motion followed as it changes)
  // (expressions.md's env, what the page knows; dark and hover followed as well)
  const motionQuery = typeof matchMedia === 'function' ? matchMedia('(prefers-reduced-motion: reduce)') : null, darkQuery = motionQuery && matchMedia('(prefers-color-scheme: dark)'), hoverQuery = motionQuery && matchMedia('(hover: hover)')
  const onMotion = () => { w.reducedMotion(motionQuery.matches); w.env({ dark: darkQuery.matches, hover: hoverQuery.matches, themes: themes || [] }); request() }
  if (motionQuery) { onMotion(); for (const q of [motionQuery, darkQuery, hoverQuery]) q.addEventListener('change', onMotion) }
  const redrawn = change => (...args) => { change(...args); request() }
  const fontsReady = loadFonts(core, bundle, host.assetBase || '', svg, () => { core.ports?.clear?.(); if (!alive) return; w.fresh(); draw() })
  const unlanded = core.onLanded?.(() => { if (alive) { w.fresh(); draw() } })   // (a field's picture made: written again with it)
  draw()
  return {
    core: w, renderer: r, draw, request, svg, fontsReady,
    setTokens: redrawn(w.setTokens),
    setThemes: redrawn(list => { w.setThemes(list); w.env({ themes: list }) }),
    get state () { return stateOf() },
    get editing () { return w.editing() },
    focus () { own(() => svg.focus({ preventScroll: true })) },   // (the page's focus, nothing in it focused yet: the host's call, not a Tab)
    takes: (x, y) => w.takes(x, y),
    setState (partial, { silent = false, glide = false } = {}) {
      const now = stateOf(); if (!Object.entries(partial || {}).some(([k, v]) => JSON.stringify(now[k]) !== JSON.stringify(v))) return
      if (glide) w.glide()
      w.patch(partial); stateNow = null
      if (silent) { if (onChange) last = JSON.stringify(w.state()) } else after()
      request()
    },
    set (patch) { const errors = setChecked(w, bundle.components?.[bundle.root], patch); if (errors) return errors; stateNow = null; if (onChange) last = JSON.stringify(w.state()); request(); return null },   // (silent, as setState's: "change" is for what the widget did)
    call (method, args = null) { callMethod(w, bundle.components?.[bundle.root], method, args); after() },
    forceState (f) { w.force(f || {}); request() },
    stats () { const out = { renders: stats.renders, ms: +stats.ms.toFixed(2), max: +stats.max.toFixed(2), records: stats.records, ...w.diagnostics() }; stats.renders = stats.ms = stats.max = stats.records = 0; return out },
    profile (on = true) { return w.profile(on) },
    editCommand (what, clip) {   // (its menu's pick, the page's clipboard unless given: done, the field focused again)
      menuPending = false
      let done
      if (what === 'paste' && clip != null) done = w.paste(clip)
      else if (what === 'paste') { navigator.clipboard?.readText().then(t => { if (alive && t && w.editing()) { w.paste(t); after() } }).catch(() => {}); done = true } else done = w.editCommand(what)
      if (w.editing()) svg.focus(); after(); return done
    },
    menuClosed () { if (!menuPending) return; menuPending = false; if (w.editing()) svg.focus() },
    slots: () => w.slots(),   // (each slot's box, in design units)
    destroy () {
      if (!alive) return
      alive = false; w.focusOut(); for (const c of w.commands()) handled(c); unlanded?.(); cancelAnimationFrame(queued); clearTimeout(ariaTimer); document.removeEventListener('keydown', onTab, true); resized?.disconnect(); for (const q of [motionQuery, darkQuery, hoverQuery]) q?.removeEventListener('change', onMotion)
      menu.destroy(); tips.destroy(); touch.destroy(); aria.destroy(); svg.remove(); w.destroy()
    }
  }
}

// @ooidget/web's call on one core: mountWidget(el, bundle, name, options), the handle the same
export const mountWidgetOn = core => (element, bundle, name, options) => mount(element, core, { ...bundle, root: name }, options)
