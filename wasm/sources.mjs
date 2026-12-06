// What a wasm build was made from, written beside it (ooidget-core.sources.json), so that a copy of the build can be held
// to a checkout without building again: the commit, each file of the core the build read, and the files it wrote, by hash.
import { execFileSync } from 'node:child_process'
import crypto from 'node:crypto'
import fs from 'node:fs'
import path from 'node:path'

// a file's hash: text by its content, a checkout's line endings not a difference
export function hashOf (file) {
  const bytes = fs.readFileSync(file)
  const content = file.endsWith('.wasm') ? bytes : bytes.toString('utf8').replace(/\r\n/g, '\n')
  return crypto.createHash('sha256').update(content).digest('hex')
}

const commitOf = root => {
  try { return execFileSync('git', ['-C', root, 'describe', '--always', '--dirty', '--abbrev=40', '--exclude=*'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], timeout: 30000 }).trim() } catch { return '' }
}

// emscripten: the toolchain's version line; inputs: any files the build read (those outside root, the dependencies' and the toolchain's, are left out); outputs: those it wrote
export function writeSources (file, { root, inputs, outputs, emscripten }) {
  const within = inputs.map(f => path.relative(root, path.resolve(f))).filter(f => !f.startsWith('..') && !path.isAbsolute(f))
  const record = {
    commit: commitOf(root),
    emscripten,   // (em++ --version's first line: the toolchain, which the hashes of the outputs depend on)
    inputs: Object.fromEntries([...new Set(within)].sort().map(f => [f.split(path.sep).join('/'), hashOf(path.join(root, f))])),
    outputs: Object.fromEntries(outputs.map(f => [path.basename(f), hashOf(f)]))
  }
  fs.writeFileSync(file, JSON.stringify(record, null, 1) + '\n')
}

// how a record differs from a checkout at root and the outputs held in dir: a line each, none when they are in step
export function drift (file, root, dir = path.dirname(file)) {
  if (!fs.existsSync(file)) return [`no record of what was built: ${path.basename(file)}`]
  const { inputs, outputs } = JSON.parse(fs.readFileSync(file, 'utf8'))
  const differs = (at, hash) => !fs.existsSync(at) || hashOf(at) !== hash
  return [
    ...Object.entries(inputs).filter(([f, hash]) => differs(path.join(root, f), hash)).map(([f]) => `built from another ${f}`),
    ...Object.entries(outputs).filter(([f, hash]) => differs(path.join(dir, f), hash)).map(([f]) => `${f} is not the recorded build's`)
  ]
}
