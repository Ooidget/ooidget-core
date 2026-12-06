// include/ooidget.h natively: the shared library ooidget_c, a widget's frame its draw list (the spec's form).
#define OOIDGET_C_BUILD
#ifndef OOIDGET_VERSION
#error "OOIDGET_VERSION: the project version, from CMakeLists.txt"
#endif
#include "include/ooidget.h"
#include "Embed.h"
#include "JsonDepth.h"
#include <algorithm>
#include <exception>
#include <memory>
#include <stdexcept>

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
// a caller's JSON (none: null); thrown when it can't be read or nests too deeply
json parsed(const char* s)
{
    if (!s) return json();
    if (jsonDeeperThan(s, kJsonDepthLimit)) throw std::invalid_argument("JSON nested deeper than " + std::to_string(kJsonDepthLimit) + " levels");
    return json::parse(s);
}
const auto fonts = std::make_shared<FontOutlines>();   // (the faces every widget lays its text out by)
// f's result; failed, the reason in oo_last_error(), when it throws: no exception may cross into C
template <class R, class F> R guarded(R failed, F&& f) noexcept
{
    try {
        return f();
    } catch (const std::exception& e) {
        lastError = e.what();
    } catch (...) {
        lastError = "unknown error";
    }
    return failed;
}
// guarded, for a call on a widget: failed too when there is none
template <class W, class R, class F> R onWidget(W* w, R failed, F&& f) noexcept
{
    if (!w) {
        lastError = "no widget";
        return failed;
    }
    return guarded(failed, [&]() -> R { return f(*w); });
}
template <class F> void doWidget(OoWidget* w, F&& f) noexcept
{
    onWidget(w, 0, [&](OoWidget& it) {
        f(it);
        return 0;
    });
}
const char* focusRequestAnswer(OoWidget& w)
{
    std::string p;
    return give(w.takeFocusRequest(p) ? text(json(p)) : std::string());
}
const char* tooltipAnswer(OoWidget& w)
{
    std::string t;
    Rect r;
    float beside = -1;
    if (!w.tooltipLive(t, r) && !w.tooltip(t, r, &beside)) return give("");
    return give(text({ { "text", t }, { "beside", beside }, { "rect", { r.x, r.y, r.w, r.h } } }));
}
// oo_widget_get's answers
const char* widgetGet(OoWidget& w, int what)
{
    switch (what) {
    case OO_GET_STATE: return give(text(w.state));
    case OO_GET_COMMANDS: return give(text(json(w.takeCommands())));
    case OO_GET_ACCESSIBILITY: return give(text(w.accessibility()));
    case OO_GET_BOXES: return give(text(w.boxes()));
    case OO_GET_ERROR: return give(w.error);
    case OO_GET_FOCUS_REQUEST: return focusRequestAnswer(w);
    case OO_GET_TOOLTIP: return tooltipAnswer(w);
    case OO_GET_CURSOR: return give(w.cursor());
    case OO_GET_TOKENS: return give(text(w.tokens));
    case OO_GET_SLOTS: return give(text(w.slots()));
    case OO_GET_COPIED: return give(std::exchange(w.copied, {}));
    case OO_GET_SELECTION: return give(text(w.selection()));
    case OO_GET_SELECTION_TEXT: return give(w.selectionText());
    default: return give("");
    }
}
}

extern "C" {
OO_API const char* oo_version(void) { return OOIDGET_VERSION; }   // (CMakeLists.txt's project version)
OO_API const char* oo_last_error(void) { return lastError.c_str(); }
OO_API int oo_font_add(const char* family, const unsigned char* bytes, int length)
{
    if (!bytes || length <= 0) return 0;
    return guarded(0, [&] { return (int)fonts->add(family ? family : "", std::vector<unsigned char>(bytes, bytes + length)); });
}

OO_API OoDocument* oo_document_new(const char* text)
{
    return guarded((OoDocument*)nullptr, [&] {
        const std::string s = text ? text : "";
        json d = parsed(s.c_str());
        json faces = facesOf(d);
        return new OoDocument{ std::move(faces), std::make_shared<Bundle>(std::move(d), s) };
    });
}
OO_API void oo_document_free(OoDocument* doc) { delete doc; }
OO_API const char* oo_document_faces(const OoDocument* doc)
{
    return guarded("[]", [&] { return give(doc ? text(doc->faces) : "[]"); });
}

OO_API OoWidget* oo_widget_new(OoDocument* doc, const char* root)
{
    if (!doc || !root) {
        lastError = "no document or root";
        return nullptr;
    }
    return guarded((OoWidget*)nullptr, [&]() -> OoWidget* {
        auto w = std::make_unique<OoWidget>();
        w->outlines = fonts;
        w->adopt(doc->bundle, root);
        if (!w->widget(root)) {
            lastError = std::string("no component ") + root;
            return nullptr;
        }
        return w.release();
    });
}
OO_API void oo_widget_free(OoWidget* w) { delete w; }

OO_API const char* oo_widget_frame(OoWidget* w, float width, float height, float zoom, float scale, double now)
{
    return onWidget(w, "{}", [&](OoWidget& it) { return give(text(it.list(width, height, zoom, scale, now))); });
}
OO_API int oo_widget_animating(const OoWidget* w)
{
    return onWidget(w, 0, [](const OoWidget& it) { return (int)it.animating(); });
}

OO_API int oo_widget_pointer(OoWidget* w, int kind, float x, float y, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) -> int {
        switch (kind) {
        case OO_POINTER_DOWN: return it.pointerDown(x, y, t);
        case OO_POINTER_UP: return it.pointerUp(x, y, t);
        case OO_POINTER_CANCEL: return it.pointerCancel(t);
        case OO_POINTER_MENU: return it.contextMenu(x, y, t);
        default: return it.pointerMove(x, y, t);
        }
    });
}
OO_API int oo_widget_wheel(OoWidget* w, float x, float y, float notches, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.wheel(x, y, notches, t); });
}
OO_API int oo_widget_key(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.key(KeyEvent{ vk, key ? key : "", code ? code : "", !!shift, !!ctrl, !!alt, !!meta }, t); });
}
OO_API int oo_widget_key_up(OoWidget* w, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.keyUp(KeyEvent{ vk, key ? key : "", code ? code : "", !!shift, !!ctrl, !!alt, !!meta }, t); });
}
OO_API int oo_widget_char(OoWidget* w, unsigned int ch, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.character((wchar_t)ch, t); });
}
OO_API int oo_widget_edit(OoWidget* w, const char* command, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.editCommand(command ? command : "", t); });
}
OO_API int oo_widget_paste(OoWidget* w, const char* s, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.paste(s ? s : "", t); });
}
OO_API void oo_widget_modifiers(OoWidget* w, int shift, int ctrl, int alt)
{
    doWidget(w, [&](OoWidget& it) { it.setModifiers(shift, ctrl, alt); });
}
OO_API int oo_widget_focus_in(OoWidget* w, int backward)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.focusIn(backward); });
}
OO_API void oo_widget_focus_out(OoWidget* w)
{
    doWidget(w, [](OoWidget& it) { it.focusOut(); });
}
OO_API int oo_widget_menu_chosen(OoWidget* w, const char* path, const char* id, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.menuChosen(path ? path : "", parsed(id), t); });
}
OO_API const char* oo_widget_hit(OoWidget* w, float x, float y)
{
    return onWidget(w, "", [&](OoWidget& it) {
        std::string p;
        return give(it.hit(x, y, p) ? p : std::string());
    });
}

OO_API const char* oo_widget_find_all(OoWidget* w, const char* key)
{
    return onWidget(w, "[]", [&](OoWidget& it) { return give(text(it.found(key ? key : ""))); });
}

OO_API void oo_widget_patch(OoWidget* w, const char* patch)
{
    doWidget(w, [&](OoWidget& it) { it.applyPatch(parsed(patch)); });
}
OO_API void oo_widget_force(OoWidget* w, const char* force)
{
    doWidget(w, [&](OoWidget& it) { it.force = parsed(force); });
}
OO_API void oo_widget_tokens(OoWidget* w, const char* s)
{
    doWidget(w, [&](OoWidget& it) { it.setTokens(parsed(s)); });
}
OO_API void oo_widget_env(OoWidget* w, const char* s)
{
    doWidget(w, [&](OoWidget& it) { it.hostEnv.merge_patch(parsed(s)); });
}
OO_API void oo_widget_reduced_motion(OoWidget* w, int on)
{
    doWidget(w, [&](OoWidget& it) { it.reducedMotion = !!on; });
}
OO_API void oo_widget_draws_menus(OoWidget* w, int on)
{
    doWidget(w, [&](OoWidget& it) { it.drawsMenus = !!on; });
}
OO_API int oo_widget_select(OoWidget* w, const char* selection)
{
    return onWidget(w, 0, [&](OoWidget& it) {
        it.select(parsed(selection));
        return 1;
    });
}
OO_API int oo_widget_method(OoWidget* w, const char* name, const char* args, double t)
{
    return onWidget(w, 0, [&](OoWidget& it) { return (int)it.method(name ? name : "", parsed(args), t); });
}

OO_API const char* oo_widget_get(OoWidget* w, int what)
{
    return onWidget(w, "", [&](OoWidget& it) { return widgetGet(it, what); });
}
}
