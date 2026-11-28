// A plugin (ooidget_plugin.h) built as its own WebAssembly module, the page's form of the same source: its C files with
// plugin/ooidget_plugin_wasm.c, which bridges the contract to the module's imports and exports (wasm/plugins.mjs loads it).
//   node wasm/build-plugin.mjs --out <file.wasm> [--emsdk <dir>] <source.c> [<source.c> ...]
import { execFile } from 'node:child_process'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const here = path.dirname(fileURLToPath(import.meta.url)), core = path.dirname(here), dev = path.dirname(core)

export async function buildPlugin ({ sources, out, emsdk = path.join(dev, 'tools-emsdk'), timeout = 180000 }) {
  const emcc = path.join(path.resolve(emsdk), 'upstream', 'emscripten', 'emcc.exe')
  fs.mkdirSync(path.dirname(out), { recursive: true })
  const args = ['-Oz', '-I', path.join(core, 'plugin'), '-sSTANDALONE_WASM=1', '--no-entry', '-sERROR_ON_UNDEFINED_SYMBOLS=0', '-sALLOW_MEMORY_GROWTH=1',
    ...sources, path.join(core, 'plugin', 'ooidget_plugin_wasm.c'), '-o', out]
  await new Promise((resolve, reject) => execFile(emcc, args, { timeout, maxBuffer: 1 << 24 }, (e, so, se) => e ? reject(new Error(`emcc ${out}\n${se}`)) : resolve(so)))
  return out
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const k = process.argv.indexOf('--out'), e = process.argv.indexOf('--emsdk')
  const skip = new Set([k, k + 1, e, e + 1].filter(i => i > 1))
  const sources = process.argv.slice(2).filter((_, i) => !skip.has(i + 2))
  console.log(await buildPlugin({ sources, out: process.argv[k + 1], ...(e > 1 ? { emsdk: process.argv[e + 1] } : {}) }))
}
