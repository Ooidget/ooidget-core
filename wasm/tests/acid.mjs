// The spec's Acid test (spec/acid) as the page tests run it: its folder packed into a bundle as the site packs an example, the
// score its language tests make, and a picture's verdict - red in a picture check or a tile is a runtime that is wrong.
import fs from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { coreDir } from './helpers.mjs'

export const acidDir = path.join(process.env.OOIDGET_SPEC || path.resolve(coreDir, '..', 'ooidget-spec'), 'acid')
const read = f => fs.readFileSync(path.join(acidDir, f), 'utf8').replace(/^﻿/, '')

/** The folder as a bundle: each name.json a component, styles.json its styles, name.js the module packed beside its component. */
export function acidBundle () {
  if (!fs.existsSync(path.join(acidDir, 'acid.json'))) throw new Error(`no Acid test at ${acidDir} (OOIDGET_SPEC: the spec's folder)`)
  const components = {}; let styles = {}
  for (const f of fs.readdirSync(acidDir).sort()) {
    const name = f.replace(/\.(json|js)$/, '')
    if (f === 'styles.json') styles = JSON.parse(read(f))
    else if (f.endsWith('.json')) components[name] = { ...components[name], ...JSON.parse(read(f)) }
    else if (f.endsWith('.js')) components[name] = { ...components[name], module: read(f) }
  }
  return { spec: '0.1', components, styles }
}

/** What a runtime that behaves as ECMAScript says must score: the language tests run here, by V8. */
export async function acidExpected () {
  const m = await import(pathToFileURL(path.join(acidDir, 'acid.js')).href)
  const r = m.results(), failing = r.map((ok, i) => ok ? null : i + 1).filter(Boolean)
  if (failing.length) throw new Error(`the Acid test's own tests fail on V8 (${failing.join(', ')}): the test is wrong, not a runtime`)
  return { total: r.length, score: `${r.length} / ${r.length}` }
}

// where the picture's checks and tiles are (make.mjs's cell, acid.js's grid)
const CHECKS = 24, TILES = 80   // (the grid's 10 by 8; a place past the last test drawn empty)
export const acidCell = i => [292 + (i % 4) * 56, 76 + Math.floor(i / 4) * 64]
const tile = i => [24 + (i % 10) * 22, 76 + Math.floor(i / 10) * 22]
// (red, or red mixed into the green or the page by antialiasing - a seam: where it is asked, nothing else drawn has a red
// channel over the green's 47 and the page's 18)
const isRed = (px, w, x, y) => px[(y * w + x) * 4] > 64

/** A picture's verdict: its score (from the texts drawn), the red pixels in the checks (each inset 2 units from its edges, where
 *  antialiasing may mix the red under it in), the tiles red at their centre and the line naming failed tests; a check listed
 *  in known (a runtime's known difference) not counted, and in knownGone when it shows no red. */
export function acidVerdict (shot, texts, expected, known = []) {
  const score = texts.map(t => t.trim()).find(t => /^\d+ \/ \d+$/.test(t)) ?? null
  const reds = []; let red = 0; const knownGone = []
  for (let i = 0; i < CHECKS; i++) {
    const [x0, y0] = acidCell(i); let n = 0
    for (let y = y0 + 2; y < y0 + 42; y++) for (let x = x0 + 2; x < x0 + 42; x++) if (isRed(shot.px, shot.w, x, y)) n++
    const listed = known.includes(`check ${i + 1}`)
    if (listed && !n) knownGone.push(`check ${i + 1}`)
    if (n && !listed) { reds.push(`check ${i + 1}: ${n}`); red += n }
  }
  for (let i = 0; i < TILES; i++) {
    const [x, y] = tile(i)
    if (isRed(shot.px, shot.w, x + 9, y + 9)) { reds.push(`tile ${i + 1}`); red++ }
  }
  let named = 0   // (the line naming the failed tests, in red)
  for (let y = 480; y < 500; y++) for (let x = 24; x < 536; x++) if (isRed(shot.px, shot.w, x, y)) named++
  if (named) { reds.push(`the failed tests' names: ${named}`); red += named }
  const why = [score !== expected.score && `score ${score ?? '(none drawn)'}, not ${expected.score}`, red && `red shows: ${reds.join(', ')}`].filter(Boolean).join('; ')
  return { score, red, reds, knownGone, passes: !why, why }
}
