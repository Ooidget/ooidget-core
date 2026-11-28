// What the page tests share: the folders served, headless Chrome over its DevTools protocol (the WebSocket Node has, no
// packages; CPU raster, so pixels are comparable), a PNG read and written, the spec's rendering comparison.
import { spawn } from 'node:child_process'
import fs from 'node:fs'
import http from 'node:http'
import os from 'node:os'
import path from 'node:path'
import zlib from 'node:zlib'
import { fileURLToPath } from 'node:url'

export const here = path.dirname(fileURLToPath(import.meta.url))
export const coreDir = path.resolve(here, '..', '..')
// (the kit's components and fonts: test material, from ooidget-native beside this checkout)
export const kitDir = process.env.OOIDGET_KIT || path.resolve(coreDir, '..', 'ooidget-native', 'kit')
export const webDir = process.env.OOIDGET_WEB || path.resolve(coreDir, '..', 'ooidget-web')
export const buildDir = process.env.OOIDGET_WASM_BUILD || path.resolve(coreDir, '..', 'build-core-wasm')
const CHROME = process.env.CHROME || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
export const sleep = ms => new Promise(r => setTimeout(r, ms))

const types = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.json': 'application/json', '.ttf': 'font/ttf', '.wasm': 'application/wasm', '.png': 'image/png', '.svg': 'image/svg+xml', '.jpg': 'image/jpeg' }
// the folders served: a prefix to a folder; extra ones (a private component's) given by the test, never copied
export async function serve (extra = {}) {
  const mounts = { '/core-wasm-kit/': kitDir, '/core-wasm/': path.join(coreDir, 'wasm'), '/build/': buildDir, '/web-runtime/': webDir, '/editor-runtime/': webDir, ...extra }
  const server = http.createServer((req, res) => {
    const p = decodeURIComponent(new URL(req.url, 'http://x').pathname)
    const hit = Object.keys(mounts).find(m => p.startsWith(m)); if (!hit) { res.writeHead(404); return res.end() }
    const base = path.resolve(mounts[hit]), file = path.join(base, p.slice(hit.length))
    if (!file.startsWith(base) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) { res.writeHead(404); return res.end() }
    res.writeHead(200, { 'content-type': types[path.extname(file)] || 'application/octet-stream' }); fs.createReadStream(file).pipe(res)
  })
  await new Promise(r => server.listen(0, '127.0.0.1', r))   // (a free port: none of the machine's reserved ones)
  return { url: `http://127.0.0.1:${server.address().port}`, close: () => new Promise(r => { server.closeAllConnections(); server.close(r) }) }
}

export async function startChrome (args = []) {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'ooidget-wasm-chrome-'))
  const chrome = spawn(CHROME, ['--headless=new', '--disable-gpu', '--hide-scrollbars', '--force-device-scale-factor=1', '--window-size=2400,1800', '--font-render-hinting=none', '--disable-lcd-text',
    '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check', ...args, 'about:blank'], { stdio: 'ignore' })
  const removeProfile = () => { if (path.dirname(path.resolve(profile)) !== path.resolve(os.tmpdir()) || !path.basename(profile).startsWith('ooidget-wasm-chrome-')) throw new Error('Unexpected Chrome test profile'); try { fs.rmSync(profile, { recursive: true, force: true }) } catch {} }
  let terminal = null
  chrome.once('error', e => { terminal = e })
  chrome.once('exit', (code, signal) => { terminal = new Error(`Chrome exited (${signal || code})`) })
  let target = null; const startupDeadline = Date.now() + 30000
  for (let i = 0; i < 300 && !target && Date.now() < startupDeadline; i++) {
    await sleep(100)
    if (terminal) { removeProfile(); throw terminal }
    try { const port = fs.readFileSync(path.join(profile, 'DevToolsActivePort'), 'utf8').split('\n')[0]; target = (await (await fetch(`http://127.0.0.1:${port}/json`, { signal: AbortSignal.timeout(2000) })).json()).find(t => t.type === 'page') } catch (e) {}
  }
  if (!target) { chrome.kill(); removeProfile(); throw new Error('Chrome did not start') }
  const ws = new WebSocket(target.webSocketDebuggerUrl)
  try { await new Promise((res, rej) => { const timer = setTimeout(() => rej(new Error('Chrome debug connection timed out')), 10000); ws.onopen = () => { clearTimeout(timer); res() }; ws.onerror = () => { clearTimeout(timer); rej(new Error('Chrome debug connection failed')) }; ws.onclose = () => { clearTimeout(timer); rej(new Error('Chrome debug connection closed')) } }) }
  catch (e) { ws.close(); chrome.kill(); removeProfile(); throw e }
  let next = 1; const waiting = new Map(), logs = [], listeners = new Map()
  ws.onmessage = e => {
    const m = JSON.parse(e.data)
    if (m.id && waiting.has(m.id)) { const p = waiting.get(m.id); clearTimeout(p.timer); p.resolve(m); waiting.delete(m.id) }
    listeners.get(m.method)?.(m.params)
    if (m.method === 'Runtime.exceptionThrown') logs.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text)
    if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') logs.push(m.params.args.map(a => a.value ?? a.description).join(' '))
  }
  const rejectPending = error => { for (const p of waiting.values()) { clearTimeout(p.timer); p.reject(error) }; waiting.clear() }
  ws.onclose = () => rejectPending(new Error('Chrome debug connection closed'))
  ws.onerror = () => rejectPending(new Error('Chrome debug connection failed'))
  chrome.once('exit', () => rejectPending(terminal || new Error('Chrome exited')))
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    if (terminal || ws.readyState !== WebSocket.OPEN) return reject(terminal || new Error('Chrome debug connection is not open'))
    const id = next++, timer = setTimeout(() => { waiting.delete(id); reject(new Error(`Chrome command timed out: ${method}`)) }, 30000)
    waiting.set(id, { resolve, reject, timer }); try { ws.send(JSON.stringify({ id, method, params })) } catch (e) { clearTimeout(timer); waiting.delete(id); reject(e) }
  })
  const evaluate = async expr => { const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true }); if (r.result?.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails).slice(0, 600)); return r.result?.result?.value }
  try { await send('Page.enable'); await send('Runtime.enable') } catch (e) { ws.close(); chrome.kill(); removeProfile(); throw e }
  const close = async () => {
    const gone = chrome.exitCode !== null || chrome.signalCode !== null ? Promise.resolve() : new Promise(r => chrome.once('exit', r))
    ws.close(); chrome.kill(); await Promise.race([gone, sleep(3000)])
    removeProfile()
  }
  const open = async url => {
    await send('Page.navigate', { url })
    for (let t = 0; t < 300; t++) { await sleep(100); let ok = false; try { ok = await evaluate('window.ready === true') } catch (e) {} if (ok) return; if (logs.length && t > 30) break }
    throw new Error(`the page did not start: ${logs.join('\n').slice(0, 800)}`)
  }
  const shot = async (w, h) => {
    const r = await send('Page.captureScreenshot', { format: 'png', clip: { x: 0, y: 0, width: w, height: h, scale: 1 } })
    if (!r.result?.data) throw new Error(`no screenshot of ${w}x${h}: ${JSON.stringify(r.error)}`)
    return readPng(Buffer.from(r.result.data, 'base64'))
  }
  return { send, evaluate, close, open, shot, logs, on: (method, f) => listeners.set(method, f) }
}

export function readPng (buf) {
  let i = 8, w = 0, h = 0, ct = 0; const idat = []
  while (i < buf.length) {
    const len = buf.readUInt32BE(i), type = buf.toString('ascii', i + 4, i + 8), data = buf.subarray(i + 8, i + 8 + len)
    if (type === 'IHDR') { w = data.readUInt32BE(0); h = data.readUInt32BE(4); ct = data[9] } else if (type === 'IDAT') idat.push(data)
    i += 12 + len
  }
  const bpp = ct === 6 ? 4 : 3, raw = zlib.inflateSync(Buffer.concat(idat)), out = Buffer.alloc(w * h * 4), line = w * bpp
  let prev = Buffer.alloc(line)
  for (let y = 0; y < h; y++) {
    const f = raw[y * (line + 1)], cur = Buffer.from(raw.subarray(y * (line + 1) + 1, (y + 1) * (line + 1)))
    for (let x = 0; x < line; x++) {
      const a = x >= bpp ? cur[x - bpp] : 0, b = prev[x], c = x >= bpp ? prev[x - bpp] : 0, p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c)
      cur[x] = (cur[x] + (f === 1 ? a : f === 2 ? b : f === 3 ? (a + b) >> 1 : f === 4 ? (pa <= pb && pa <= pc ? a : pb <= pc ? b : c) : 0)) & 255
    }
    for (let x = 0; x < w; x++) { const o = (y * w + x) * 4; out[o] = cur[x * bpp]; out[o + 1] = cur[x * bpp + 1]; out[o + 2] = cur[x * bpp + 2]; out[o + 3] = 255 }
    prev = cur
  }
  return { w, h, px: out }
}
const crcT = Array.from({ length: 256 }, (_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c >>> 0 })
const crc = b => { let c = 0xffffffff; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0 }
const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]), c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]) }
export function writePng (file, w, h, rgba) {
  const raw = Buffer.alloc((w * 4 + 1) * h); for (let y = 0; y < h; y++) rgba.copy(raw, y * (w * 4 + 1) + 1, y * w * 4, (y + 1) * w * 4)
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 6
  fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]))
}
// the spec's rendering test: each channel within 2 of 255 outside anti-aliased edges, within 64 on them, at most 0.5% of pixels at the edge tolerance
export function compare (A, B) {
  const { w, h } = A; let off = 0, edge = 0, over = 0, worst = 0, sum = 0; const diff = Buffer.alloc(w * h * 4)
  for (let i = 0; i < w * h * 4; i += 4) {
    const m = Math.max(Math.abs(A.px[i] - B.px[i]), Math.abs(A.px[i + 1] - B.px[i + 1]), Math.abs(A.px[i + 2] - B.px[i + 2]))
    if (m) off++; if (m > 2) edge++; if (m > 64) over++
    worst = Math.max(worst, m); sum += m
    diff[i] = Math.min(255, m * 4); diff[i + 1] = m > 64 ? 0 : Math.min(255, m * 2); diff[i + 3] = 255
  }
  const n = w * h
  return { w, h, identical: off === 0, off: off / n, edge: edge / n, over, worst, mean: sum / n, passes: over === 0 && edge / n <= 0.005, diff }
}
export const summary = c => `${c.w}x${c.h}: ${(c.off * 100).toFixed(3)}% differ at all, ${(c.edge * 100).toFixed(3)}% over 2 of 255, ${c.over} px over 64, worst ${c.worst}, mean ${c.mean.toFixed(3)}: ${c.passes ? 'within the spec' : 'OUTSIDE the spec'}`

// effects.md's banding metric: over a region (units, at k device pixels a unit, shifted by origin device pixels) of a gradient
// from one #rrggbb to another left to right across frame (the region, if none), the mean over the columns wholly inside the
// region of each column's mean error against the exact ramp, the worst channel's
export function columnError (img, k, region, from, to, frame = region, origin = [0, 0]) {
  const hex = s => [1, 3, 5].map(i => parseInt(s.slice(i, i + 2), 16)), a = hex(from), b = hex(to)
  const [rx, ry, rw, rh] = [region[0] * k + origin[0], region[1] * k + origin[1], region[2] * k, region[3] * k], fx = frame[0] * k + origin[0], fw = frame[2] * k
  const x0 = Math.ceil(rx), x1 = Math.floor(rx + rw), y0 = Math.ceil(ry), y1 = Math.floor(ry + rh)
  let worst = 0
  for (let ch = 0; ch < 3; ++ch) {
    let sum = 0
    for (let x = x0; x < x1; ++x) {
      let m = 0; for (let y = y0; y < y1; ++y) m += img.px[(y * img.w + x) * 4 + ch]
      sum += Math.abs(m / (y1 - y0) - (a[ch] + (b[ch] - a[ch]) * (x + 0.5 - fx) / fw))
    }
    worst = Math.max(worst, sum / (x1 - x0))
  }
  return worst
}
// the share of pixels within one level of each other in every channel
export const withinOne = (A, B) => { let n = 0; for (let i = 0; i < A.w * A.h * 4; i += 4) if (Math.max(...[0, 1, 2].map(q => Math.abs(A.px[i + q] - B.px[i + q]))) <= 1) ++n; return n / (A.w * A.h) }
// the drawing placed a fraction of a device pixel in: the engine lays the SVG on whole device pixels, so the shot is the unplaced
// one moved by the rounded shift. The worst difference over what both show, and that move; skip(x, y): a pixel of the unplaced
// drawing left out
export function movedBy (base, shifted, shiftDevice, skip = () => false) {
  const move = Math.round(shiftDevice); let worst = 0
  for (let y = 0; y < Math.min(base.h, shifted.h); ++y) for (let x = move; x < Math.min(base.w, shifted.w); ++x) {
    if (skip(x - move, y)) continue
    const i = (y * shifted.w + x) * 4, j = (y * base.w + x - move) * 4
    worst = Math.max(worst, ...[0, 1, 2].map(q => Math.abs(shifted.px[i + q] - base.px[j + q])))
  }
  return { move, worst }
}
