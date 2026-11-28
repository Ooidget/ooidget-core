/* A test plugin in plain C (Plugins_test.cpp): TEST_SOLID 1.2, no dependencies. It opens the point TEST_SOLID.TARGET,
   registers the function TEST_SOLID.VOLUME and the layer kind TEST_SOLID.BOX, and tries a name that is not its own. */
#include "ooidget_plugin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const OoHost* host;
static const OoPoints* points;
static int denied = -100;

static void put(OoBuffer* out, const char* s) { host->buffer_set(host->host, out, s, strlen(s)); }

/* [w, h, d] -> w * h * d */
static OoStatus volume(void* self, const char* args, OoBuffer* out)
{
    (void)self;
    double w = 0, h = 0, d = 0;
    if (sscanf(args, "[%lf,%lf,%lf]", &w, &h, &d) != 3) return OO_INVALID;
    char s[64]; snprintf(s, sizeof s, "%g", w * h * d); put(out, s);
    return OO_OK;
}

/* a box: one rectangle layer filling it, and how many contributed to its target */
static OoStatus box(void* self, const char* layer, float w, float h, const char* state, OoBuffer* out)
{
    (void)self; (void)layer; (void)state;
    char s[160]; snprintf(s, sizeof s, "[{\"shape\":\"rect\",\"box\":[0,0,%g,%g],\"targets\":%u}]", w, h, (unsigned)points->count(points->points, "TEST_SOLID.TARGET"));
    put(out, s);
    return OO_OK;
}

/* the point's contributions called by its owner */
static OoStatus targets(void* self, const char* params, OoBuffer* out)
{
    (void)self; (void)params;
    size_t n = points->count(points->points, "TEST_SOLID.TARGET");
    char s[64]; snprintf(s, sizeof s, "{\"targets\":%u,\"denied\":%d}", (unsigned)n, denied); put(out, s);
    return OO_OK;
}

static const OoExtensionInfo extensions[] = { { sizeof(OoExtensionInfo), "TEST_SOLID", "1.2", NULL, 0, NULL, 0 } };
static const OoPluginInfo info = { sizeof(OoPluginInfo), OO_PLUGIN_ABI_MAJOR, OO_PLUGIN_ABI_MINOR, "org.ooidget.test.solid", "1.2.0", extensions, 1, OO_CAP_DRAW | OO_CAP_COMMANDS, OO_THREADS_MAIN };

OO_PLUGIN_EXPORT const OoPluginInfo* oo_plugin_query(uint32_t major) { return major == OO_PLUGIN_ABI_MAJOR ? &info : NULL; }

OO_PLUGIN_EXPORT OoStatus oo_plugin_init(const OoHost* h, const OoRegistry* r, const OoPoints* p)
{
    host = h; points = p;
    if (r->point(r->registry, "TEST_SOLID", "TEST_SOLID.TARGET", "{}") != OO_OK) return OO_ERROR;
    if (r->function(r->registry, "TEST_SOLID", "TEST_SOLID.VOLUME", volume, NULL) != OO_OK) return OO_ERROR;
    if (r->layer_kind(r->registry, "TEST_SOLID", "TEST_SOLID.BOX", box, NULL) != OO_OK) return OO_ERROR;
    if (r->command(r->registry, "TEST_SOLID", "TEST_SOLID.TARGETS", targets, NULL) != OO_OK) return OO_ERROR;
    denied = r->function(r->registry, "TEST_SOLID", "OTHER_NAME", volume, NULL);
    return OO_OK;
}

OO_PLUGIN_EXPORT void oo_plugin_shutdown(void) { host = NULL; points = NULL; }
