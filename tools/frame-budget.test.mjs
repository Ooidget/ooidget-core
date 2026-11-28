import test from 'node:test';
import assert from 'node:assert/strict';
import {frameBudget} from './frame-budget.mjs';

test('500Hz uses two milliseconds with explicit application reserve', () => {
  const r = frameBudget({frames:1000,render_ms:{samples:999,median:.4,p95:1,p99:1.4,max:4}}, {fps:500,reserveMs:.5});
  assert.equal(r.intervalMs,2); assert.equal(r.availableMs,1.5);
  assert.equal(r.verdict,'sampled-work-budget-pass');
  assert.equal(r.sampleCountSource,'metric-samples'); assert.equal(r.reportFrameCount,1000);
  assert(Math.abs(r.p99HeadroomMs-.1)<1e-12);
  assert.equal(frameBudget({frames:1000,render_ms:{samples:999,p99:1.6}}, {reserveMs:.5}).verdict,'sampled-work-budget-exceeded');
});
test('missing tails, zero samples and means cannot establish a p99 work budget', () => {
  for (const report of [{frames:0,render_ms:{samples:0,p99:0}}, {frames:100,render_ms:{mean:.2}}, {render_ms:{p99:1}}, {frames:100}, {frames:100,render_ms:{p99:.1}}]) {
    const r = frameBudget(report); assert.equal(r.verdict,'insufficient-evidence'); assert.equal(r.p99HeadroomMs,null);
  }
});
test('selecting a separate timing domain never sums it with render or component percentiles', () => {
  const r = frameBudget({frames:100,render_ms:{p99:1},input_latency:{receipt_to_present_return_ms:{samples:25,p50:2,p95:3,p99:5,max:6}}},
    {metric:'input_latency.receipt_to_present_return_ms'});
  assert.equal(r.sampleCount,25); assert.equal(r.timingMs.p99,5); assert.equal(r.p99HeadroomMs,-3);
  assert.equal(r.sampleCountSource,'metric-samples');
});
test('invalid budgets and contradictory percentiles fail rather than manufacturing a prediction', () => {
  for (const options of [{fps:0},{fps:Infinity},{fps:Number.MIN_VALUE},{reserveMs:2},{reserveMs:-1},{metric:'__proto__.x'}]) assert.throws(()=>frameBudget({},options));
  assert.throws(()=>frameBudget({frames:5,render_ms:{p50:3,p99:1}}));
  for (const samples of [-1,1.5,Infinity,'100',null]) assert.throws(()=>frameBudget({frames:100,render_ms:{samples,p99:.1}}));
});
