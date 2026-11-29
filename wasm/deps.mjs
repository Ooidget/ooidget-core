// What wasm/build.mjs rebuilds: each object's make rule as the compiler wrote it (-MMD -MF <object>.d), every file the compile read.
import fs from 'node:fs'

// The prerequisites of a make rule: continued lines joined, the target before the first colon that ends a word (not a drive's),
// split on unescaped whitespace; "\ " is a space, "$$" a dollar.
export function parseDepfile (text) {
  const rule = text.replace(/\\\r?\n/g, ' '), colon = rule.search(/:(\s|$)/)
  return (rule.slice(colon + 1).match(/(?:\\.|[^\s\\])+/g) || []).map(p => p.replace(/\\([ #])/g, '$1').replaceAll('$$', '$'))
}

// Stale: no object, no rule for it, or anything it was made from missing or changed since. The object's time is when its
// compile started (build.mjs), so an edit during the compile counts; a file's change time too, so one put back with its old
// modification time counts.
export function staleObject (object, depfile) {
  if (!fs.existsSync(object) || !fs.existsSync(depfile)) return true
  const made = fs.statSync(object).mtimeMs
  const changed = p => { const { mtimeMs, ctimeMs } = fs.statSync(p); return Math.max(mtimeMs, ctimeMs) }
  return parseDepfile(fs.readFileSync(depfile, 'utf8')).some(p => !fs.existsSync(p) || changed(p) > made)
}
