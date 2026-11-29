// wasm/build.mjs's rebuild check (wasm/deps.mjs): an object is stale when it, or the dependency file the compiler wrote beside it, is
// missing, or when any file the compiler read for it - the source and every header it included, wherever it lives - is newer.
//   node wasm/tests/deps.test.mjs
import assert from 'node:assert/strict'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { parseDepfile, staleObject } from '../deps.mjs'

// the compiler's make rule: the target, then its prerequisites over continued lines; a drive's colon is no separator, "\ " a space
assert.deepEqual(parseDepfile('C:/b/obj/wasm-Conformance.cpp.o: C:/core/wasm/Conformance.cpp \\\n  C:/core/Core.h C:/core/tests/ConformanceCases.h \\\n  C:/my\\ dir/x.h\n'),
  ['C:/core/wasm/Conformance.cpp', 'C:/core/Core.h', 'C:/core/tests/ConformanceCases.h', 'C:/my dir/x.h'])
assert.deepEqual(parseDepfile('C:\\b\\o.o: C:\\core\\wasm\\Conformance.cpp \\\n  C:\\core\\tests\\ConformanceCases.h\n'), ['C:\\core\\wasm\\Conformance.cpp', 'C:\\core\\tests\\ConformanceCases.h'], 'Windows separators, as emcc writes them')
assert.deepEqual(parseDepfile('o.o: a.cpp\r\n'), ['a.cpp'])
assert.deepEqual(parseDepfile('o.o: a.cpp \\\r\n b.h $$x.h\n'), ['a.cpp', 'b.h', '$x.h'])
assert.deepEqual(parseDepfile('o.o:\n'), [])

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ooidget-deps-'))
try {
  const file = (name, text, seconds) => { const p = path.join(dir, name); fs.mkdirSync(path.dirname(p), { recursive: true }); fs.writeFileSync(p, text); fs.utimesSync(p, seconds, seconds); return p }
  // (times ahead of the clock, so that each file's change time, which is now, never counts)
  const at = seconds => Math.floor(Date.now() / 1000) + 1000 + seconds
  const src = file('Conformance.cpp', '#include "tests/ConformanceCases.h"', at(100)), header = file('tests/ConformanceCases.h', '', at(100))
  const obj = file('obj/Conformance.o', '', at(200)), dep = `${obj}.d`
  const rule = deps => `${obj.replaceAll('\\', '/')}: ${deps.map(d => d.replaceAll('\\', '/').replaceAll(' ', '\\ ')).join(' \\\n  ')}\n`

  assert.equal(staleObject(obj, dep), true, 'no dependency file: stale (made before the compiler wrote one)')
  fs.writeFileSync(dep, rule([src, header])); fs.utimesSync(dep, at(200), at(200))
  assert.equal(staleObject(obj, dep), false, 'everything it read older: current')
  fs.utimesSync(header, at(300), at(300))
  assert.equal(staleObject(obj, dep), true, 'a header in another folder changed: stale')
  fs.utimesSync(header, at(100), at(100)); fs.utimesSync(src, at(300), at(300))
  assert.equal(staleObject(obj, dep), true, 'the source changed: stale')
  fs.utimesSync(obj, 200, 200); fs.utimesSync(src, 100, 100)
  assert.equal(staleObject(obj, dep), true, 'changed since the object, its modification time put back: stale')
  fs.utimesSync(obj, at(200), at(200)); fs.utimesSync(src, at(100), at(100)); fs.rmSync(header)
  assert.equal(staleObject(obj, dep), true, 'a header it read is gone: stale')
  fs.rmSync(obj)
  assert.equal(staleObject(obj, dep), true, 'no object: stale')
} finally { fs.rmSync(dir, { recursive: true, force: true }) }
console.log('deps: ok')
