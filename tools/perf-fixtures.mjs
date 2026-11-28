// The perf benches' pages, copied into tests/perf as bundles ({ components, modules, styles, tokenFile }, what wasm/Wasm.cpp
// and Bundle.h read): the website's knob and Acid test. Copies, so a bench measures the same page
// until it is copied again on purpose (the sources are never changed by this).
//   node tools/perf-fixtures.mjs [--website <website>]
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const core = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..'), dev = path.resolve(core, '..', '..')
const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const website = path.resolve(arg('website', path.join(core, '..', 'ooidget-website')))
const out = path.join(core, 'tests', 'perf')
const read = file => JSON.parse(fs.readFileSync(file, 'utf8').replace(/^﻿/, ''))

// every .js under a folder, by its path from it without .js: the names the website's pages register them by
const modulesUnder = dir => {
  const found = {}
  const walk = d => { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, e.name); if (e.isDirectory()) walk(p); else if (e.name.endsWith('.js')) found[path.relative(dir, p).replaceAll('\\', '/').slice(0, -3)] = fs.readFileSync(p, 'utf8') } }
  if (fs.existsSync(dir)) walk(dir)
  return found
}
const demo = name => { const b = read(path.join(website, 'demo', `${name}.json`)); return { components: b.components, styles: b.styles ?? {}, modules: modulesUnder(path.join(website, 'demo', name)) } }

fs.mkdirSync(out, { recursive: true })
const pages = { knob: () => demo('knob'), acid: () => demo('acid') }
for (const [name, make] of Object.entries(pages)) {
  const bundle = make(), file = path.join(out, `${name}.bundle.json`)
  fs.writeFileSync(file, JSON.stringify(bundle) + '\n')
  console.log(`${path.relative(core, file)}: ${Object.keys(bundle.components).length} components, ${Object.keys(bundle.modules).length} modules, ${(fs.statSync(file).size / 1024).toFixed(0)} KB`)
}
