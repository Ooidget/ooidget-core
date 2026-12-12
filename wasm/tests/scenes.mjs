// The spec's conformance cases a page can run: the kinds core.mjs's API can ask and answer, each as ConformanceCases.h runs
// it natively. runCase gives '' when the case passes, what differs when it fails, and null when the API cannot tell (a kind
// it has no call for, or a step expecting what it does not give).
//   runCase(api, c)      api: createCore({ moduleUrl, measure: false })

// the suite's subset rule, numbers within `within`
export function matches (e, a, within = 1e-9) {
  if (Array.isArray(e)) return Array.isArray(a) && a.length === e.length && e.every((x, i) => matches(x, a[i], within))
  if (e && typeof e === 'object') return !!a && typeof a === 'object' && !Array.isArray(a) && Object.keys(e).every(k => Object.hasOwn(a, k) && matches(e[k], a[k], within))
  if (typeof e === 'number') return typeof a === 'number' && Math.abs(e - a) < within
  return e === a
}
const drawListWithin = 1e-4, boxesWithin = 3e-5   // (the core lays out in floats)
const differs = (what, got) => `${what} ${JSON.stringify(got)?.slice(0, 400)}`

// a case's token sets, DTCG, the later over the earlier, resolved to the flat tokens a host gives
const tokensOf = (api, sets) => {
  if (!sets) return undefined
  const file = Object.fromEntries(sets.map((set, i) => [i, set]))
  return api.resolveTokens(file, Object.keys(file)).values
}

// a case's widget, set up as its host, handed to f with its size; destroyed after
function withWidget (api, c, f) {
  const w = api.widget({ components: c.components, modules: c.modules, styles: c.styles, tokens: tokensOf(api, c.tokens), root: c.root }, { fill: true })
  try {
    if (c.env) w.env(c.env)
    return f(w, ...c.size)
  } finally { w.destroy() }
}

// a step's inputs at now, in the suite's order: modifiers, pointer, the secondary press, wheel, key, text, patch
function input (w, s, now) {
  if (s.modifiers) w.modifiers(!!s.modifiers.shift, !!s.modifiers.ctrl, !!s.modifiers.alt)
  if (s.down) w.pointerDown(...s.down, now)
  if (s.move) w.pointerMove(...s.move, now)
  if (s.up) w.pointerUp(...s.up, now)
  if (s.context) w.contextMenu(...s.context, now)
  if (s.wheel) w.wheel(...s.wheel, now)
  if (s.key) w.key(s.key.vk || 0, s.key, now)
  if (s.text) for (let i = 0; i < s.text.length; ++i) w.character(s.text.charCodeAt(i), now)   // (each UTF-16 unit in turn)
  if (s.apply) w.patch(s.apply)
}

// the boxes of a root's child and of what is inside it, by the child's index
const kidBoxes = (boxes, index) => Object.entries(boxes).filter(([p]) => p === index || p.startsWith(`${index}.`)).map(([, box]) => box)

// a step's expectations of the widget's children's boxes (laid out afresh), state and absent state members: what differs, or ''
function stateError (w, s, frame) {
  if (s.boxes) {
    frame()
    const boxes = w.boxes()
    for (const [index, expected] of Object.entries(s.boxes)) {
      const got = kidBoxes(boxes, index)
      if (!matches(expected, got, boxesWithin)) return differs(`child ${index} boxes`, got)
    }
  }
  if (s.expect && !matches(s.expect, w.state())) return differs('state', w.state())
  const extra = s.absent?.find(key => Object.hasOwn(w.state(), key))
  return extra === undefined ? '' : `unexpected state member ${extra}`
}

// a step's expectations of what the widget gives out - views, commands, selection, copied text, ops: what differs, or ''
function outputError (w, s, frame, copied) {
  if (s.views) {
    frame()
    for (const [key, expected] of Object.entries(s.views)) {
      const got = w.findAll(key).map(found => found.view)
      if (!matches(expected, got)) return differs(`visible views for ${key}`, got)
    }
  }
  if (s.commands) { const got = w.commands(); if (!matches(s.commands, got)) return differs('commands', got) }
  if (Object.hasOwn(s, 'selection') && !matches(s.selection, w.selection())) return differs('selection', w.selection())
  if (Object.hasOwn(s, 'copied') && s.copied !== copied) return differs('copied', copied)
  if (s.ops) { const got = frame().ops; if (!matches(s.ops, got)) return differs('ops', got) }
  return ''
}

function runScene (api, c) {
  // The page drains queued commands. Only the C++ driver observes state inside onCommand.
  if (c.steps.some(s => Object.hasOwn(s, 'menu') || Object.hasOwn(s, 'commandStates'))) return null
  const clip = api.ports.clipboardSet
  let copied = ''
  api.ports.clipboardSet = text => { copied = text }
  try {
    return withWidget(api, c, (w, W, H) => {
      let now = 0
      const frame = () => w.list(W, H, { zoom: 1, now })
      for (const [i, s] of c.steps.entries()) {
        now += 16
        frame()
        input(w, s, now)
        const error = stateError(w, s, frame) || outputError(w, s, frame, copied)
        if (error) return `step ${i + 1}: ${error}`
        copied = ''
      }
      return ''
    })
  } finally { api.ports.clipboardSet = clip }
}

// a frame; the host's state patch; each input with a frame after it; then the frame held to the case's draw list
function runDrawList (api, c) {
  return withWidget(api, c, (w, W, H) => {
    let now = 0
    const frame = () => w.list(W, H, { zoom: c.zoom ?? 1, scale: c.scale ?? 1, now: now += 16 })
    frame()
    if (c.state) w.patch(c.state)
    for (const s of c.inputs ?? []) { input(w, s, now); frame() }
    const got = frame()
    return matches(c.expect, got, drawListWithin) ? '' : differs('gave', got)
  })
}

function runTokens (api, c) {
  const values = tokensOf(api, c.tokens) ?? {}
  const got = Object.hasOwn(c, 'markup') ? api.tokenMarkup(c.markup, values) : api.applyTokens(c.value, values)
  return matches(c.expect ?? null, got) ? '' : differs('gave', got)
}

// a container and its items as components, their boxes read from the tree the core built: those faded out are not in it
function runFlex (api, c) {
  const components = {}
  const children = c.items.map(({ size, ...entry }, k) => {
    components[k] = { widget: { size, role: 'group', layers: [] } }
    return { ...entry, use: String(k), ...(typeof entry.basis === 'number' ? { basis: String(entry.basis) } : {}) }
  })
  components.root = { widget: { size: c.size, layout: c.layout, children } }
  return withWidget(api, { components, root: 'root', size: c.size }, (w, W, H) => {
    w.list(W, H, { zoom: 1, now: 16 })
    const got = w.accessibility().children?.map(k => k.rect) ?? []
    const shown = c.expect.filter((_, k) => (c.fade?.[k] ?? 1) > 0)
    return matches(shown, got, drawListWithin) ? '' : differs('in the tree', got)
  })
}

const kinds = { scene: runScene, drawlist: runDrawList, tokens: runTokens, flex: runFlex }
export function runCase (api, c) {
  if (!Object.hasOwn(kinds, c.kind)) return null
  try { return kinds[c.kind](api, c) } catch (e) { return `threw ${e.message}` }
}
