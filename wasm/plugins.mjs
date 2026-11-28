// Plugins on the page: each a WebAssembly module of its own (wasm/build-plugin.mjs), bridged into the core's module through
// the same C contract (plugin/ooidget_plugin.h). The bridge only copies bytes between the two memories and forwards calls:
// the core's C++ (plugin/Plugins.cpp) declares, resolves, orders, checks and calls them, as natively.
//   const plugins = createPlugins(M)          (M: the core's Emscripten module, ooidget-core.js)
//   await plugins.add(bytes)                  (each plugin's .wasm, before start)
//   plugins.start(grant)                      (grant: the OO_CAP_* any may have)
//   plugins.state() / plugins.call({ call, name, ... })
export const OO_CAP = { DRAW: 1, ASSETS: 2, GPU: 4, FS_PROJECT: 8, NET: 16, JOBS: 32, EDITOR: 64, COMMANDS: 128, CLOCK: 256 }
const ABI_MAJOR = 1, ABI_MINOR = 0
const W = { LAYER: 0, OPERATION: 1, FUNCTION: 2, COMMAND: 3, IMPORTER: 4, EXPORTER: 5, POINT: 6, CONTRIBUTE: 7, PEER_READY: 8, EDITOR: 9 }
// what the core's OoRegistry holds at each offset (wasm32: 4 bytes a member), by what is registered
const REGISTRY = { [W.LAYER]: 8, [W.OPERATION]: 12, [W.FUNCTION]: 16, [W.COMMAND]: 20, [W.IMPORTER]: 24, [W.EXPORTER]: 28, [W.POINT]: 32, [W.CONTRIBUTE]: 36, [W.PEER_READY]: 40, [W.EDITOR]: 44 }

export function createPlugins (M) {
  const encoder = new TextEncoder(), decoder = new TextDecoder()
  const u32 = (p) => M.HEAPU32[p >>> 2]
  const table = (p) => M.wasmTable.get(p)
  const coreText = (s) => { const b = encoder.encode(s), p = M._malloc(b.length + 1); M.HEAPU8.set(b, p); M.HEAPU8[p + b.length] = 0; return p }
  const coreBytes = (bytes) => { const p = M._malloc(bytes.length || 1); M.HEAPU8.set(bytes, p); return p }
  const readCore = (p) => p ? M.UTF8ToString(p) : null
  const added = []   // (what each plugin was given in the core's memory and table: freed by stop)
  const give = (s) => decoder.decode(M.HEAPU8.subarray(s, s + M._oo_length()))

  async function add (bytes) {
    const it = { host: 0, registry: 0, points: 0, allocs: [], fns: [], P: null, read: new Map() }
    const mem = () => new Uint8Array(it.P.exports.memory.buffer)
    const view = () => new DataView(it.P.exports.memory.buffer)
    const text = (p) => { if (!p) return null; const m = mem(); let e = p; while (m[e]) e++; return decoder.decode(m.subarray(p, e)) }
    const pluginText = (s) => { const b = encoder.encode(s ?? ''), p = it.P.exports.oo_wasm_alloc(b.length + 1); mem().set(b, p); mem()[p + b.length] = 0; return p }
    const pluginBytes = (src) => { const p = it.P.exports.oo_wasm_alloc(src.length || 1); mem().set(src, p); return p }
    // (a string of the plugin's as one of the core's, for one call)
    const withCore = (strings, f) => { const ps = strings.map((s) => s == null ? 0 : coreText(s)); try { return f(...ps) } finally { ps.forEach((p) => p && M._free(p)) } }
    const withPlugin = (strings, f) => { const ps = strings.map(pluginText); try { return f(...ps) } finally { ps.forEach((p) => it.P.exports.oo_wasm_free(p)) } }
    const fn = (f, sig) => { const p = M.addFunction(f, sig); it.fns.push(p); return p }
    const host = (k) => table(u32(it.host + k))   // (OoHost's calls: buffer_set 20, diagnostic 24, peer 28, asset 32, buffer_new 36, buffer_data 40, buffer_free 44)
    const imports = {
      oo: {
        buffer_set (out, data, length) { const p = coreBytes(mem().subarray(data, data + length)); try { host(20)(u32(it.host + 16), out, p, length) } finally { M._free(p) } },
        diagnostic (level, message) { withCore([text(message)], (m) => host(24)(u32(it.host + 16), level, m)) },
        peer (extension, out) { return withCore([text(extension)], (e) => host(28)(u32(it.host + 16), e, out)) },
        asset (name, out) { return withCore([text(name)], (n) => host(32)(u32(it.host + 16), n, out)) },
        // (a buffer of the plugin's: the core's, by its handle; its bytes copied into the plugin's memory when read, freed with it)
        buffer_new () { return host(36)(u32(it.host + 16)) },
        buffer_data (b, length) {
          const lp = M._malloc(4)
          try {
            const p = host(40)(u32(it.host + 16), b, lp), n = u32(lp)
            if (!p) return 0
            const old = it.read.get(b); if (old) it.P.exports.oo_wasm_free(old)
            const q = pluginBytes(M.HEAPU8.subarray(p, p + n + 1)); it.read.set(b, q)
            if (length) view().setUint32(length, n, true)
            return q
          } finally { M._free(lp) }
        },
        buffer_free (b) { const q = it.read.get(b); if (q) { it.P.exports.oo_wasm_free(q); it.read.delete(b) } host(44)(u32(it.host + 16), b) },
        register (what, extension, name, f, self, txt) {
          const reg = table(u32(it.registry + REGISTRY[what])), r = u32(it.registry + 4), X = it.P.exports
          const viaText = () => fn((_, input, out) => withPlugin([readCore(input)], (i) => X.oo_wasm_call_text(f, self, i, out)), 'iiii')
          switch (what) {
            case W.LAYER: return withCore([text(extension), text(name)], (e, n) => reg(r, e, n, fn((_, layer, w, h, state, out) => withPlugin([readCore(layer), readCore(state)], (l, s) => X.oo_wasm_call_layer(f, self, l, w, h, s, out)), 'iiiffii'), 0))
            case W.OPERATION: return withCore([text(extension), text(name)], (e, n) => reg(r, e, n, fn((_, inputs, params, out) => withPlugin([readCore(inputs), readCore(params)], (i, p) => X.oo_wasm_call_operation(f, self, i, p, out)), 'iiiii'), 0))
            case W.FUNCTION: case W.COMMAND: case W.CONTRIBUTE: case W.EXPORTER: return withCore([text(extension), text(name)], (e, n) => reg(r, e, n, viaText(), 0))
            case W.IMPORTER: return withCore([text(extension), text(name)], (e, n) => reg(r, e, n, fn((_, b, length, out) => { const p = pluginBytes(M.HEAPU8.subarray(b, b + length)); try { return X.oo_wasm_call_import(f, self, p, length, out) } finally { X.oo_wasm_free(p) } }, 'iiiii'), 0))
            case W.PEER_READY: return withCore([text(extension)], (e) => reg(r, e, fn((_, ext) => withPlugin([readCore(ext)], (x) => X.oo_wasm_call_peer_ready(f, self, x)), 'vii'), 0))
            case W.POINT: case W.EDITOR: return withCore([text(extension), text(name), text(txt)], (e, n, t) => reg(r, e, n, t))
            default: return -4
          }
        },
        points_count (point) { return withCore([text(point)], (p) => table(u32(it.points + 8))(u32(it.points + 4), p)) },
        points_call (point, index, input, out) { return withCore([text(point), text(input)], (p, i) => table(u32(it.points + 12))(u32(it.points + 4), p, index, i, out)) }
      },
      // (a module built standalone may import WASI for what it never does here: each such call answers "not supported")
      wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }),
      env: { emscripten_notify_memory_growth () {} }   // (its memory grown: every view of it is made afresh, here at each use)
    }
    it.P = (await WebAssembly.instantiate(bytes, imports)).instance
    it.P.exports._initialize?.()

    // its declaration, copied into the core's memory as an OoPluginInfo (wasm32: every member 4 bytes)
    const copyInfo = (p) => {
      const v = view(), at = (o) => v.getUint32(p + o, true)
      const str = (q) => { if (!q) return 0; const c = coreText(text(q)); it.allocs.push(c); return c }
      const block = (n) => { const c = M._malloc(n || 4); it.allocs.push(c); return c }
      const put = (c, o, x) => { M.HEAPU32[(c + o) >>> 2] = x }
      const extCount = at(24), extSrc = at(20), exts = block(28 * extCount)
      for (let i = 0; i < extCount; i++) {
        const s = extSrc + 28 * i, d = exts + 28 * i, g = (o) => v.getUint32(s + o, true)
        const depCount = g(16), deps = block(12 * depCount)
        for (let k = 0; k < depCount; k++) { const ds = g(12) + 12 * k; put(deps + 12 * k, 0, str(v.getUint32(ds, true))); put(deps + 12 * k, 4, str(v.getUint32(ds + 4, true))); put(deps + 12 * k, 8, v.getUint32(ds + 8, true)) }
        const featCount = g(24), feats = block(12 * featCount)
        for (let k = 0; k < featCount; k++) {
          const fs = g(20) + 12 * k, needCount = v.getUint32(fs + 8, true), needs = block(4 * needCount)
          for (let n = 0; n < needCount; n++) put(needs, 4 * n, str(v.getUint32(v.getUint32(fs + 4, true) + 4 * n, true)))
          put(feats + 12 * k, 0, str(v.getUint32(fs, true))); put(feats + 12 * k, 4, needs); put(feats + 12 * k, 8, needCount)
        }
        put(d, 0, 28); put(d, 4, str(g(4))); put(d, 8, str(g(8))); put(d, 12, deps); put(d, 16, depCount); put(d, 20, feats); put(d, 24, featCount)
      }
      const info = block(36)
      put(info, 0, 36); put(info, 4, at(4)); put(info, 8, at(8)); put(info, 12, str(at(12))); put(info, 16, str(at(16)))
      put(info, 20, exts); put(info, 24, extCount); put(info, 28, at(28)); put(info, 32, at(32))
      return info
    }
    let info = 0
    const query = fn((major) => { if (info) return info; const p = it.P.exports.oo_wasm_query(major); return p ? (info = copyInfo(p)) : 0 }, 'ii')
    const init = fn((h, r, pts) => { it.host = h; it.registry = r; it.points = pts; return it.P.exports.oo_wasm_init(ABI_MAJOR, ABI_MINOR, u32(h + 12)) }, 'iiii')
    const shutdown = fn(() => it.P.exports.oo_wasm_shutdown(), 'v')
    M._oo_plugins_add(query, init, shutdown)
    added.push(it)
  }

  return {
    add,
    start: (grant = OO_CAP.DRAW | OO_CAP.ASSETS) => M._oo_plugins_start(grant),
    state: () => JSON.parse(give(M._oo_plugins_state())),
    call (request) { const p = coreText(JSON.stringify(request)); try { return JSON.parse(give(M._oo_plugins_call(p))) } finally { M._free(p) } },
    stop () {
      M._oo_plugins_stop()
      for (const it of added) { it.allocs.forEach((p) => M._free(p)); it.fns.forEach((p) => M.removeFunction(p)); it.allocs = []; it.fns = [] }
    }
  }
}
