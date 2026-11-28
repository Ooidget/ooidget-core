// include/ooidget.h natively: the shared library ooidget_c, a widget's frame its draw list (the spec's form).
#define OOIDGET_C_BUILD
#include "include/ooidget.h"
#include "Embed.h"
#include <algorithm>
#include <exception>

using json = nlohmann::json;
using namespace ooidget;

struct OoDocument {
    json faces;
    std::shared_ptr<Bundle> bundle;
};
struct OoWidget : Embed {};

namespace {
thread_local std::string result, lastError;
const char* give(std::string s)
{
    result = std::move(s);
    return result.c_str();
}
std::string text(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }
json parsed(const char* s) { return s ? json::parse(s, nullptr, false) : json(); }
const auto fonts = std::make_shared<FontOutlines>();   // (the faces every widget lays its text out by)
template <class F> auto guarded(F&& f, decltype(f()) failed)
{
    try {
        return f();
    } catch (const std::exception& e) {
        lastError = e.what();
        return failed;
    }
}
}

extern "C" {
OO_API const char* oo_version(void) { return "0.1"; }
OO_API const char* oo_last_error(void) { return lastError.c_str(); }
OO_API int oo_font_add(const char* family, const unsigned char* bytes, int length)
{ return bytes && length > 0 ? fonts->add(family ? family : "", std::vector<unsigned char>(bytes, bytes + length)) : 0; }

OO_API OoDocument* oo_document_new(const char* text)
{
    return guarded(
        [&]() -> OoDocument* {
            const std::string s = text ? text : "";
            json d = json::parse(s);
            json faces = facesOf(d);
            return new OoDocument{ std::move(faces), std::make_shared<Bundle>(std::move(d), s) };
        },
        nullptr);
}
OO_API void oo_document_free(OoDocument* doc) { delete doc; }
OO_API const char* oo_document_faces(const OoDocument* doc) { return give(doc ? text(doc->faces) : "[]"); }

OO_API OoWidget* oo_widget_new(OoDocument* doc, const char* root)
{
    if (!doc || !root) {
        lastError = "no document or root";
        return nullptr;
    }
    auto* w = new OoWidget;
    w->outlines = fonts;
    w->adopt(doc->bundle, root);
    if (!w->widget(root)) {
        lastError = std::string("no component ") + root;
        delete w;
        return nullptr;
    }
    return w;
}
OO_API void oo_widget_free(OoWidget* w) { delete w; }

OO_API const char* oo_widget_frame(OoWidget* w, float width, float height, float zoom, float scale, double now)
{
    return guarded([&] { return give(text(w->list(width, height, zoom, scale, now))); }, give("{}"));
}
OO_API int oo_widget_animating(const OoWidget* w) { return w->animating(); }

OO_API int oo_widget_pointer(OoWidget* w, int kind, float x, float y, double t)
{
    switch (kind) {
    case OO_POINTER_DOWN: return w->pointerDown(x, y, t);
    case OO_POINTER_UP: return w->pointerUp(x, y, t);
    case OO_POINTER_CANCEL: return w->pointerCancel(t);
    case OO_POINTER_MENU: return w->contextMenu(x, y, t);
    default: return w->pointerMove(x, y, t);
    }
}
OO_API int oo_widget_wheel(OoWidget* w, float x, float y, float notches, double t) { return w->wheel(x, y, notches, t); }
OO_API int oo_widget_key(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{ return w->key(KeyEvent{ vk, key ? key : "", code ? code : "", !!shift, !!ctrl, !!alt, !!meta }, t); }
OO_API int oo_widget_key_up(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{ return w->keyUp(KeyEvent{ vk, key ? key : "", code ? code : "", !!shift, !!ctrl, !!alt, !!meta }, t); }
OO_API int oo_widget_char(OoWidget* w, unsigned int ch, double t) { return w->character((wchar_t)ch, t); }
OO_API int oo_widget_edit(OoWidget* w, const char* command, double t) { return w->editCommand(command ? command : "", t); }
OO_API int oo_widget_paste(OoWidget* w, const char* s, double t) { return w->paste(s ? s : "", t); }
OO_API void oo_widget_modifiers(OoWidget* w, int shift, int ctrl, int alt) { w->setModifiers(shift, ctrl, alt); }
OO_API int oo_widget_focus_in(OoWidget* w, int backward) { return w->focusIn(backward); }
OO_API void oo_widget_focus_out(OoWidget* w) { w->focusOut(); }
OO_API int oo_widget_menu_chosen(OoWidget* w, const char* path, const char* id, double t) { return w->menuChosen(path ? path : "", parsed(id), t); }
OO_API const char* oo_widget_hit(OoWidget* w, float x, float y)
{
    std::string p;
    return give(w->hit(x, y, p) ? p : std::string());
}

OO_API void oo_widget_patch(OoWidget* w, const char* patch) { w->applyPatch(parsed(patch)); }
OO_API void oo_widget_force(OoWidget* w, const char* force) { w->force = parsed(force); }
OO_API void oo_widget_tokens(OoWidget* w, const char* s) { w->setTokens(parsed(s)); }
OO_API void oo_widget_env(OoWidget* w, const char* s) { w->hostEnv.merge_patch(parsed(s)); }
OO_API void oo_widget_reduced_motion(OoWidget* w, int on) { w->reducedMotion = !!on; }
OO_API int oo_widget_method(OoWidget* w, const char* name, const char* args, double t)
{
    return guarded([&] { return (int)w->method(name ? name : "", parsed(args), t); }, 0);
}

OO_API const char* oo_widget_get(OoWidget* w, int what)
{
    switch (what) {
    case OO_GET_STATE: return give(text(w->state));
    case OO_GET_COMMANDS: return give(text(json(w->takeCommands())));
    case OO_GET_ACCESSIBILITY: return give(text(w->accessibility()));
    case OO_GET_BOXES: return give(text(w->boxes()));
    case OO_GET_ERROR: return give(w->error);
    case OO_GET_FOCUS_REQUEST: {
        std::string p;
        return give(w->takeFocusRequest(p) ? text(json(p)) : std::string());
    }
    case OO_GET_TOOLTIP: {
        std::string t;
        Rect r;
        float beside = -1;
        if (!w->tooltipLive(t, r) && !w->tooltip(t, r, &beside)) return give("");
        return give(text({ { "text", t }, { "beside", beside }, { "rect", { r.x, r.y, r.w, r.h } } }));
    }
    case OO_GET_CURSOR: return give(w->cursor());
    case OO_GET_TOKENS: return give(text(w->tokens));
    case OO_GET_SLOTS: return give(text(w->slots()));
    default: return give("");
    }
}
}
