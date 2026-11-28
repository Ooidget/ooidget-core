import fs from 'node:fs';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

// Timing-domain budget comparison, not a hardware FPS predictor. Accepts the
// existing native frame_stats report without adding component percentiles.
export function frameBudget(report, {fps = 500, reserveMs = 0, metric = 'render_ms'} = {}) {
  if (!report || typeof report !== 'object' || Array.isArray(report)) throw Error('A measured report object is required');
  if (!Number.isFinite(fps) || fps <= 0 || !Number.isFinite(reserveMs) || reserveMs < 0) throw Error('Invalid target or reserve');
  if (typeof metric !== 'string' || !metric || ['__proto__','prototype','constructor'].some(k => metric.split('.').includes(k))) throw Error('Invalid metric');
  const intervalMs = 1000 / fps;
  if (!Number.isFinite(intervalMs) || intervalMs <= 0) throw Error('Target interval is not representable');
  if (reserveMs >= intervalMs) throw Error('Reserve must leave a positive work budget');
  const stats = metric.split('.').reduce((v,k) => v && Object.hasOwn(v,k) ? v[k] : undefined, report);
  if (stats && Object.hasOwn(stats,'samples') && (!Number.isSafeInteger(stats.samples) || stats.samples < 0)) throw Error('Invalid metric sample count');
  const sampleCount = Number.isSafeInteger(stats?.samples) ? stats.samples : null;
  const sampleCountSource = sampleCount !== null ? 'metric-samples' : 'unknown';
  const reportFrameCount = Number.isSafeInteger(report.frames) && report.frames >= 0 ? report.frames : null;
  const finite = v => typeof v === 'number' && Number.isFinite(v) && v >= 0;
  const percentiles = Object.fromEntries(['p50','p95','p99','max'].map(k => [k, finite(stats?.[k]) ? stats[k] : null]));
  if (percentiles.p50 === null && finite(stats?.median)) percentiles.p50 = stats.median;
  const observed = Object.values(percentiles).filter(v => v !== null);
  for (let i=1;i<observed.length;i++) if (observed[i] < observed[i-1]) throw Error('Percentiles are inconsistent');
  const availableMs = intervalMs - reserveMs;
  const enough = sampleCount !== null && sampleCount > 0 && percentiles.p99 !== null;
  return {
    scope: 'One measured timing domain against a work budget; not predicted displayed FPS or input-to-photon latency.',
    targetHz: fps, intervalMs, reserveMs, availableMs, metric, sampleCount, sampleCountSource, reportFrameCount,
    timingMs: percentiles,
    p99HeadroomMs: enough ? availableMs - percentiles.p99 : null,
    verdict: !enough ? 'insufficient-evidence' : percentiles.p99 <= availableMs ? 'sampled-work-budget-pass' : 'sampled-work-budget-exceeded',
    context: report.context ?? null,
    limitations: ['CPU/GPU overlap and display cadence are not inferred.', 'Passing sampled p99 does not guarantee future frames.',
      'Component percentiles and overlapping group timings must not be summed.',
      'Unknown custom drawing and unmeasured phases need separate measurements.']
  };
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  try {
    const [file, fps = '500', reserve = '0', metric = 'render_ms'] = process.argv.slice(2);
    if (!file) throw Error('Usage: node frame-budget.mjs REPORT.json [targetHz=500] [reserveMs=0] [metric=render_ms]');
    const result = frameBudget(JSON.parse(fs.readFileSync(file, 'utf8')), {fps:Number(fps), reserveMs:Number(reserve), metric});
    console.log(JSON.stringify(result,null,2));
    process.exitCode = result.verdict === 'sampled-work-budget-pass' ? 0 : 2;
  } catch (error) { console.error(error.message); process.exitCode = 1; }
}
