// The interface a component declares, on the core: what it says of itself, its props checked (JSON Schema 2020-12's keywords, as the
// core's set), the tests it carries run on a widget off the page. describe(bundle, name); schemaErrors(schema, value); runTests(core, bundle, name)
import { vkOf } from './core.mjs'

// the host's call of a method (interface.md): arguments that do not fit fail without effect
export function callMethod (w, component, method, args = null) {
  const m = component?.interface?.methods?.[method]
  if (!m) throw new Error(`ooidget: no method ${method}`)
  if (m.params) { const errors = schemaErrors(m.params, args); if (errors.length) throw new Error(errors.join('; ')) }
  if (!w.method(method, args)) throw new Error(`ooidget: method ${method} has no fn, source or handler`)
}
// a host's patch checked against the props: the errors, or null when set. A member whose name begins with "#" is the
// runtime's own (its children's state, given back): no prop, and not checked
export function setChecked (w, component, patch) {
  const declared = Object.fromEntries(Object.entries(patch ?? {}).filter(([name]) => !name.startsWith('#')))
  const props = component?.interface?.props, errors = typeOf(props) === 'object' ? schemaErrors({ type: 'object', properties: props, additionalProperties: false }, declared) : []
  if (errors.length) return errors
  w.patch(patch); return null
}

const typeOf = v => v === null ? 'null' : Array.isArray(v) ? 'array' : typeof v === 'object' ? 'object' : typeof v
const isType = (v, t) => t === 'integer' ? Number.isInteger(v) : typeOf(v) === t

export function schemaErrors (schema, value, at = '') {
  const out = [], here = at || '/', fail = what => out.push(`${here}: ${what}`)
  // (a false schema takes nothing; true, or what is no schema, says nothing)
  if (schema === false) fail('nothing is allowed here')
  if (typeOf(schema) !== 'object') return out
  const s = schema
  if (s.type != null) {
    const types = [].concat(s.type)
    if (!types.some(t => isType(value, t))) { fail(`${typeOf(value)} is not of type ${types.join(' or ')}`); return out }
  }
  if (Array.isArray(s.enum) && !s.enum.some(e => JSON.stringify(e) === JSON.stringify(value))) fail(`${JSON.stringify(value)} is not one of ${JSON.stringify(s.enum)}`)
  if ('const' in s && JSON.stringify(s.const) !== JSON.stringify(value)) fail(`${JSON.stringify(value)} is not ${JSON.stringify(s.const)}`)
  if (typeof value === 'number') {
    if (s.minimum != null && value < s.minimum) fail(`${value} is below the minimum ${s.minimum}`)
    if (s.maximum != null && value > s.maximum) fail(`${value} is above the maximum ${s.maximum}`)
    if (s.exclusiveMinimum != null && value <= s.exclusiveMinimum) fail(`${value} is not above ${s.exclusiveMinimum}`)
    if (s.exclusiveMaximum != null && value >= s.exclusiveMaximum) fail(`${value} is not below ${s.exclusiveMaximum}`)
    if (s.multipleOf > 0 && Math.abs(Math.round(value / s.multipleOf) * s.multipleOf - value) > 1e-9) fail(`${value} is not a multiple of ${s.multipleOf}`)
  }
  if (typeof value === 'string') {
    const n = [...value].length
    if (s.minLength != null && n < s.minLength) fail(`shorter than ${s.minLength} characters`)
    if (s.maxLength != null && n > s.maxLength) fail(`longer than ${s.maxLength} characters`)
  }
  if (Array.isArray(value)) {
    if (s.minItems != null && value.length < s.minItems) fail(`fewer than ${s.minItems} items`)
    if (s.maxItems != null && value.length > s.maxItems) fail(`more than ${s.maxItems} items`)
    if (s.items != null) value.forEach((x, i) => out.push(...schemaErrors(s.items, x, `${at}/${i}`)))
  }
  if (typeOf(value) === 'object') {
    for (const k of Array.isArray(s.required) ? s.required : []) if (!Object.hasOwn(value, k)) out.push(`${at}/${k}: required`)
    for (const [k, x] of Object.entries(value)) {
      // (the schema's own names alone: every object has a "toString")
      if (s.properties && Object.hasOwn(s.properties, k)) out.push(...schemaErrors(s.properties[k], x, `${at}/${k}`))
      else if (s.additionalProperties === false) out.push(`${at}/${k}: not a declared property`)
      else if (s.additionalProperties && typeof s.additionalProperties === 'object') out.push(...schemaErrors(s.additionalProperties, x, `${at}/${k}`))
    }
  }
  return out
}

export function describe (bundle, name) {
  const c = (bundle.components || {})[name]; if (!c) return null
  const i = c.interface || {}, state = c.widget?.state || {}, props = {}
  for (const [k, p] of Object.entries(i.props || {})) props[k] = k in state && !('default' in p) ? { ...p, default: state[k] } : p
  return { name, about: c.about ?? null, props, events: i.events || {}, methods: i.methods || {}, tests: (c.tests || []).length }
}

// does `a` hold everything `e` names? (the conformance suite's comparison)
const holds = (e, a) => {
  if (e && typeof e === 'object' && !Array.isArray(e)) return a != null && typeof a === 'object' && Object.keys(e).every(k => holds(e[k], a[k]))
  if (Array.isArray(e)) return Array.isArray(a) && e.length === a.length && e.every((x, i) => holds(x, a[i]))
  if (typeof e === 'number') return typeof a === 'number' && Math.abs(e - a) < 1e-9
  return e === a
}

function runTest (core, bundle, name, t) {
  const w = core.widget({ ...bundle, root: name }), size = t.size || bundle.components[name].widget.size || [100, 100]
  let now = 0; const tick = () => { now += 16; w.frame(size[0], size[1], { zoom: 1, now }); return now }
  try {
    if (t.state) w.patch(t.state)
    tick()
    for (const [i, step] of (t.steps || []).entries()) {
      if (step.set) { const errors = setChecked(w, bundle.components[name], step.set); if (errors) throw new Error(`step ${i}: set: ${errors.join('; ')}`); tick() }
      if (step.apply) { w.patch(step.apply); tick() }
      if (step.call) { try { callMethod(w, bundle.components[name], step.call[0], step.call[1] ?? null) } catch (e) { throw new Error(`step ${i}: call ${step.call[0]}: ${e.message}`) } tick() }
      if (step.down) { w.pointerMove(...step.down, tick()); w.pointerDown(...step.down, tick()) }
      if (step.move) w.pointerMove(...step.move, tick())
      if (step.up) w.pointerUp(...step.up, tick())
      if (step.click) { w.pointerMove(...step.click, tick()); w.pointerDown(...step.click, tick()); w.pointerUp(...step.click, tick()) }
      if (step.wheel) w.wheel(step.wheel[0], step.wheel[1], step.wheel[2], tick())
      if (step.key) { const k = step.key; w.key(vkOf(k.key), { key: k.key, code: k.code, shift: !!k.shiftKey, ctrl: !!k.ctrlKey, alt: !!k.altKey, meta: !!k.metaKey }, tick()) }
      if (step.cancel) w.pointerCancel(tick())
      if (step.keyUp) { const k = step.keyUp; w.keyUp(vkOf(k.key), { key: k.key, code: k.code, shift: !!k.shiftKey, ctrl: !!k.ctrlKey, alt: !!k.altKey, meta: !!k.metaKey }, tick()) }
      tick()
      const state = w.state(), commands = w.commands()
      if (step.expect && !holds(step.expect, state)) throw new Error(`step ${i}: state is ${JSON.stringify(state)}`)
      if (step.commands && !holds(step.commands, commands)) throw new Error(`step ${i}: commands were ${JSON.stringify(commands)}`)
    }
  } finally { w.destroy() }
}

export function runTests (core, bundle, name) {
  const tests = bundle.components?.[name]?.tests || []; let passed = 0; const failed = []
  tests.forEach((t, i) => { try { runTest(core, bundle, name, t); passed++ } catch (e) { failed.push({ name: t.name || `test ${i + 1}`, error: e.message }) } })
  return { passed, failed }
}
