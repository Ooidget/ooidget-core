// The headless core and QuickJS as WebAssembly, by emcc alone (no make or ninja needed): objects kept by flags and
// time, two compiles at once. Sources: Core.cpp and what it needs, QuickJS and nlohmann/json at the tags CMakeLists.txt pins.
//   node wasm/build.mjs [--variant os-lto|os|o2-lto|o2] [--target core|conformance] [--names] [--extra "<flags>"] [--tag <name>] [--build <dir>] [--emsdk <dir>] [--native <dir>]
// emscripten: --emsdk, else tools-emsdk beside the checkout, else the system's (emsdk.mjs).
// QuickJS and nlohmann/json: <build>/deps, else those of the native build given by --native (its _deps, the tags CMakeLists.txt pins).
// Writes <build>/<variant>/ooidget-core.{js,wasm} and what they were made from (ooidget-core.sources.json, sources.mjs), stripped as shipped; with --names also <variant>/names/, the same with its function
// names, what size.mjs splits by origin (a third of the file: never shipped). A variant's objects stay for the next run.
import { execFile } from 'node:child_process'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { parseDepfile, staleObject } from './deps.mjs'
import { emTool } from './emsdk.mjs'
import { prepareQuickjs } from './quickjs-atom-patch.mjs'
import { writeSources } from './sources.mjs'

const here = path.dirname(fileURLToPath(import.meta.url)), core = path.dirname(here), dev = path.dirname(core)
const arg = (name, fallback) => { const k = process.argv.indexOf(`--${name}`); return k < 0 ? fallback : process.argv[k + 1] }
const variant = arg('variant', 'os-lto'), target = arg('target', 'core')
const build = path.resolve(arg('build', path.join(dev, 'build-core-wasm')))
const native = arg('native') && path.join(path.resolve(arg('native')), '_deps'), own = path.join(build, 'deps')
const [quickjs, jsonDir, harfbuzz] = fs.existsSync(path.join(own, 'quickjs')) || !native ? [path.join(own, 'quickjs'), path.join(own, 'json'), path.join(own, 'harfbuzz')] : [path.join(native, 'quickjs-src'), path.join(native, 'nlohmann_json-src'), path.join(native, 'harfbuzz-src')]
const tag = arg('tag', variant), extra = arg('extra', '')   // (--extra: more compiler flags for an experiment, kept apart by --tag)
const out = path.join(build, tag)
const patchedQuickjs = prepareQuickjs(path.join(quickjs, 'quickjs.c'), path.join(out, 'quickjs-patched', 'quickjs.c'))

// (-Oz for our C++ and -fno-rtti, which nothing here uses: 1640 KB down to 1343, no slower in the benchmark. QuickJS stays -Os: at -Oz its
// frames leave the engine's own stack, not the 512 KB limit it checks, to overflow first on deep recursion, a trap instead of an error)
const levels = { 'os-lto': ['-Oz', '-flto'], os: ['-Oz'], 'o2-lto': ['-O2', '-flto'], o2: ['-O2'] }
if (!levels[variant]) throw new Error(`no variant ${variant}`)
// (a variant's own folder holds that variant as shipped: what a package copies)
if (Object.hasOwn(levels, tag) && (tag !== variant || extra)) throw new Error(`${tag}/ is the plain ${tag} build's: give this one another --tag`)
const level = [...levels[variant], ...(extra ? extra.split(' ') : [])]
const sources = {
  cxx: ['Core.cpp', 'ContextMenu.cpp', 'Decorate.cpp', 'EditWrap.cpp', 'TextLayout.cpp', 'Extensions.cpp', 'Layout.cpp', 'Arrange.cpp', 'OoidgetExpr.cpp', 'Motion.cpp', 'SvgWrite.cpp', 'WidgetScript.cpp', 'ModuleCalls.cpp', 'GlyphInk.cpp', 'plugin/Plugins.cpp'].map(f => path.join(core, f)),
  hb: [path.join(harfbuzz, 'src', 'harfbuzz.cc')],   // (HarfBuzz, as CMakeLists.txt builds it: a glyph's ink from its outlines)
  qjs: [...['dtoa.c', 'libregexp.c', 'libunicode.c'].map(f => path.join(quickjs, f)), patchedQuickjs]
}
const main = target === 'conformance' ? [path.join(here, 'Conformance.cpp')] : [path.join(here, 'Wasm.cpp')]
const includes = [core, path.join(core, 'plugin'), path.join(jsonDir, 'single_include'), quickjs, path.join(harfbuzz, 'src')].flatMap(i => ['-I', i])
const cxxFlags = [...level, '-std=c++20', '-fno-rtti', '-fwasm-exceptions', '-DNOMINMAX', '-DUNICODE', '-D_UNICODE', ...includes]
const hbFlags = [...level, '-std=c++17', '-fno-rtti', '-fno-exceptions', '-DHB_NO_MT', ...includes]   // (one thread on the page; HarfBuzz uses no exceptions)
// (QuickJS without its assertions, as a native release builds it: one that fails after a call ran out of memory - a leak
// of its own - would end the whole module, every widget with it)
const cFlags = [...level, '-Os', '-fwasm-exceptions', '-D_GNU_SOURCE', '-DNDEBUG', '-w', ...includes]
const run = (tool, args) => new Promise((resolve, reject) => execFile(emTool(tool, arg('emsdk')), args, { maxBuffer: 1 << 26 }, (e, so, se) => e ? reject(new Error(`${tool} ${args.at(-1)}\n${se}`)) : resolve(so)))

async function pool (jobs, width = 2) {   // (the brief's -j2)
  let next = 0
  await Promise.all(Array.from({ length: width }, async () => { while (next < jobs.length) await jobs[next++]() }))
}

// (the Emscripten that builds this: wasm/EMSCRIPTEN_VERSION is the one last checked - another is let through with a warning, its output recorded as built)
const emscripten = (await run('em++', ['--version'])).split('\n')[0].trim()
const pinned = fs.readFileSync(path.join(here, 'EMSCRIPTEN_VERSION'), 'utf8').trim()
if (emscripten.match(/\) (\d+\.\d+\.\d+)/)?.[1] !== pinned) console.warn(`warning: Emscripten ${pinned} is the pinned version (wasm/EMSCRIPTEN_VERSION); this is: ${emscripten}`)

fs.mkdirSync(path.join(out, 'obj'), { recursive: true })
const stamp = path.join(out, 'obj', 'flags.txt'), flags = JSON.stringify([cxxFlags, cFlags, hbFlags])   // (other flags than the objects were made with: all stale)
if (!fs.existsSync(stamp) || fs.readFileSync(stamp, 'utf8') !== flags) { for (const o of fs.readdirSync(path.join(out, 'obj'))) fs.rmSync(path.join(out, 'obj', o)); fs.writeFileSync(stamp, flags) }
const objectOf = src => path.join(out, 'obj', `${path.basename(path.dirname(src))}-${path.basename(src)}.o`)
const units = [...sources.cxx.map(src => ({ src, flags: cxxFlags })), ...sources.hb.map(src => ({ src, flags: hbFlags })), ...main.map(src => ({ src, flags: cxxFlags })), ...sources.qjs.map(src => ({ src, flags: cFlags }))]
// (each compile writes the headers it read beside its object - tests/ConformanceCases.h, kit/*.inc - for the next run's check)
const stale = units.filter(u => staleObject(objectOf(u.src), `${objectOf(u.src)}.d`))
async function compile ({ src, flags }) {
  console.log(`compile ${path.basename(src)}`)
  const object = objectOf(src), started = new Date()
  await run(src.endsWith('.c') ? 'emcc' : 'em++', [...flags, '-MMD', '-MF', `${object}.d`, '-c', '-o', object, src])
  fs.utimesSync(object, started, started)   // (what staleObject measures changes against)
}
await pool(stale.map(u => () => compile(u)))

const name = target === 'conformance' ? 'conformance' : 'ooidget-core'
const link = [...level, '-fwasm-exceptions', '-sMODULARIZE=1', '-sEXPORT_ES6=1', '-sENVIRONMENT=web,node', '-sFILESYSTEM=0', '-sALLOW_MEMORY_GROWTH=1',
  '-sINITIAL_MEMORY=4MB', '-sSTACK_SIZE=2MB', '-sALLOW_TABLE_GROWTH=1', '-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU32,HEAPF32,addFunction,removeFunction,wasmTable,UTF8ToString', '-sEXPORTED_FUNCTIONS=_malloc,_free', '-sDEFAULT_LIBRARY_FUNCS_TO_INCLUDE=$UTF8ToString,$stringToNewUTF8', '-sINCOMING_MODULE_JS_API=ooidgetPorts,locateFile,wasmBinary',
  ...units.map(u => objectOf(u.src))]
await run('em++', [...link, '-o', path.join(out, `${name}.js`)])
console.log(`linked ${path.join(out, `${name}.js`)}`)
// (the core's own files: those each compile read, and what else shapes the build - this script and QuickJS's patch)
const read = units.flatMap(u => parseDepfile(fs.readFileSync(`${objectOf(u.src)}.d`, 'utf8')))
const shaping = [path.join(here, 'build.mjs'), path.join(here, 'quickjs-atom-patch.mjs'), path.join(core, 'quickjs-atom-patch.json'), path.join(core, 'CMakeLists.txt')]   // (the last pins the dependencies' versions)
writeSources(path.join(out, `${name}.sources.json`), { root: core, emscripten, inputs: [...read, ...shaping], outputs: ['js', 'wasm'].map(ext => path.join(out, `${name}.${ext}`)) })
if (process.argv.includes('--names')) {
  fs.mkdirSync(path.join(out, 'names'), { recursive: true })
  await run('em++', [...link, '--profiling-funcs', '-o', path.join(out, 'names', `${name}.js`)])
}
