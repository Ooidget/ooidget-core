/* Ooidget from C: load the toggle, label it, lay it out, click it. Every example in this folder prints the same lines. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ooidget.h"

static char* read_file(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = malloc((size_t)size + 1);
    fread(text, 1, (size_t)size, f);
    text[size] = '\0';
    fclose(f);
    return text;
}

int main(int argc, char** argv)
{
    char* json = read_file(argc > 1 ? argv[1] : "../toggle.json");
    if (!json) { fprintf(stderr, "toggle.json not found\n"); return 1; }
    OoDocument* doc = oo_document_new(json);
    free(json);
    if (!doc) { fprintf(stderr, "toggle.json did not load: %s\n", oo_last_error()); return 1; }

    OoWidget* w = oo_widget_new(doc, "toggle");
    oo_widget_patch(w, "{\"label\": \"Loop\"}");
    printf("state: %s\n", oo_widget_get(w, OO_GET_STATE));

    /* The draw list is JSON: a real host walks its ops and draws each one. */
    printf("frame: %zu bytes\n", strlen(oo_widget_frame(w, 96, 32, 1, 1, 0)));

    /* A click: a press and a release over the widget, in its units. */
    oo_widget_pointer(w, OO_POINTER_MOVE, 48, 16, 0);
    oo_widget_pointer(w, OO_POINTER_DOWN, 48, 16, 10);
    printf("click: %d\n", oo_widget_pointer(w, OO_POINTER_UP, 48, 16, 20));
    printf("state: %s\n", oo_widget_get(w, OO_GET_STATE));

    oo_widget_free(w);   /* widgets share their document: free them first */
    oo_document_free(doc);
    return 0;
}
