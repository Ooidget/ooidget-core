// Every oo_* function the docs name exists in include/ooidget.h (the C API), and every relative link in the docs resolves,
// so a renamed call or a moved page cannot leave a stale one.   node --test tools/*.test.mjs
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const pages = ['README.md', 'CONTRIBUTING.md', 'CHANGELOG.md', 'SECURITY.md', 'examples/embed/README.md', ...fs.readdirSync(path.join(root, 'docs')).filter(f => f.endsWith('.md')).map(f => `docs/${f}`)].filter(f => fs.existsSync(path.join(root, f)))
const read = page => fs.readFileSync(path.join(root, page), 'utf8')
// functions of other repositories' headers that the docs mention (ooidget-native's app host, ooidget_app.h)
const elsewhere = new Set(['oo_snapshot_png_input'])

test('the oo_* calls the docs name are in include/ooidget.h', () => {
  const header = new Set(read('include/ooidget.h').match(/\boo_[a-z0-9_]+/g))
  const missing = pages.flatMap(page => [...new Set(read(page).match(/\boo_[a-z0-9_]+/g) ?? [])].filter(n => !header.has(n) && !elsewhere.has(n)).map(n => `${page}: ${n}`))
  assert.deepEqual(missing, [])
})

test('every relative link in the docs resolves', () => {
  const broken = pages.flatMap(page => [...read(page).matchAll(/\]\(([^)#\s]+)(?:#[^)]*)?\)/g)].map(m => m[1])
    .filter(target => !/^[a-z]+:/i.test(target) && !fs.existsSync(path.resolve(root, path.dirname(page), target)))
    .map(target => `${page}: ${target}`))
  assert.deepEqual(broken, [])
})
