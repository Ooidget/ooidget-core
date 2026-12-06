// The headless core on the web: documents, frames and events in, the draw list out. One module, one heap, any number of widgets.
//   const core = await createCore({ moduleUrl })               (ooidget-core.js, as built by wasm/build.mjs)
//   const w = core.widget({ components, modules, styles, tokens | tokenFile, root }, { fill })
//   w.frame(width, height, { zoom, scale, now, device })             ({ changes, animating }: the renderer's, SvgWrite.h; w.list: the spec's draw list)
//   w.pointerMove(x, y, now) ...                               (true when something it shows changed)
//   await core.plugins.add(bytes); core.plugins.start()      (plugins, each its own WebAssembly module: wasm/plugins.mjs)
// Text is measured through a port: the browser's own, measure: false for the core's estimate (headless, as native's tests).
import { createPlugins } from './plugins.mjs'

const NAMED_KEYS = { Backspace: 0x08, Tab: 0x09, Enter: 0x0D, Escape: 0x1B, ' ': 0x20, PageUp: 0x21, PageDown: 0x22, End: 0x23, Home: 0x24, ArrowLeft: 0x25, ArrowUp: 0x26, ArrowRight: 0x27, ArrowDown: 0x28, Delete: 0x2E }
export const vkOf = key => NAMED_KEYS[key] ?? (key.length === 1 && /[a-z0-9]/i.test(key) ? key.toUpperCase().charCodeAt(0) : /^F(\d+)$/.test(key) ? 0x6F + +key.slice(1) : 0)
const stretchWords = ['', 'ultra-condensed', 'extra-condensed', 'condensed', 'semi-condensed', 'normal', 'semi-expanded', 'expanded', 'extra-expanded', 'ultra-expanded']
const stretchOf = st => typeof st === 'number' ? stretchWords[st] : st || 'normal'
const familyList = font => /[,'"]/.test(font) ? font : `'${font}'`
const cssFamily = font => font ? `${familyList(font)}, Inter, system-ui, sans-serif` : 'Inter, system-ui, sans-serif'

// The browser's measuring: what a canvas says of a font, kept (a glyph at a size is asked once)
export function browserMeasure () {
  const ctx = (typeof OffscreenCanvas === 'function' ? new OffscreenCanvas(1, 1) : document.createElement('canvas')).getContext('2d')
  const inks = new Map(), lines = new Map(), below = new Map(), boxes = new Map()
  const plain = (typeof OffscreenCanvas === 'function' ? new OffscreenCanvas(1, 1) : document.createElement('canvas')).getContext('2d')   // (the markup's text: no stretch set)
  let font = '', weight = 0, stretch = '', family = ''
  const fontOf = (size, bold) => `${weight || (bold ? 600 : 400)} ${size}px ${cssFamily(family || font)}`
  const set = (css) => { ctx.font = css; ctx.fontStretch = stretchOf(stretch && !isNaN(stretch) ? +stretch : stretch) }
  return {
    style (f, w, st) { font = f; weight = w; stretch = st },
    family (name) { family = name },
    line (size, bold) {
      const css = fontOf(size, bold), key = css + stretch; let m = lines.get(key)
      if (!m) {
        set(css); const t = ctx.measureText('H'), asc = t.fontBoundingBoxAscent, desc = t.fontBoundingBoxDescent
        m = [asc, asc + desc, t.actualBoundingBoxAscent, (asc + desc) / 2]; lines.set(key, m)
      }
      return m
    },
    ink (unit, size, bold) {
      const css = fontOf(size, bold), key = css + stretch + '|' + unit; let m = inks.get(key)
      if (!m) { set(css); m = unitInk(ctx, unit); inks.set(key, m) }
      return m
    },
    textWidth (css, text) { plain.font = css; return plain.measureText(text).width },
    baseBelow (css) {   // (the line box centred, not the em box: its baseline (ascent - descent) / 2 under the centre, per unit of size)
      let k = below.get(css)
      if (k === undefined) { plain.font = css; const m = plain.measureText('Hg'); k = m.fontBoundingBoxAscent != null ? (m.fontBoundingBoxAscent - m.fontBoundingBoxDescent) / 2 / 100 : (1984 - 494) / 2 / 2048; below.set(css, k) }
      return k
    },
    lineBox (css) {   // (the line box's height, ascent and descent, per unit of size: a text's line placed at the top or the bottom of its box)
      let k = boxes.get(css)
      if (k === undefined) { plain.font = css; const m = plain.measureText('Hg'); k = m.fontBoundingBoxAscent != null ? (m.fontBoundingBoxAscent + m.fontBoundingBoxDescent) / 100 : (1984 + 494) / 2048; boxes.set(css, k) }
      return k
    },
    clipboardSet (text) { globalThis.navigator?.clipboard?.writeText(text).catch(() => {}) },
    clear () { inks.clear(); lines.clear(); below.clear(); boxes.clear() }   // (fonts loaded: what was asked of the fallback no longer holds)
  }
}

// A UTF-16 unit's ink and advance in the context's face. The core measures each unit on its own, and draws a surrogate
// pair as its one character: half of a pair measured alone is the width of the replacement character, which left a gap
// after each emoji typed. So each half is half an emoji - the characters past the basic plane that a page's text most has,
// all of one width in a face; another such character is set at that width too.
function unitInk (ctx, unit) {
  if (unit >= 0xD800 && unit <= 0xDFFF) {
    const half = ctx.measureText('\u{1F642}').width / 2
    return [0, half, half]
  }
  const t = ctx.measureText(String.fromCharCode(unit))
  return [-t.actualBoundingBoxLeft, t.actualBoundingBoxRight, t.width]
}

// field(field, w, h, density, landed): a procedural field's picture made by the page (effects.md, Field) - its URL, or '' while it
// is not ready, landed() called when it is (every widget drawn again); none: no field drawn
export async function createCore ({ moduleUrl, measure = true, wasmBinary, field } = {}) {
  const started = performance.now()
  const createModule = (await import(moduleUrl)).default
  const ports = measure === true ? browserMeasure() : measure || {}
  const landedListeners = new Set(), landed = () => { for (const f of landedListeners) f() }
  if (field) ports.field = (text, w, h, density) => field(JSON.parse(text), w, h, density, landed)
  const M = await createModule({ ooidgetPorts: ports, ...(wasmBinary ? { wasmBinary } : {}) })
  const encoder = new TextEncoder(), decoder = new TextDecoder()
  const withText = (text, f) => {
    const bytes = encoder.encode(text), p = M._malloc(bytes.length + 1)
    M.HEAPU8.set(bytes, p); M.HEAPU8[p + bytes.length] = 0
    try { return f(p) } finally { M._free(p) }
  }
  const taken = p => decoder.decode(M.HEAPU8.subarray(p, p + M._oo_length()))
  const answered = ok => { const text = taken(M._oo_result()); if (!ok) throw new Error(text); return text }
  const stats = { startupMs: performance.now() - started, boundaryBytes: 0, boundaryMs: 0, parseMs: 0 }
  // a document read once however many widgets draw it (the same text: the same one), while any does
  const bundles = new Map()
  const acquire = ({ root, ...rest }) => {
    const text = JSON.stringify(rest); let b = bundles.get(text)
    if (!b) {
      const handle = withText(text, p => M._oo_bundle(p))
      if (!handle) throw new Error(taken(M._oo_result()))
      bundles.set(text, b = { text, handle, users: 0 })
    }
    b.users++; return b
  }
  const release = b => { if (b && !--b.users) { bundles.delete(b.text); M._oo_bundle_free(b.handle) } }

  return {
    stats, ports,
    plugins: createPlugins(M),   // (plugins, each its own module: wasm/plugins.mjs)
    onLanded: f => { landedListeners.add(f); return () => landedListeners.delete(f) },   // (what the page made for the core arrived: f, until the returned call)
    plain: (components, tokens) => withText(JSON.stringify({ components, tokens }), p => JSON.parse(taken(M._oo_plain(p)))),
    resolve: components => withText(JSON.stringify(components), p => JSON.parse(taken(M._oo_resolve(p)))),
    resolveTokens: (file, sets) => withText(JSON.stringify({ file, sets }), p => JSON.parse(taken(M._oo_tokens_resolve(p)))),   // ({ values, types, errors })
    applyTokens: (value, tokens) => withText(JSON.stringify({ value, tokens }), p => JSON.parse(taken(M._oo_tokens_apply(p)))),
    tokenMarkup: (text, tokens) => withText(JSON.stringify({ text, tokens }), p => taken(M._oo_token_markup(p))),
    faces: doc => withText(JSON.stringify(doc), p => JSON.parse(taken(M._oo_faces(p)))),   // (the faces a document names: [{ family, src, weight? }] - its fonts, its fontFiles)
    addFont (family, bytes) {   // (a face's file, an ArrayBuffer: the core measures its glyphs by its outlines, as natively; widgets drawn afresh after)
      const b = new Uint8Array(bytes), p = M._malloc(b.length || 1); M.HEAPU8.set(b, p)
      try { return withText(family, f => !!M._oo_font_add(f, p, b.length)) } finally { M._free(p) }
    },
    heap: () => M.HEAPU8.length,   // (extends and behaviours: the plain components)
    // an application's module calls (app-host.md), apart from the widgets' scripts: each throws why it failed
    addModules: bundle => withText(JSON.stringify(bundle), p => { answered(M._oo_modules_add(p)) }),
    callModule: (module, fn, argument) => withText(module, m => withText(fn, f => withText(argument, a => answered(M._oo_module_call(m, f, a))))),   // (argument and answer: JSON texts)
    dropModules: () => M._oo_modules_free(),
    widget (bundle, { fill = false, fit = false, occlusion = true } = {}) {   // occlusion affects paint only, never the logical tree
      const h = M._oo_new(measure ? 1 : 0)
      let held = null
      const load = b => { const next = acquire(b); withText(b.root ?? '', p => M._oo_adopt(h, next.handle, p)); release(held); held = next }
      load(bundle); if (fill) M._oo_fill(h, 1); if (fit) M._oo_fit(h, 1); M._oo_occlusion(h, occlusion ? 1 : 0)
      const page = ({ assetBase = '', drawSlot, primitives, drawUse } = {}) => withText(assetBase, p => M._oo_page(h, p, drawSlot ? 1 : 0, primitives ? 1 : 0, drawUse ? 1 : 0))
      const get = what => taken(M._oo_get(h, what))
      const opts = o => [o.zoom ?? 0, o.scale ?? 1, o.now ?? performance.now()]
      return {
        load,
        occlusion: on => M._oo_occlusion(h, on ? 1 : 0),
        page,   // (what the page draws itself, and where its assets are)
        frame (w, ht, o = {}) {
          if (o.device) M._oo_device(h, o.device)   // (the page's devicePixelRatio: dithered gradients made on its pixels)
          const t0 = performance.now(); const p = M._oo_frame(h, w, ht, ...opts(o)); const t1 = performance.now()
          const length = M._oo_length(), text = taken(p); const t2 = performance.now()
          stats.boundaryBytes = length; stats.boundaryMs = t1 - t0; stats.parseMs = t2 - t1
          return { animating: text[0] === '1', changes: text.slice(1) }
        },
        list (w, ht, o = {}) { return JSON.parse(taken(M._oo_list(h, w, ht, ...opts(o)))) },
        pointerMove: (x, y, t) => !!M._oo_move(h, x, y, t ?? performance.now()),
        pointerDown: (x, y, t) => !!M._oo_down(h, x, y, t ?? performance.now()),
        pointerUp: (x, y, t) => !!M._oo_up(h, x, y, t ?? performance.now()),
        pointerCancel: t => !!M._oo_cancel(h, t ?? performance.now()),
        contextMenu: (x, y, t) => !!M._oo_menu(h, x, y, t ?? performance.now()),
        wheel: (x, y, notches, t) => !!M._oo_wheel(h, x, y, notches, t ?? performance.now()),
        key: (vk, { key = '', code = '', shift = false, ctrl = false, alt = false, meta = false } = {}, t) => withText(key, pk => withText(code, pc => !!M._oo_key(h, vk, pk, pc, shift, ctrl, alt, meta, t ?? performance.now()))),   // (key, code: the KeyboardEvent's; left out, what vk means)
        keyUp: (vk, { key = '', code = '', shift = false, ctrl = false, alt = false, meta = false } = {}, t) => withText(key, pk => withText(code, pc => !!M._oo_key_up(h, vk, pk, pc, shift, ctrl, alt, meta, t ?? performance.now()))),   // (key, code: the KeyboardEvent's; left out, what vk means)
        focusLeft: () => M._oo_focus_left(h),   // (input.md: 1, -1 when Tab took the focus out of the widget, once)
        focusIn: back => !!M._oo_focus_in(h, back),
        focusOut: () => M._oo_focus_out(h),
        character: (unit, t) => !!M._oo_char(h, unit, t ?? performance.now()),
        editCommand: (what, t) => withText(what, p => !!M._oo_edit(h, p, t ?? performance.now())),
        modifiers: (shift, ctrl, alt = false) => M._oo_modifiers(h, shift, ctrl, alt),
        button: button => M._oo_button(h, button),   // (of the press that comes next: ui.button)
        takes: (x, y) => !!M._oo_takes(h, x, y),   // (something other than the root would take a press here)
        patch: patch => withText(JSON.stringify(patch), p => M._oo_patch(h, p)),
        force: states => withText(JSON.stringify(states), p => M._oo_force(h, p)),
        reset: () => M._oo_reset(h),
        fresh: () => M._oo_fresh(h),   // (laid out and written anew, its state kept, an edit, the focus and the selection too: fonts arrived)
        setTokens: tokens => withText(JSON.stringify({ tokens }), p => M._oo_tokens(h, p)),   // (the host's, over the bundle's)
        setThemes: themes => withText(JSON.stringify({ themes }), p => M._oo_tokens(h, p)),   // (["Mode/dark"]: the sets of the bundle's $themes these pick)
        reducedMotion: on => M._oo_reduced_motion(h, on),
        slotFallbacks: on => M._oo_slot_fallbacks(h, on),   // (a host that draws no slots - an authoring tool, a preview: each slot's fallback in its place)
        env: e => withText(JSON.stringify(e), p => M._oo_env(h, p)),   // (expressions.md's env, what the host knows: shape, hover, rotary, dark, themes)
        glide: () => M._oo_glide(h),
        menuChosen: (path, id, t) => withText(path, a => withText(JSON.stringify(id), b => !!M._oo_menu_chosen(h, a, b, t ?? performance.now()))),
        method: (name, args, t) => withText(name, a => withText(JSON.stringify(args ?? null), b => !!M._oo_method(h, a, b, t ?? performance.now()))),
        profile: on => { const r = JSON.parse(get(10)); M._oo_profile(h, on); return r },   // (the last frame's parts and the script's calls since last asked, in ms)
        paste: (text, t) => withText(text, p => !!M._oo_paste(h, p, t ?? performance.now())),
        editingFree: () => !!M._oo_editing_free(h),
        tooltip: () => { const t = get(7); return t ? JSON.parse(t) : null },
        cursor: () => get(8),
        tokens: () => JSON.parse(get(9)),
        animating: () => !!M._oo_animating(h),
        editing: () => !!M._oo_editing(h),
        caret: () => { const c = taken(M._oo_caret(h)); return c ? JSON.parse(c) : null },   // (the edit's, [x, y, w, h] as the last frame placed it)
        hit: (x, y) => taken(M._oo_hit(h, x, y)),
        state: () => JSON.parse(get(0)),
        commands: () => JSON.parse(get(1)),
        accessibility: () => JSON.parse(get(2)),
        boxes: () => JSON.parse(get(3)),
        findAll: key => withText(key,p=>JSON.parse(taken(M._oo_find_all(h,p)))),
        selection: () => JSON.parse(get(13)),   // (over the selectable layers: { anchor, focus }, each { path, layer, offset }; null: none)
        selectionText: () => get(14),   // (what a copy of it gives)
        select: range => withText(JSON.stringify(range ?? null), p => !!M._oo_select(h, p)),   // (as selection() gives it, null clears: false for one that can't be read, why in error(); checked against what is drawn by the next frame)
        drawsMenus: on => M._oo_draws_menus(h, on),   // (on: a part's $menu drawn and answered by the core; off, as at first: a "$menu" command, answered by menuChosen)
        slots: () => JSON.parse(get(11)),   // (the last frame's: { name: [x, y, w, h] } in design units, drawn by the host or not)
        error: () => get(4),
        focusRequest: () => { const t = get(5); return t ? JSON.parse(t) : null },
        diagnostics: () => JSON.parse(get(6)),
        destroy: () => { M._oo_delete(h); release(held); held = null }
      }
    }
  }
}
