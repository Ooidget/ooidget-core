/* Ooidget's C API: the reference core embedded in any program, from any language that calls C.
 *
 * A document (an Ooidget bundle: its components, code modules, tokens and fonts as JSON) is read once; a widget is one of
 * its components shown, with its own state. Each frame gives the widget's draw list (the spec's draw-list form, JSON);
 * the host draws it, and passes its input back in the widget's units. The same core runs on the web, compiled to
 * WebAssembly.
 *
 * Strings returned are the library's, valid until the next call on the same thread; copy what you keep.
 * No call throws: one that fails returns 0, NULL or an empty answer ("{}" for a frame, "[]" for a list) and leaves the
 * reason in oo_last_error(). JSON that can't be read, or nests deeper than 256 levels, is refused.
 *
 * Threads. A widget (and what it reads of its document) is not synchronised: call it from one thread at a time, and
 * give each thread its own widgets when they run at once (the intended use; not yet checked with a thread sanitizer).
 * oo_last_error() and the strings the calls return are per thread. oo_font_add() and the process's caches (compiled
 * expressions, rendered gradients) lock inside. Free a document only after every widget made from it. The library
 * starts no thread: a call runs on the caller's, and the script engine's recursion limit is measured against that
 * thread's stack.
 */
#ifndef OOIDGET_H
#define OOIDGET_H

#ifdef _WIN32
#ifdef OOIDGET_C_BUILD
#define OO_API __declspec(dllexport)
#else
#define OO_API __declspec(dllimport)
#endif
#else
#define OO_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct OoDocument OoDocument;
typedef struct OoWidget OoWidget;

enum OoPointer { OO_POINTER_MOVE = 0, OO_POINTER_DOWN = 1, OO_POINTER_UP = 2, OO_POINTER_MENU = 3, OO_POINTER_CANCEL = 4 };
enum OoGet {
    OO_GET_STATE = 0,
    OO_GET_COMMANDS = 1,
    OO_GET_ACCESSIBILITY = 2,
    OO_GET_BOXES = 3,
    OO_GET_ERROR = 4,
    OO_GET_FOCUS_REQUEST = 5,
    OO_GET_TOOLTIP = 7,
    OO_GET_CURSOR = 8,
    OO_GET_TOKENS = 9,
    OO_GET_SLOTS = 11,
    OO_GET_COPIED = 12, /* the text a copy gave since last asked - an edit's or a selection's, by a key, the menu or oo_widget_edit -, for the host's clipboard; "" none */
    OO_GET_SELECTION = 13, /* the text selection over the selectable layers: { anchor, focus }, each { path, layer, offset (UTF-16 units) }; null while nothing is selected */
    OO_GET_SELECTION_TEXT = 14 /* what a copy of that selection gives; "" none */
};

OO_API const char* oo_version(void);
OO_API const char* oo_last_error(void);

/* A face's font file (TTF/OTF bytes), for every widget's text: its outlines measure and draw it. Returns its id, or 0. */
OO_API int oo_font_add(const char* family, const unsigned char* bytes, int length);

/* A document: the bundle's JSON. NULL if it can't be read. Free it when no widget needs it any more. */
OO_API OoDocument* oo_document_new(const char* json);
OO_API void oo_document_free(OoDocument* doc);
OO_API const char* oo_document_faces(const OoDocument* doc); /* the faces it names, with their files: [{ family, src, weight? }] */

/* A widget: the document's component `root`, with its own state. */
OO_API OoWidget* oo_widget_new(OoDocument* doc, const char* root);
OO_API void oo_widget_free(OoWidget* w);

/* A frame at width x height (the host's units), zoom (layout units per host unit, 1 = as designed), scale (device pixels
 * per host unit) and the host's clock in ms: its draw list. */
OO_API const char* oo_widget_frame(OoWidget* w, float width, float height, float zoom, float scale, double now_ms);
OO_API int oo_widget_animating(const OoWidget* w); /* another frame wanted: a motion still running */

/* Input, in the widget's units, with the host's clock; each returns whether anything changed (draw again). */
OO_API int oo_widget_pointer(OoWidget* w, int kind, float x, float y, double now_ms);
OO_API int oo_widget_wheel(OoWidget* w, float x, float y, float notches, double now_ms);
OO_API int oo_widget_key(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double now_ms);
OO_API int oo_widget_key_up(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double now_ms);
OO_API int oo_widget_char(OoWidget* w, unsigned int ch, double now_ms);
OO_API int oo_widget_edit(OoWidget* w, const char* command, double now_ms); /* copy, cut, paste, selectAll, undo, redo: an edit's; copy and selectAll a selection's too */
OO_API int oo_widget_paste(OoWidget* w, const char* text, double now_ms);
OO_API void oo_widget_modifiers(OoWidget* w, int shift, int ctrl, int alt);
OO_API int oo_widget_focus_in(OoWidget* w, int backward);
OO_API void oo_widget_focus_out(OoWidget* w);
OO_API int oo_widget_menu_chosen(OoWidget* w, const char* path, const char* id_json, double now_ms);
OO_API const char* oo_widget_hit(OoWidget* w, float x, float y); /* the path of what is under (x, y), "" for nothing */
/* Every instance shown whose state holds `key`, in drawing order, as last laid out: [{ view, box: [x, y, w, h] }], the box in
 * the frame's units. */
OO_API const char* oo_widget_find_all(OoWidget* w, const char* key);

/* State and settings, as JSON. */
OO_API void oo_widget_patch(OoWidget* w, const char* patch_json); /* state keys written */
OO_API void oo_widget_force(OoWidget* w, const char* force_json); /* interaction state forced: { "*": { "hover": true } }, "null" lifts it */
OO_API void oo_widget_tokens(OoWidget* w, const char* json); /* { tokens?, themes? } */
OO_API void oo_widget_env(OoWidget* w, const char* json); /* the host's environment, merged */
OO_API void oo_widget_reduced_motion(OoWidget* w, int on);
/* On: a part's $menu is drawn in the frame and answered by the core, for a host with no menu of its own. Off (as at first):
 * it is a "$menu" command, the host's to show and answer by oo_widget_menu_chosen. */
OO_API void oo_widget_draws_menus(OoWidget* w, int on);
/* The text selection set, as OO_GET_SELECTION gives it, or "null" (or NULL): nothing selected, its menu closed. Returns 1,
 * or 0 for one that can't be read (layer and offset: whole numbers from 0, in range). Its ends are checked against what is drawn, by the next frame at the latest: one that no
 * selectable layer has drops it, so set it after the frame that draws its text. Draw again. */
OO_API int oo_widget_select(OoWidget* w, const char* selection_json);
OO_API int oo_widget_method(OoWidget* w, const char* name, const char* args_json, double now_ms);
OO_API const char* oo_widget_get(OoWidget* w, int what); /* enum OoGet */

#ifdef __cplusplus
}
#endif
#endif
