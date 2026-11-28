// What a build weighs: raw, gzip and brotli (at their highest), and its code split by where it comes from, read from the wasm's
// names/ build's function names (build.mjs --names) and, for QuickJS's C functions, from its objects' symbols.
//   node wasm/size.mjs <build>/<variant> [<another variant's folder> ...]
import { execFileSync } from 'node:child_process'
import fs from 'node:fs'
import path from 'node:path'
import zlib from 'node:zlib'

const emnm = process.env.EMNM || path.resolve(import.meta.dirname, '..', '..', 'tools-emsdk', 'upstream', 'emscripten', 'emnm.exe')
const kb = n => (n / 1024).toFixed(0).padStart(6)
const gz = b => zlib.gzipSync(b, { level: 9 }).length
const br = b => zlib.brotliCompressSync(b, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11, [zlib.constants.BROTLI_PARAM_LGWIN]: 24 } }).length

function sections (wasm) {
  let i = 8; const leb = () => { let v = 0, s = 0, b; do { b = wasm[i++]; v += (b & 127) * 2 ** s; s += 7 } while (b & 128); return v }
  const out = []
  while (i < wasm.length) {
    const id = wasm[i++], size = leb(), start = i; let name = null
    if (id === 0) { const n = leb(); name = wasm.toString('utf8', i, i + n); i += n }
    out.push({ id, name, start: i, end: start + size, size }); i = start + size
  }
  return { out, read: (at, f) => { i = at; return f(leb, () => i, v => { i = v }) } }
}
function functionSizes (wasm) {
  const { out, read } = sections(wasm), code = out.find(s => s.id === 10), imports = out.find(s => s.id === 2), names = out.find(s => s.name === 'name')
  let imported = 0
  if (imports) read(imports.start, (leb, at, go) => { const n = leb(); for (let k = 0; k < n; ++k) { for (let t = 0; t < 2; ++t) { const l = leb(); go(at() + l) } const kind = wasm[at()]; go(at() + 1); if (kind === 0) { leb(); imported++ } else if (kind === 1) { go(at() + 1); const f = wasm[at()]; go(at() + 1); leb(); if (f & 1) leb() } else if (kind === 2) { const f = wasm[at()]; go(at() + 1); leb(); if (f & 1) leb() } else if (kind === 3) { go(at() + 2) } else if (kind === 4) { go(at() + 1); leb() } } })
  const sizes = []
  read(code.start, (leb, at, go) => { const n = leb(); for (let k = 0; k < n; ++k) { const s = leb(); sizes.push(s); go(at() + s) } })
  const nameOf = new Map()
  if (names) read(names.start, (leb, at, go) => { while (at() < names.end) { const id = wasm[at()]; go(at() + 1); const size = leb(), end = at() + size; if (id === 1) { const n = leb(); for (let k = 0; k < n; ++k) { const idx = leb(), l = leb(); nameOf.set(idx, wasm.toString('utf8', at(), at() + l)); go(at() + l) } } go(end) } })
  return { sizes: sizes.map((s, k) => [nameOf.get(k + imported) || '', s]), sections: out }
}
function quickjsNames (dir) {
  const names = new Set()
  for (const f of fs.readdirSync(path.join(dir, 'obj')).filter(f => /^quickjs-.*\.c\.o$/.test(f))) {
    let text = ''
    try { text = execFileSync(emnm, [path.join(dir, 'obj', f)], { encoding: 'utf8', maxBuffer: 1 << 26 }) } catch (e) { continue }
    for (const line of text.split('\n')) { const m = line.match(/ [TtDdBbRr] (\S+)/); if (m) names.add(m[1]) }
  }
  return names
}
for (const dir of process.argv.slice(2)) {
  const file = path.join(dir, 'ooidget-core.wasm'), wasm = fs.readFileSync(file), js = fs.readFileSync(path.join(dir, 'ooidget-core.js'))
  console.log(`${path.basename(dir)}: wasm ${wasm.length} bytes, ${kb(wasm.length)} KB raw, ${kb(gz(wasm))} gzip, ${kb(br(wasm))} brotli; glue js ${kb(js.length)} raw, ${kb(gz(js))} gzip, ${kb(br(js))} brotli`)
  const named = path.join(dir, 'names', 'ooidget-core.wasm')
  if (!fs.existsSync(named)) { console.log('  (no names/ build: no split)'); continue }
  const { sizes, sections: secs } = functionSizes(fs.readFileSync(named))
  const qjs = quickjsNames(dir), buckets = { 'JSON (nlohmann)': 0, 'QuickJS': 0, 'core (ooidget)': 0, 'C++ and C library, bindings': 0 }
  for (const [n, s] of sizes) {
    if (/nlohmann/.test(n)) buckets['JSON (nlohmann)'] += s
    else if (qjs.has(n) || /^(JS_|js_|lre_|unicode_|libregexp|libunicode|cr_|string_buffer)/.test(n)) buckets.QuickJS += s
    else if (/ooidget/.test(n)) buckets['core (ooidget)'] += s
    else buckets['C++ and C library, bindings'] += s
  }
  const data = secs.filter(s => s.id === 11).reduce((a, s) => a + s.size, 0)
  console.log(`  code by origin, raw: ${Object.entries(buckets).map(([k, v]) => `${k} ${kb(v).trim()} KB`).join('; ')}; data ${kb(data).trim()} KB`)
}
