// What wasm/build.mjs rebuilds: each object's make rule as the compiler wrote it (-MMD -MF <object>.d), every file the compile read.
import fs from 'node:fs'

// The prerequisites of a make rule: continued lines joined, the target before the first colon that ends a word (not a drive's),
// split on unescaped whitespace; "\ " is a space, "$$" a dollar.
export function parseDepfile (text) {
  const rule = text.replace(/\\\r?\n/g, ' '), colon = rule.search(/:(\s|$)/)
  return (rule.slice(colon + 1).match(/(?:\\.|[^\s\\])+/g) || []).map(p => p.replace(/\\([ #])/g, '$1').replaceAll('$$', '$'))
}

// Stale: no object, no rule for it, or anything it was made from missing or newer.
export function staleObject (object, depfile) {
  if (!fs.existsSync(object) || !fs.existsSync(depfile)) return true
  const made = fs.statSync(object).mtimeMs
  return parseDepfile(fs.readFileSync(depfile, 'utf8')).some(p => !fs.existsSync(p) || fs.statSync(p).mtimeMs > made)
}
