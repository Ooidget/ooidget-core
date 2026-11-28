/* SPDX-License-Identifier: MIT
   Copyright (c) 2026 The OoidOS Contributors

   ooidget_plugin.h - the plugin ABI of the Ooidget reference implementation: a plain C contract, the same for a native
   shared library and for a WebAssembly module. A plugin implements extensions (the spec's Extensions page): it declares
   them with their versions and dependencies, and registers what they add through the registry the host passes it.

   This header is MIT licensed, so that a plugin of any licence can be built against it. The runtime is Apache-2.0,
   which asks nothing of a plugin loaded through this interface.

   Rules for both sides:
   - Versions. OO_PLUGIN_ABI_MAJOR changes break; within a major, structs and tables only grow at their end. Every struct
     begins with its size in bytes, and neither side reads a member beyond the size the other gave.
   - Memory. Who allocates frees. What the host passes is borrowed for the call. What a plugin returns goes into an
     OoBuffer that the host owns (oo_buffer_set). Long-lived plugin objects are its own, released by its own calls.
   - Text. UTF-8, NUL-terminated. Values cross as JSON text.
   - Errors. Calls return OoStatus. Nothing unwinds across the boundary: a plugin catches its own exceptions.
   - Threads. As the plugin declares in OoPluginInfo.threads; registration happens in oo_plugin_init only, on the thread
     that loads the plugin. */
#ifndef OOIDGET_PLUGIN_H
#define OOIDGET_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OO_PLUGIN_ABI_MAJOR 1
#define OO_PLUGIN_ABI_MINOR 0

#if defined(_WIN32)
#define OO_PLUGIN_EXPORT __declspec(dllexport)
#elif defined(__EMSCRIPTEN__) || defined(__wasm__)
#define OO_PLUGIN_EXPORT __attribute__((visibility("default"), used))
#else
#define OO_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

typedef int32_t OoStatus;
enum {
    OO_OK = 0,
    OO_ERROR = -1, /* failed: see the diagnostics it sent */
    OO_UNSUPPORTED = -2, /* not this version, not this call */
    OO_DENIED = -3, /* a name not the plugin's own, or a capability not granted */
    OO_INVALID = -4 /* malformed input */
};

/* ---- what a plugin declares: static data, read before anything of it runs */

typedef enum OoDependencyKind { OO_REQUIRES = 0, OO_ENHANCES = 1 } OoDependencyKind;

typedef struct OoDependency {
    const char* name; /* an extension: PREFIX_NAME */
    const char* version; /* its minimum, MAJOR.MINOR */
    OoDependencyKind kind;
} OoDependency;

typedef struct OoFeature {
    const char* name; /* the extension's name, ".", a suffix: ACME_BAKE.SOLID */
    const char* const* needs; /* dependency names it needs, each one of the extension's own dependencies */
    size_t needs_count;
} OoFeature;

typedef struct OoExtensionInfo {
    uint32_t size;
    const char* name; /* PREFIX_NAME */
    const char* version; /* MAJOR.MINOR */
    const OoDependency* dependencies;
    size_t dependencies_count;
    const OoFeature* features;
    size_t features_count;
} OoExtensionInfo;

typedef enum OoThreads {
    OO_THREADS_MAIN = 0, /* every call on the thread that loaded it */
    OO_THREADS_ANY = 1 /* reentrant: any thread, at once */
} OoThreads;

/* capabilities a plugin asks for; the host grants some, and says which in OoHost.granted */
enum {
    OO_CAP_DRAW = 1u << 0, /* always granted */
    OO_CAP_ASSETS = 1u << 1, /* read assets through the host's resolver */
    OO_CAP_GPU = 1u << 2,
    OO_CAP_FS_PROJECT = 1u << 3, /* read and write in the open project */
    OO_CAP_NET = 1u << 4,
    OO_CAP_JOBS = 1u << 5, /* long work on the host's workers */
    OO_CAP_EDITOR = 1u << 6, /* tools, panels, kinds in an editor */
    OO_CAP_COMMANDS = 1u << 7,
    OO_CAP_CLOCK = 1u << 8 /* time: makes what it draws not deterministic */
};

typedef struct OoPluginInfo {
    uint32_t size;
    uint32_t abi_major, abi_minor; /* what it was built against */
    const char* id; /* reverse-domain package id: org.ooidget.sample */
    const char* version; /* the package's own, MAJOR.MINOR.PATCH */
    const OoExtensionInfo* extensions;
    size_t extensions_count;
    uint32_t capabilities; /* OO_CAP_* it asks for */
    OoThreads threads;
} OoPluginInfo;

/* ---- what the host gives */

typedef struct OoBuffer OoBuffer; /* the host's: what a call returns is written into it */

typedef enum OoLevel { OO_INFO = 0, OO_WARNING = 1, OO_FAULT = 2 } OoLevel;

typedef struct OoHost {
    uint32_t size;
    uint32_t abi_major, abi_minor; /* the host's */
    uint32_t granted; /* OO_CAP_* granted to this plugin */
    void* host; /* the first argument of every call below */
    void (*buffer_set)(void* host, OoBuffer* out, const char* data, size_t length);
    void (*diagnostic)(void* host, OoLevel level, const char* message);
    /* another extension the runtime supports: its version into out, OO_OK; or OO_UNSUPPORTED */
    OoStatus (*peer)(void* host, const char* extension, OoBuffer* out);
    /* an asset's bytes (OO_CAP_ASSETS) */
    OoStatus (*asset)(void* host, const char* name, OoBuffer* out);
    /* a buffer of the plugin's to be written by the host (peer, asset, points->call): made, read - its bytes valid until
       freed - and freed by the plugin */
    OoBuffer* (*buffer_new)(void* host);
    const char* (*buffer_data)(void* host, OoBuffer* buffer, size_t* length);
    void (*buffer_free)(void* host, OoBuffer* buffer);
} OoHost;

/* ---- what a plugin registers. Every call names one of the plugin's own extensions first; a name it adds MUST be that
   extension's name or begin with it and "." (OO_DENIED otherwise). `self` is passed back to each callback. */

/* a layer kind: the layer as written, its expressions evaluated, its box's size in design units, and the state it reads
   (JSON) - its drawing written into out as the spec's layers (JSON array), which the core draws as its own */
typedef OoStatus (*OoLayerFn)(void* self, const char* layer_json, float width, float height, const char* state_json, OoBuffer* out);
/* an operation: its inputs and params (JSON) to its result (JSON) */
typedef OoStatus (*OoOperationFn)(void* self, const char* inputs_json, const char* params_json, OoBuffer* out);
/* an expression function: its arguments (a JSON array) to its value (JSON); MUST be pure */
typedef OoStatus (*OoFunctionFn)(void* self, const char* args_json, OoBuffer* out);
/* a command: its params (JSON) to its reply (JSON) */
typedef OoStatus (*OoCommandFn)(void* self, const char* params_json, OoBuffer* out);
/* a file format: its bytes in, a document (JSON) out; or a document in, bytes out */
typedef OoStatus (*OoImportFn)(void* self, const uint8_t* bytes, size_t length, OoBuffer* out);
typedef OoStatus (*OoExportFn)(void* self, const char* document_json, OoBuffer* out);
/* a contribution made to an extension point: what the point's owner defines it receives (JSON) to its answer (JSON) */
typedef OoStatus (*OoContributionFn)(void* self, const char* input_json, OoBuffer* out);
/* called once every extension it enhances, and that is present, has initialised */
typedef void (*OoPeerReadyFn)(void* self, const char* extension);

typedef struct OoRegistry {
    uint32_t size;
    void* registry; /* the first argument of every call below */
    OoStatus (*layer_kind)(void* registry, const char* extension, const char* kind, OoLayerFn fn, void* self);
    OoStatus (*operation)(void* registry, const char* extension, const char* name, OoOperationFn fn, void* self);
    OoStatus (*function)(void* registry, const char* extension, const char* name, OoFunctionFn fn, void* self);
    OoStatus (*command)(void* registry, const char* extension, const char* name, OoCommandFn fn, void* self);
    OoStatus (*importer)(void* registry, const char* extension, const char* media_type, OoImportFn fn, void* self);
    OoStatus (*exporter)(void* registry, const char* extension, const char* media_type, OoExportFn fn, void* self);
    /* a point of its own others may contribute to; schema_json: what a contribution receives and answers (informative) */
    OoStatus (*point)(void* registry, const char* extension, const char* name, const char* schema_json);
    /* a contribution to another extension's point: one it requires or enhances, present (OO_UNSUPPORTED if absent) */
    OoStatus (*contribute)(void* registry, const char* extension, const char* point, OoContributionFn fn, void* self);
    OoStatus (*on_peer_ready)(void* registry, const char* extension, OoPeerReadyFn fn, void* self);
    /* an editor's own: a tool, a panel (an Ooidget component and its commands), a kind of component (OO_CAP_EDITOR) */
    OoStatus (*editor)(void* registry, const char* extension, const char* what, const char* description_json);
} OoRegistry;

/* calls the host makes into a contribution's owner: the point's contributions, called in registration order */
typedef struct OoPoints {
    uint32_t size;
    void* points;
    size_t (*count)(void* points, const char* point);
    OoStatus (*call)(void* points, const char* point, size_t index, const char* input_json, OoBuffer* out);
} OoPoints;

/* ---- the entry points a plugin exports */

/* its declaration for a host of this ABI major; NULL: none for it. MUST NOT allocate or call the host. */
typedef const OoPluginInfo* (*OoPluginQuery)(uint32_t host_abi_major);
/* registration: OO_OK, or an error and nothing of it is used. MUST NOT draw. */
typedef OoStatus (*OoPluginInit)(const OoHost* host, const OoRegistry* registry, const OoPoints* points);
typedef void (*OoPluginShutdown)(void);

#define OO_PLUGIN_QUERY_SYMBOL "oo_plugin_query"
#define OO_PLUGIN_INIT_SYMBOL "oo_plugin_init"
#define OO_PLUGIN_SHUTDOWN_SYMBOL "oo_plugin_shutdown"

#ifdef __cplusplus
}
#endif

#endif
