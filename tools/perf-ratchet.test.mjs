// The perf ratchet's rules on fixed numbers (tools/perf-ratchet.mjs): no build, no run.
//   node --test tools/perf-ratchet.test.mjs
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { diff, judge, record } from './perf-ratchet.mjs'

const base = { tolerance: 0.02, slack: 0.001, timingFactor: 3, timingFail: 10, counters: { 'a.built': 10, 'a.svgLive': 0 }, timings: { 'a.frame': 1 }, known: [] }
const kinds = j => j.problems.map(p => `${p.kind}:${p.key}`).sort()

test('PR1 the same numbers pass; within the tolerance passes', () => {
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10, 'a.svgLive': 0 } }, base)), [])
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10.15, 'a.svgLive': 0.0005 } }, base)), [])
})

test('PR2 worse fails; better fails until recorded', () => {
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 11, 'a.svgLive': 0 } }, base)), ['worse:a.built'])
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 9, 'a.svgLive': 0 } }, base)), ['better:a.built'])
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10, 'a.svgLive': 1 } }, base)), ['worse:a.svgLive'])
})

test('PR3 a counter missing or new fails', () => {
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10 } }, base)), ['missing:a.svgLive'])
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10, 'a.svgLive': 0, 'b.x': 1 } }, base)), ['new:b.x'])
})

test('PR4 a known counter worse is reported, not failed; back within, the entry is stale', () => {
  const known = { ...base, known: [{ key: 'a.svgLive', reason: 'a leak, being fixed', since: '2026-11-07' }] }
  const j = judge({ counters: { 'a.built': 10, 'a.svgLive': 500 } }, known)
  assert.deepEqual(kinds(j), []); assert.equal(j.known.length, 1)
  assert.deepEqual(kinds(judge({ counters: { 'a.built': 10, 'a.svgLive': 0 } }, known)), ['stale:a.svgLive'])
})

test('PR5 timings: over the factor reported only, over the fail factor fails', () => {
  const ok = { 'a.built': 10, 'a.svgLive': 0 }
  const j = judge({ counters: ok, timings: { 'a.frame': 5 } }, base)
  assert.deepEqual(kinds(j), []); assert.equal(j.slow.length, 1)
  assert.deepEqual(kinds(judge({ counters: ok, timings: { 'a.frame': 11 } }, base)), ['slow:a.frame'])
})

test('PR6 recording takes the run, keeps a known counter at its good value and the settings', () => {
  const known = { ...base, known: [{ key: 'a.svgLive', reason: 'leak' }] }
  const r = record({ counters: { 'a.built': 8, 'a.svgLive': 500 }, timings: { 'a.frame': 2 } }, known)
  assert.deepEqual(r.counters, { 'a.built': 8, 'a.svgLive': 0 }); assert.deepEqual(r.timings, { 'a.frame': 2 }); assert.equal(r.known.length, 1); assert.equal(r.tolerance, 0.02)
})

test('PR7 diff: what moved, the most first, across counters, timings and profiles', () => {
  const rows = diff({ counters: { x: 10, y: 1 }, profile: { k: { build: 1 } } }, { counters: { x: 11, y: 4 }, profile: { k: { build: 1 } } })
  assert.deepEqual(rows.map(r => r.key), ['counters.y', 'counters.x'])
})
