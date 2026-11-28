// The perf ratchet (docs/perf.md): a run's results ({ counters, timings, profile? }) judged against a baseline
// ({ tolerance, timingFactor, timingFail, counters, timings, known }).
//   counters: work counted, deterministic. Past the tolerance either way fails: worse is a regression; better is to be
//             recorded (so the gain is held from then on). In the baseline but not run, or run but not in it: fails too.
//   timings:  ms, noisy on a shared machine. Over timingFactor times the baseline is reported; over timingFail times fails.
//   known:    [{ key, reason, since }] - a counter known to be worse today (a leak being fixed elsewhere): reported, not failed;
//             once it is back within the baseline the entry is stale and fails, to be taken off.

export const DEFAULTS = { tolerance: 0.02, slack: 0.001, timingFactor: 3, timingFail: 10 }

export function judge (results, baseline) {
  const tol = baseline.tolerance ?? DEFAULTS.tolerance, slack = baseline.slack ?? DEFAULTS.slack
  const factor = baseline.timingFactor ?? DEFAULTS.timingFactor, fail = baseline.timingFail ?? DEFAULTS.timingFail
  const known = new Map((baseline.known ?? []).map(k => [k.key, k]))
  const out = { problems: [], known: [], slow: [], better: [], checked: 0 }
  const base = baseline.counters ?? {}, got = results.counters ?? {}
  for (const [key, b] of Object.entries(base)) {
    if (!(key in got)) { out.problems.push({ kind: 'missing', key, detail: `in the baseline (${b}), not in this run` }); continue }
    const v = got[key], room = Math.abs(b) * tol + slack
    out.checked++
    const entry = known.get(key)
    if (v > b + room) {
      if (entry) out.known.push({ key, value: v, baseline: b, reason: entry.reason })
      else out.problems.push({ kind: 'worse', key, detail: `${v}, baseline ${b}` })
    } else if (entry) out.problems.push({ kind: 'stale', key, detail: `${v} is within the baseline ${b} now: take it off known (${entry.reason})` })
    else if (v < b - room) { out.better.push({ key, value: v, baseline: b }); out.problems.push({ kind: 'better', key, detail: `${v}, baseline ${b}: better - record it` }) }
  }
  for (const key of Object.keys(got)) if (!(key in base)) out.problems.push({ kind: 'new', key, detail: `${got[key]}: not in the baseline - record it` })
  for (const key of known.keys()) if (!(key in base)) out.problems.push({ kind: 'known-unknown', key, detail: 'listed as known, not a counter in the baseline' })
  for (const [key, b] of Object.entries(baseline.timings ?? {})) {
    const v = results.timings?.[key]
    if (v == null || !(b > 0)) continue
    if (v > b * fail) out.problems.push({ kind: 'slow', key, detail: `${v} ms, ${(v / b).toFixed(1)}x the baseline ${b} ms (fails over ${fail}x)` })
    else if (v > b * factor) out.slow.push({ key, value: v, baseline: b })
  }
  return out
}

// the baseline with this run's numbers in it: every counter and timing as run; the known entries kept, each with the value
// it is known to be worse than - so a known counter is recorded at what it should be, not at the bad value
export function record (results, baseline = {}) {
  const known = new Map((baseline.known ?? []).map(k => [k.key, k]))
  const counters = {}
  for (const [k, v] of Object.entries(results.counters ?? {}).sort(([a], [b]) => a < b ? -1 : 1)) counters[k] = known.has(k) && baseline.counters?.[k] != null ? baseline.counters[k] : v
  const timings = Object.fromEntries(Object.entries(results.timings ?? {}).sort(([a], [b]) => a < b ? -1 : 1))
  return { about: baseline.about, tolerance: baseline.tolerance ?? DEFAULTS.tolerance, slack: baseline.slack ?? DEFAULTS.slack, timingFactor: baseline.timingFactor ?? DEFAULTS.timingFactor, timingFail: baseline.timingFail ?? DEFAULTS.timingFail, counters, timings, known: baseline.known ?? [] }
}

// two runs (results or profiles) side by side: every number that differs, the largest relative change first
export function diff (a, b) {
  const rows = []
  const walk = (x, y, at) => {
    for (const k of new Set([...Object.keys(x ?? {}), ...Object.keys(y ?? {})])) {
      const p = x?.[k], q = y?.[k], key = at ? `${at}.${k}` : k
      if ((p && typeof p === 'object') || (q && typeof q === 'object')) { walk(p, q, key); continue }
      if (typeof p !== 'number' && typeof q !== 'number') continue
      if (p === q) continue
      const change = typeof p === 'number' && typeof q === 'number' ? (p === 0 ? (q === 0 ? 0 : Infinity) : (q - p) / Math.abs(p)) : Infinity
      rows.push({ key, a: p ?? null, b: q ?? null, change })
    }
  }
  for (const part of ['counters', 'timings', 'profile']) walk(a[part], b[part], part)
  return rows.sort((r, s) => Math.abs(s.change) - Math.abs(r.change))
}

export const report = (name, j) => {
  const lines = [`${name}: ${j.checked} counters checked; ${j.problems.length} problems; ${j.known.length} known; ${j.slow.length} slower than the baseline's factor`]
  for (const p of j.problems) lines.push(`  ${p.kind.toUpperCase()}: ${p.key}: ${p.detail}`)
  for (const k of j.known) lines.push(`  known: ${k.key}: ${k.value}, baseline ${k.baseline} - ${k.reason}`)
  for (const s of j.slow) lines.push(`  slow (reported only): ${s.key}: ${s.value} ms, baseline ${s.baseline} ms`)
  return lines.join('\n')
}
