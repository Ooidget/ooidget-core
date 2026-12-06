// Every component of a bundle mounted on wasm and on another runtime, at rest, hovered and pressed (each settled). The bundle is the authoring tool's /ui.json, read from a file or from the port an authoring tool serves it on; without one, nothing is run.
//   OOIDGET_UI_FILE=ui.json | OOIDGET_UI_PORT=7395 node wasm/tests/mount.test.mjs [--runtime web|editor] [--only a,b] [--variant os-lto]
//   --runtime: web (@ooidget/web) or editor (the runtime the authoring tool serves, from OOIDGET_EDITOR_RUNTIME or ooidget-web). @ooidget/web runs this
//   core (its src/core, copied from this tree and its wasm build): the same SVG in the same browser, so against it every state must be
//   identical - a difference is a stale copy, nothing to list. Against editor: within the spec's rendering tolerance, its differences listed
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { compare, here, serve, startChrome, summary } from './helpers.mjs'

const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const read = async () => {
  if (process.env.OOIDGET_UI_FILE) return fs.readFileSync(process.env.OOIDGET_UI_FILE, 'utf8')
  if (process.env.OOIDGET_UI_PORT) return (await fetch(`http://127.0.0.1:${process.env.OOIDGET_UI_PORT}/ui.json`)).text()
  return null
}
const text = await read()
if (!text) { console.log('mount: no bundle (OOIDGET_UI_FILE or OOIDGET_UI_PORT): skipped'); process.exit(0) }
const ui = JSON.parse(text.replace(/^﻿/, ''))
const runtime = arg('runtime', 'web'), only = arg('only', '')?.split(',').filter(Boolean)
const site = await serve(process.env.OOIDGET_EDITOR_RUNTIME ? { '/editor-runtime/': process.env.OOIDGET_EDITOR_RUNTIME } : {}), chrome = await startChrome()
const settle = () => chrome.evaluate('new Promise(r => setTimeout(r, 400)).then(() => rafs(2))')
// (what a runtime drew: painted afresh - Chrome repaints what changed on top of its last paint, so a stroke's edge differs by how the DOM was changed, not by what it holds)
const shot = async (w, h) => { await chrome.evaluate("(() => { const s = document.querySelector('#stage svg'); s.style.display = 'none'; s.getBoundingClientRect(); s.style.display = 'block' })(); rafs(3)"); return chrome.shot(w, h) }
const mouse = (type, x, y, down) => chrome.send('Input.dispatchMouseEvent', { type, x, y, button: down ? 'left' : 'none', buttons: down ? 1 : 0, clickCount: down ? 1 : 0 })
const bundle = { components: ui.components, styles: ui.styles || {} }
const exact = runtime === 'web'   // (the same core drawing the same SVG: identical)
const known = exact ? {} : JSON.parse(fs.readFileSync(path.join(here, 'mount.known.json'), 'utf8'))[runtime] || {}   // (what differs today, each with its reason: a ratchet, as the conformance suite has)
const failing = [], stale = []; let identical = 0, run = 0

try {
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=${arg('variant', 'os-lto')}`)
  for (const [name, def] of Object.entries(ui.components)) {
    if (only?.length && !only.includes(name)) continue
    if (!def.widget?.size) continue   // (abstract: a base to inherit)
    const [w, h] = def.widget.size.map(v => Math.max(1, Math.ceil(v))), x = w / 2, y = h / 2, shots = {}
    for (const r of ['wasm', runtime]) {
      await chrome.evaluate(`show(${JSON.stringify({ runtime: r, bundle, name, w, h })})`); await settle()
      shots[r] = { rest: await shot(w, h) }
      await mouse('mouseMoved', x, y, false); await settle(); shots[r].hover = await shot(w, h)
      await mouse('mousePressed', x, y, true); await settle(); shots[r].press = await shot(w, h)
      await mouse('mouseReleased', x, y, false); await mouse('mouseMoved', -50, -50, false)
    }
    run++
    for (const state of ['rest', 'hover', 'press']) {
      const c = compare(shots.wasm[state], shots[runtime][state])
      if (c.identical) identical++; else console.log(`${name} ${state}: ${summary(c)}`)
      const id = `${name} ${state}`
      if (exact ? !c.identical : !c.passes && !known[id]) failing.push(id)
      if (!exact && c.passes && known[id]) stale.push(id)
    }
  }
  const listed = Object.keys(known).filter(id => !only?.length || only.includes(id.split(' ')[0])).length - stale.length
  console.log(`mount: ${run} components against ${runtime}; ${identical} of ${run * 3} states identical; ${listed} on the ratchet; ${failing.length} outside the spec and not listed; ${stale.length} listed but within it`)
  assert.equal(failing.length, 0, `outside the spec: ${failing.join(', ')}`)
  assert.equal(stale.length, 0, `listed but within the spec, to be taken off mount.known.json: ${stale.join(', ')}`)
} finally { await chrome.close(); await site.close() }
