/* SPDX-License-Identifier: MIT
   Copyright (c) 2026 The OoidOS Contributors

   ooidget_plugin_wasm.c - linked into a plugin built as its own WebAssembly module (wasm/build-plugin.mjs), so that the
   same plugin source runs on the web through the same contract. The host's tables (OoHost, OoRegistry, OoPoints) are
   made here of functions that call the module's imports ("oo" module); the host calls the plugin's callbacks back through
   the oo_wasm_call_* exports, which call them by their function pointers, the module's own table indices. An OoBuffer*
   is the host's handle: passed through, never read here. */
#include "ooidget_plugin.h"
#include <stdlib.h>

#define OO_IMPORT(name) __attribute__((import_module("oo"), import_name(#name)))

/* the host's side, imported */
OO_IMPORT(buffer_set) void oo_import_buffer_set(OoBuffer* out, const char* data, size_t length);
OO_IMPORT(diagnostic) void oo_import_diagnostic(OoLevel level, const char* message);
OO_IMPORT(peer) OoStatus oo_import_peer(const char* extension, OoBuffer* out);
OO_IMPORT(asset) OoStatus oo_import_asset(const char* name, OoBuffer* out);
OO_IMPORT(buffer_new) OoBuffer* oo_import_buffer_new(void);
OO_IMPORT(buffer_data) const char* oo_import_buffer_data(OoBuffer* buffer, size_t* length);   /* (its bytes copied into this module's memory) */
OO_IMPORT(buffer_free) void oo_import_buffer_free(OoBuffer* buffer);
OO_IMPORT(register) OoStatus oo_import_register(int what, const char* extension, const char* name, void* fn, void* self, const char* text);
OO_IMPORT(points_count) size_t oo_import_points_count(const char* point);
OO_IMPORT(points_call) OoStatus oo_import_points_call(const char* point, size_t index, const char* input, OoBuffer* out);

/* what oo_import_register registers: the order of OoRegistry's calls */
enum { OO_W_LAYER, OO_W_OPERATION, OO_W_FUNCTION, OO_W_COMMAND, OO_W_IMPORTER, OO_W_EXPORTER, OO_W_POINT, OO_W_CONTRIBUTE, OO_W_PEER_READY, OO_W_EDITOR };

static void w_buffer_set(void* h, OoBuffer* out, const char* data, size_t length) { (void)h; oo_import_buffer_set(out, data, length); }
static void w_diagnostic(void* h, OoLevel level, const char* message) { (void)h; oo_import_diagnostic(level, message); }
static OoStatus w_peer(void* h, const char* e, OoBuffer* out) { (void)h; return oo_import_peer(e, out); }
static OoStatus w_asset(void* h, const char* n, OoBuffer* out) { (void)h; return oo_import_asset(n, out); }
static OoBuffer* w_buffer_new(void* h) { (void)h; return oo_import_buffer_new(); }
static const char* w_buffer_data(void* h, OoBuffer* b, size_t* length) { (void)h; return oo_import_buffer_data(b, length); }
static void w_buffer_free(void* h, OoBuffer* b) { (void)h; oo_import_buffer_free(b); }
static OoStatus w_layer(void* r, const char* e, const char* n, OoLayerFn fn, void* self) { (void)r; return oo_import_register(OO_W_LAYER, e, n, (void*)fn, self, NULL); }
static OoStatus w_operation(void* r, const char* e, const char* n, OoOperationFn fn, void* self) { (void)r; return oo_import_register(OO_W_OPERATION, e, n, (void*)fn, self, NULL); }
static OoStatus w_function(void* r, const char* e, const char* n, OoFunctionFn fn, void* self) { (void)r; return oo_import_register(OO_W_FUNCTION, e, n, (void*)fn, self, NULL); }
static OoStatus w_command(void* r, const char* e, const char* n, OoCommandFn fn, void* self) { (void)r; return oo_import_register(OO_W_COMMAND, e, n, (void*)fn, self, NULL); }
static OoStatus w_importer(void* r, const char* e, const char* t, OoImportFn fn, void* self) { (void)r; return oo_import_register(OO_W_IMPORTER, e, t, (void*)fn, self, NULL); }
static OoStatus w_exporter(void* r, const char* e, const char* t, OoExportFn fn, void* self) { (void)r; return oo_import_register(OO_W_EXPORTER, e, t, (void*)fn, self, NULL); }
static OoStatus w_point(void* r, const char* e, const char* n, const char* schema) { (void)r; return oo_import_register(OO_W_POINT, e, n, NULL, NULL, schema); }
static OoStatus w_contribute(void* r, const char* e, const char* p, OoContributionFn fn, void* self) { (void)r; return oo_import_register(OO_W_CONTRIBUTE, e, p, (void*)fn, self, NULL); }
static OoStatus w_peer_ready(void* r, const char* e, OoPeerReadyFn fn, void* self) { (void)r; return oo_import_register(OO_W_PEER_READY, e, NULL, (void*)fn, self, NULL); }
static OoStatus w_editor(void* r, const char* e, const char* what, const char* d) { (void)r; return oo_import_register(OO_W_EDITOR, e, what, NULL, NULL, d); }
static size_t w_points_count(void* p, const char* point) { (void)p; return oo_import_points_count(point); }
static OoStatus w_points_call(void* p, const char* point, size_t i, const char* input, OoBuffer* out) { (void)p; return oo_import_points_call(point, i, input, out); }

static OoHost host;
static OoRegistry registry = { sizeof(OoRegistry), NULL, w_layer, w_operation, w_function, w_command, w_importer, w_exporter, w_point, w_contribute, w_peer_ready, w_editor };
static OoPoints points = { sizeof(OoPoints), NULL, w_points_count, w_points_call };

const OoPluginInfo* oo_plugin_query(uint32_t host_abi_major);
OoStatus oo_plugin_init(const OoHost* host, const OoRegistry* registry, const OoPoints* points);
void oo_plugin_shutdown(void);

__attribute__((export_name("oo_wasm_query"))) const OoPluginInfo* oo_wasm_query(uint32_t major) { return oo_plugin_query(major); }

__attribute__((export_name("oo_wasm_init"))) OoStatus oo_wasm_init(uint32_t abi_major, uint32_t abi_minor, uint32_t granted)
{
    OoHost h = { sizeof(OoHost), abi_major, abi_minor, granted, NULL, w_buffer_set, w_diagnostic, w_peer, w_asset, w_buffer_new, w_buffer_data, w_buffer_free };
    host = h;
    return oo_plugin_init(&host, &registry, &points);
}

__attribute__((export_name("oo_wasm_shutdown"))) void oo_wasm_shutdown(void) { oo_plugin_shutdown(); }

__attribute__((export_name("oo_wasm_alloc"))) void* oo_wasm_alloc(size_t n) { return malloc(n); }
__attribute__((export_name("oo_wasm_free"))) void oo_wasm_free(void* p) { free(p); }

/* the plugin's callbacks, called back by the host */
__attribute__((export_name("oo_wasm_call_layer"))) OoStatus oo_wasm_call_layer(OoLayerFn fn, void* self, const char* layer, float w, float h, const char* state, OoBuffer* out) { return fn(self, layer, w, h, state, out); }
__attribute__((export_name("oo_wasm_call_operation"))) OoStatus oo_wasm_call_operation(OoOperationFn fn, void* self, const char* inputs, const char* params, OoBuffer* out) { return fn(self, inputs, params, out); }
__attribute__((export_name("oo_wasm_call_text"))) OoStatus oo_wasm_call_text(OoFunctionFn fn, void* self, const char* in, OoBuffer* out) { return fn(self, in, out); }   /* (functions, commands, contributions, exporters: one text in) */
__attribute__((export_name("oo_wasm_call_import"))) OoStatus oo_wasm_call_import(OoImportFn fn, void* self, const uint8_t* bytes, size_t length, OoBuffer* out) { return fn(self, bytes, length, out); }
__attribute__((export_name("oo_wasm_call_peer_ready"))) void oo_wasm_call_peer_ready(OoPeerReadyFn fn, void* self, const char* extension) { fn(self, extension); }
