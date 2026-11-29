// The record of a build (wasm/sources.mjs): in step with what it was made from, and each way of falling out of step said.
//   node wasm/tests/sources.test.mjs
import assert from 'node:assert/strict'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { drift, writeSources } from '../sources.mjs'

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ooidget-sources-'))
try {
  const root = path.join(dir, 'core'), out = path.join(dir, 'out')
  const file = (p, text) => { fs.mkdirSync(path.dirname(p), { recursive: true }); fs.writeFileSync(p, text); return p }
  const source = file(path.join(root, 'sub', 'a.cpp'), 'one\n'), foreign = file(path.join(dir, 'deps', 'd.h'), 'd')
  const wasm = file(path.join(out, 'x.wasm'), 'built'), record = path.join(out, 'x.sources.json')

  assert.deepEqual(drift(record, root), ['no record of what was built: x.sources.json'])
  writeSources(record, { root, inputs: [source, source, foreign], outputs: [wasm] })
  assert.deepEqual(Object.keys(JSON.parse(fs.readFileSync(record, 'utf8')).inputs), ['sub/a.cpp'], "each of the root's files once, no others")
  assert.deepEqual(drift(record, root), [])
  file(source, 'one\r\n')
  assert.deepEqual(drift(record, root), [], "a checkout's line endings are no difference")
  file(source, 'two\n')
  assert.deepEqual(drift(record, root), ['built from another sub/a.cpp'])
  fs.rmSync(source)
  assert.deepEqual(drift(record, root), ['built from another sub/a.cpp'])
  file(source, 'one\n'); file(wasm, 'rebuilt')
  assert.deepEqual(drift(record, root), ["x.wasm is not the recorded build's"])
  fs.rmSync(wasm)
  assert.deepEqual(drift(record, root), ["x.wasm is not the recorded build's"])
} finally { fs.rmSync(dir, { recursive: true, force: true }) }
console.log('sources: ok')
