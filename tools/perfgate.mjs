// The perf suites run and held to their baselines (docs/perf.md, tools/perf-ratchet.mjs).
//   node tools/perfgate.mjs run [--suite core|page|all] [--build <native build>] [--config <Release>] [--wasm-build <dir>] [--out <dir>] [--profile] [--record]
//   node tools/perfgate.mjs check <results.json> [--baseline <file>]
//   node tools/perfgate.mjs record <results.json> [--baseline <file>]      (after an intended change: the new numbers kept)
//   node tools/perfgate.mjs diff <a.json> <b.json>                         (two runs or profiles: what moved, most first)
// Exit 0: within the baselines. 1: a regression, an unrecorded gain, a missing or new counter, or a suite that failed. 2: usage.
import { spawn } from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { perfExecutable, PERF_TARGET } from './perf-binary.mjs'
import { diff, judge, record, report } from './perf-ratchet.mjs'

const core = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..'), dev = path.dirname(core)
const argv = process.argv.slice(2), command = argv[0]
const arg = (name, fallback) => { const k = argv.indexOf(`--${name}`); return k < 0 ? fallback : argv[k + 1] }
const flag = name => argv.includes(`--${name}`)
const SUITES = {
  core: { baseline: path.join(core, 'tests', 'perf.baseline.json'), timeout: 10 * 60 },
  page: { baseline: path.join(core, 'wasm', 'tests', 'pagestress.baseline.json'), timeout: 25 * 60 }
}
const readJson = file => JSON.parse(fs.readFileSync(file, 'utf8').replace(/^﻿/, ''))
const writeJson = (file, j) => fs.writeFileSync(file, JSON.stringify(j, null, 1) + '\n')
const usage = why => { console.error(`perfgate: ${why}`); process.exit(2) }

// a program run with a timeout, nothing on its stdin, its output passed on
const runProgram = (exe, args, env, timeoutS) => new Promise(resolve => {
  const child = spawn(exe, args, { env: { ...process.env, ...env }, stdio: ['ignore', 'inherit', 'inherit'], windowsHide: true })
  const timer = setTimeout(() => { child.kill(); resolve({ code: -1, timedOut: true }) }, timeoutS * 1000)
  child.on('error', e => { clearTimeout(timer); resolve({ code: -1, error: String(e) }) })
  child.on('close', code => { clearTimeout(timer); resolve({ code }) })
})

const suiteRuns = {
  core: async (out, profile) => {
    const build = path.resolve(arg('build', path.join(dev, 'build-core-perfgate')))
    const { found: exe, tried } = perfExecutable(build, arg('config', 'Release'))
    if (!exe) return { error: `no ${PERF_TARGET} in ${tried.join(' or ')}: build the target ${PERF_TARGET} in Release (cmake --build <build> --config Release --target ${PERF_TARGET})` }
    return runProgram(exe, [], { OOIDGET_PERF_OUT: out, ...(profile ? { OOIDGET_PROFILE: '1' } : {}) }, SUITES.core.timeout)
  },
  page: async (out, profile) => runProgram(process.execPath, [path.join(core, 'wasm', 'tests', 'pagestress.test.mjs')],
    { OOIDGET_PERF_OUT: out, ...(arg('wasm-build') ? { OOIDGET_WASM_BUILD: path.resolve(arg('wasm-build')) } : {}), ...(profile ? { OOIDGET_PROFILE: '1' } : {}) }, SUITES.page.timeout)
}

const checkOne = (name, resultsFile, baselineFile) => {
  if (!fs.existsSync(baselineFile)) { console.log(`${name}: no baseline ${baselineFile}: record one (perfgate record)`); return false }
  const j = judge(readJson(resultsFile), readJson(baselineFile))
  console.log(report(name, j))
  return j.problems.length === 0
}
const recordOne = (name, resultsFile, baselineFile) => {
  const before = fs.existsSync(baselineFile) ? readJson(baselineFile) : {}
  writeJson(baselineFile, record(readJson(resultsFile), before))
  console.log(`${name}: recorded ${Object.keys(readJson(resultsFile).counters ?? {}).length} counters into ${baselineFile}`)
}

async function main () {
  if (command === 'run') {
    const which = arg('suite', 'all'), names = which === 'all' ? Object.keys(SUITES) : [which]
    if (names.some(n => !SUITES[n])) usage(`no suite ${which}: core, page or all`)
    const outDir = path.resolve(arg('out', path.join(os.tmpdir(), 'ooidget-perf'))); fs.mkdirSync(outDir, { recursive: true })
    if (flag('profile') && flag('record')) usage('--profile and --record: a profile run is not recorded')
    let ok = true
    for (const name of names) {
      const out = path.join(outDir, `${name}.results.json`); fs.rmSync(out, { force: true })
      const r = await suiteRuns[name](out, flag('profile'))
      const failed = r.error || r.timedOut || r.code !== 0 || !fs.existsSync(out)
      if (failed) {
        console.log(`${name}: FAILED: ${r.error ?? (r.timedOut ? 'timed out' : `exit ${r.code}`)}${fs.existsSync(out) ? '' : ', no results'}`)
        ok = false
        if (!fs.existsSync(out)) continue
      }
      if (failed && flag('record')) { console.log(`${name}: not recorded: the suite failed`); continue }
      console.log(`${name}: results in ${out}`)
      if (flag('profile')) console.log(`${name}: a profile run (its clock read each phase, which allocates): not judged; perfgate diff compares two`)
      else if (flag('record')) recordOne(name, out, SUITES[name].baseline)
      else ok = checkOne(name, out, SUITES[name].baseline) && ok
    }
    process.exitCode = ok ? 0 : 1
  } else if (command === 'check' || command === 'record') {
    const results = argv[1]; if (!results || results.startsWith('--')) usage(`${command} <results.json> [--baseline <file>]`)
    const name = readJson(results).suite ?? 'core', baseline = path.resolve(arg('baseline', SUITES[name]?.baseline ?? ''))
    if (command === 'record') recordOne(name, results, baseline)
    else process.exitCode = checkOne(name, results, baseline) ? 0 : 1
  } else if (command === 'diff') {
    if (argv.length < 3) usage('diff <a.json> <b.json>')
    const rows = diff(readJson(argv[1]), readJson(argv[2]))
    const pct = c => c === Infinity ? 'new' : `${c > 0 ? '+' : ''}${(c * 100).toFixed(1)}%`
    console.log(`${rows.length} numbers differ (a: ${argv[1]}, b: ${argv[2]})`)
    for (const r of rows) console.log(`  ${r.key.padEnd(48)} ${String(r.a).padStart(12)} -> ${String(r.b).padEnd(12)} ${pct(r.change)}`)
  } else usage('run | check | record | diff')
}

await main()
