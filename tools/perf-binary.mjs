// The core perf program's place in a build tree (docs/perf.md): <build>/<config>/ with a multi-config generator (Visual Studio,
// Xcode), <build>/ with a single-config one (Make, Ninja); its name ends in .exe on Windows only.
import fs from 'node:fs'
import path from 'node:path'

export const PERF_TARGET = 'ooidget_core_perf'

// { found: the first place that has it (or null), tried: every place looked at }
export function perfExecutable (build, config, platform = process.platform, exists = fs.existsSync) {
  const name = platform === 'win32' ? `${PERF_TARGET}.exe` : PERF_TARGET
  const tried = [path.join(build, config, name), path.join(build, name)]
  return { found: tried.find(exists) ?? null, tried }
}
