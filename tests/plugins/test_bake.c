/* A test plugin in plain C (Plugins_test.cpp): TEST_BAKE 1.0, which enhances TEST_SOLID 1.0 with its feature
   TEST_BAKE.SOLID. Alone it works - its function TEST_BAKE.FRAMES - and with TEST_SOLID present it contributes to
   TEST_SOLID.TARGET. It reports what it saw: whether the point was there, and which peers it was told of. */
#include "ooidget_plugin.h"
#include <stdio.h>
#include <string.h>

static const OoHost* host;
static int contributed = -100;
static char peers[128];

static void put(OoBuffer* out, const char* s) { host->buffer_set(host->host, out, s, strlen(s)); }

static OoStatus frames(void* self, const char* args, OoBuffer* out)
{
    (void)self; (void)args;
    char version[16] = "";   /* (TEST_SOLID's version, through a buffer of its own the host writes) */
    OoBuffer* b = host->buffer_new(host->host);
    if (host->peer(host->host, "TEST_SOLID", b) == OO_OK) { size_t n = 0; const char* d = host->buffer_data(host->host, b, &n); if (d && n < sizeof version) { memcpy(version, d, n); version[n] = 0; } }
    host->buffer_free(host->host, b);
    char s[240]; snprintf(s, sizeof s, "{\"contributed\":%d,\"peers\":\"%s\",\"solid\":\"%s\"}", contributed, peers, version); put(out, s);
    return OO_OK;
}

static OoStatus target(void* self, const char* input, OoBuffer* out) { (void)self; (void)input; put(out, "\"baked\""); return OO_OK; }

static void ready(void* self, const char* extension) { (void)self; strncat(peers, extension, sizeof peers - strlen(peers) - 2); strcat(peers, ","); }

static const OoDependency dependencies[] = { { "TEST_SOLID", "1.0", OO_ENHANCES } };
static const char* const solidNeeds[] = { "TEST_SOLID" };
static const OoFeature features[] = { { "TEST_BAKE.SOLID", solidNeeds, 1 } };
static const OoExtensionInfo extensions[] = { { sizeof(OoExtensionInfo), "TEST_BAKE", "1.0", dependencies, 1, features, 1 } };
static const OoPluginInfo info = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.bake", "1.0.0", extensions, 1, OO_CAP_DRAW, OO_THREADS_MAIN };

OO_PLUGIN_EXPORT const OoPluginInfo* oo_plugin_query(uint32_t major) { return major == OO_PLUGIN_ABI_MAJOR ? &info : NULL; }

OO_PLUGIN_EXPORT OoStatus oo_plugin_init(const OoHost* h, const OoRegistry* r, const OoPoints* p)
{
    (void)p;
    host = h; peers[0] = 0;
    if (r->function(r->registry, "TEST_BAKE", "TEST_BAKE.FRAMES", frames, NULL) != OO_OK) return OO_ERROR;
    contributed = r->contribute(r->registry, "TEST_BAKE", "TEST_SOLID.TARGET", target, NULL);   /* (OO_UNSUPPORTED alone) */
    r->on_peer_ready(r->registry, "TEST_BAKE", ready, NULL);
    return OO_OK;
}

OO_PLUGIN_EXPORT void oo_plugin_shutdown(void) { host = NULL; }
