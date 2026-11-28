// Produce a verified build-local QuickJS engine source; never modify the
// dependency checkout or an offline source override supplied by the caller.
import fs from 'node:fs'
import path from 'node:path'
import crypto from 'node:crypto'
import { fileURLToPath } from 'node:url'

export function prepareQuickjs(source, out) {
  const here = path.dirname(fileURLToPath(import.meta.url))
  const spec = JSON.parse(fs.readFileSync(path.join(here, '..', 'quickjs-atom-patch.json'), 'utf8'))
  const raw = fs.readFileSync(source, 'utf8').replaceAll('\r\n', '\n')
  const hash = crypto.createHash('sha256').update(raw).digest('hex')
  if (hash !== spec.sourceSha256) throw new Error(`QuickJS source is not the pinned, audited version: ${source}`)
  const first = raw.indexOf(spec.old)
  if (first < 0 || raw.indexOf(spec.old, first + 1) !== -1) throw new Error('QuickJS atom patch anchor is missing or ambiguous')
  const patched = raw.slice(0, first) + spec.replacement + raw.slice(first + spec.old.length)
  fs.mkdirSync(path.dirname(out), { recursive: true })
  if (!fs.existsSync(out) || fs.readFileSync(out, 'utf8') !== patched) fs.writeFileSync(out, patched)
  return out
}
