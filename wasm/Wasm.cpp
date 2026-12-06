// The headless core as a C ABI for wasm/core.mjs: documents, frames and events in, what changed in the drawing's elements out
// as text (SvgWrite.h). Numbers cross as numbers, so an event costs no text at all. Ports go to Module.ooidgetPorts, set by core.mjs.
#include "ComponentResolve.h"
#include "Embed.h"
#include "JsonDepth.h"
#include "ModuleCalls.h"
#include "PaintScript.h"
#include "Plugins.h"
#include "SvgWrite.h"
#include "TokenResolve.h"
#include <emscripten.h>
#include <algorithm>
#include <cstdlib>
#include <set>
#include <string>
#include <unordered_map>

using json = nlohmann::json;
using namespace ooidget;

EM_JS(void, oo_port_style, (const char* font, int weight, const char* stretch, const char* axes), { Module.ooidgetPorts.style(UTF8ToString(font), weight, UTF8ToString(stretch), UTF8ToString(axes)) });
EM_JS(void, oo_port_family, (const char* name), { Module.ooidgetPorts.family(UTF8ToString(name)) });
EM_JS(void, oo_port_line, (float size, int bold, float* out), {
    const m = Module.ooidgetPorts.line(size, !!bold);
    HEAPF32.set(m, out >> 2)
});
EM_JS(double, oo_port_text_width, (const char* css, const char* text), { return Module.ooidgetPorts.textWidth(UTF8ToString(css), UTF8ToString(text)) });
EM_JS(double, oo_port_base_below, (const char* css), { return Module.ooidgetPorts.baseBelow(UTF8ToString(css)) });
// (a page's measure from before lineBox: Inter's line box, the core's own estimate)
EM_JS(double, oo_port_line_box, (const char* css), { return Module.ooidgetPorts.lineBox ? Module.ooidgetPorts.lineBox(UTF8ToString(css)) : (1984 + 494) / 2048 });
EM_JS(void, oo_port_clip, (const char* text), { Module.ooidgetPorts.clipboardSet ?.(UTF8ToString(text)) });
// (a procedural field's picture, the page's to make: its URL, a string the core frees; null while it is not ready, or the page makes none)
EM_JS(char*, oo_port_field, (const char* field, int w, int h, float density), {
    const url = Module.ooidgetPorts.field ?.(UTF8ToString(field), w, h, density);
    return url ? stringToNewUTF8(url) : 0
});
EM_JS(void, oo_port_ink, (int unit, float size, int bold, float* out), {
    const m = Module.ooidgetPorts.ink(unit, size, !!bold);
    HEAPF32.set(m, out >> 2)
});

namespace {
// Text as the browser will lay it out
struct BrowserMeasure final : TextMeasure {
    void style(const json* l) override
    {
        if (!l) {
            oo_port_style("", 0, "", "");
            return;
        }
        const json st = l->value("stretch", json()), axes = l->value("axes", json());
        const std::string font = l->value("font", std::string());
        const std::string stretch = st.is_null() ? std::string() : st.is_string() ? st.get<std::string>() : st.dump();
        const std::string ax = axes.is_null() ? std::string() : axes.dump();
        oo_port_style(font.c_str(), l->value("weight", 0), stretch.c_str(), ax.c_str());
    }
    void family(const std::string& name) override { oo_port_family(name.c_str()); }
    Line line(float size, bool bold) override
    {
        float m[4];
        oo_port_line(size, bold, m);
        return { m[0], m[1], m[2], m[3] };
    }
    Ink ink(std::wstring_view glyph, float size, bool bold) override
    {
        float m[3];
        oo_port_ink(glyph.empty() ? 0 : (int)glyph[0], size, bold, m);
        // (a surrogate pair, asked whole by TextMeasure::stops: the page measures a unit, each half half an emoji -
        //  core.mjs's unitInk -, so the pair is twice its first)
        if (glyph.size() == 2) return { m[0], 2 * m[1], 2 * m[2] };
        return { m[0], m[1], m[2] };
    }
};
BrowserMeasure browserMeasure;

struct BrowserSvgMeasure final : SvgMeasure {
    double width(const std::string& css, const std::string& text) override { return oo_port_text_width(css.c_str(), text.c_str()); }
    double baseBelow(const std::string& css) override { return oo_port_base_below(css.c_str()); }
    double lineBox(const std::string& css) override { return oo_port_line_box(css.c_str()); }
};
BrowserSvgMeasure browserSvgMeasure;
int nextInstance = 0;
// the page's faces whose outlines the core has (oo_font_add): every widget lays its text out by them
const auto pageFonts = std::make_shared<FontOutlines>();

struct Instance final : Embed {
    SvgWriter writer;
    SvgDiff diff{ "oo" + std::to_string(++nextInstance) + "_" };
    json takeProfile()
    {
        const json p = { { "build", parts_.build }, { "view", parts_.view }, { "shape", parts_.shape }, { "text", parts_.text }, { "svg", parts_.svg },
                         { "use", parts_.use },     { "js", jsMs },          { "jsCalls", jsCalls } };
        jsMs = 0;
        jsCalls.clear();
        return p;
    }
    void fresh()
    {
        relayout();
        diff.reset();
    }   // (everything laid out and written anew: its state stays, and what the person is doing)

    Instance()
    {
        resizeGlide = true;
        joinContours = true;
        outlines = pageFonts;
        clipboardSet = [](const std::string& text) { oo_port_clip(text.c_str()); };
        writer.painterCalls = [this](const HostOp& h, const DrawOp& op, const DrawNode& n) {
            const json b = op.layer.value("box", json());
            const json box = { { "w", b.is_array() ? b[2] : json(op.rect.w / h.zoom) }, { "h", b.is_array() ? b[3] : json(op.rect.h / h.zoom) } };
            const std::string key = "paint|" + std::to_string(hashText(h.source));
            const std::string out =
                runPainterScript(key, ooidget_ui::paintScript(h.source), json::array({ box, h.state ? *h.state : state, op.layer }).dump(), n.path + "|" + std::to_string(op.layerIndex));
            return json::parse(out.empty() ? "[]" : out, nullptr, false);
        };
        writer.hostState = [this](const HostOp& h) -> json { return h.state ? *h.state : state; };
        writer.fieldImage = [](const json& field, int w, int h, float density) {
            char* url = oo_port_field(field.dump().c_str(), w, h, density);
            if (!url) return std::string();
            std::string out(url);
            free(url);
            return out;
        };
    }

    void adopt(std::shared_ptr<Bundle> b, std::string rootName)
    {
        Embed::adopt(std::move(b), std::move(rootName));
        diff.reset();
    }
    // the device pixels per canvas unit the core lays out on: the frame's scale on the page's devicePixelRatio (oo_device) - a
    // child's box drawn on them, as the window's are on its own (layout.md)
    float devicePixels(float scale) const { return scale * (writer.pixelScale > 0 ? writer.pixelScale : 1); }

    // this frame's changes to the elements the page holds: 1 or 0 for "animating", then the records (SvgWrite.h)
    std::string frameText(float w, float h, float zoom, float scale, double now)
    {
        const json* def = widget(root);
        if (!def) return "0";
        const Frame f = frame(*def, { 0, 0, w, h }, resolver(), zoom, devicePixels(scale), now);
        // (the drawing as large as the root reaches; an application's window, its area filled, as large as that area: what
        // the root draws past itself - a menu - shows there)
        const Rect b = bounds();
        const bool window = fillArea && !fitArea && zoom <= 0;
        return (f.animating ? "1" : "0") + diff.update(f, window ? w : b.x + b.w, window ? h : b.y + b.h, writer, scale);
    }
};

std::string result;
const char* give(std::string s)
{
    result = std::move(s);
    return result.c_str();
}
Instance* of(int h) { return reinterpret_cast<Instance*>(h); }
std::unique_ptr<ooidget::ModuleCalls> modules;   // (the application's, apart from every widget's scripts)
std::string textOf(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }
}

#define OO_API extern "C" EMSCRIPTEN_KEEPALIVE
OO_API const char* oo_resolve(const char* text) { return give(ooidget_ui::resolveComponents(json::parse(text)).components.dump(-1, ' ', false, json::error_handler_t::replace)); }
OO_API const char* oo_plain(const char* text)
{   // ({ components, tokens: a W3C file }: extends, behaviours and every token resolved, for a runtime that has not those steps)
    const json in = json::parse(text);
    const json file = in.value("tokens", json::object());
    const std::vector<std::string> sets = ooidget_ui::themeSets(file, {}, ooidget_ui::writtenKeys(text, "tokens"));
    return give(Core::applyTokens(ooidget_ui::resolveComponents(in["components"]).components, ooidget_ui::resolveTokens(file, sets).values).dump(-1, ' ', false, json::error_handler_t::replace));
}
OO_API const char* oo_tokens_resolve(const char* text)
{   // ({ file, sets }: { values, types, errors }, as TokenResolve.h has them)
    const json in = json::parse(text);
    const auto r = ooidget_ui::resolveTokens(in["file"], in["sets"].get<std::vector<std::string>>());
    return give(json{ { "values", r.values }, { "types", r.types }, { "errors", r.errors } }.dump(-1, ' ', false, json::error_handler_t::replace));
}
OO_API const char* oo_tokens_apply(const char* text)
{
    const json in = json::parse(text);
    return give(Core::applyTokens(in["value"], in["tokens"]).dump(-1, ' ', false, json::error_handler_t::replace));
}
OO_API const char* oo_token_markup(const char* text)
{
    const json in = json::parse(text);
    return give(Core::tokenMarkup(in["text"].get<std::string>(), in["tokens"]));
}
OO_API int oo_length() { return (int)result.size(); }
OO_API int oo_font_add(const char* family, const unsigned char* bytes, int n)
{ return pageFonts->add(family, std::vector<unsigned char>(bytes, bytes + n)); }   // (a face's file: its outlines measure its text)
OO_API const char* oo_faces(const char* text) { return give(facesOf(json::parse(text, nullptr, false)).dump()); }   // (the faces a document names, with their files)
OO_API int oo_new(int measured)
{
    auto* i = new Instance;
    i->clearText = false;
    if (measured) {
        i->measure = &browserMeasure;
        i->writer.measure = &browserSvgMeasure;
    }
    return reinterpret_cast<int>(i);
}
OO_API void oo_page(int h, const char* assetBase, int slot, int primitive, int use)
{
    auto* i = of(h);
    i->writer.assetBase = assetBase;
    i->writer.hooks = { !!slot, !!primitive, !!use };
}
OO_API void oo_delete(int h) { delete of(h); }
OO_API int oo_bundle(const char* text)
{   // (a document read, 0 with the error in oo_result: oo_adopt each widget drawn from it, oo_bundle_free when none is to come)
    try {
        give("");
        return reinterpret_cast<int>(new std::shared_ptr<Bundle>(std::make_shared<Bundle>(json::parse(text), text)));
    } catch (const std::exception& e) {
        give(e.what());
        return 0;
    }
}
OO_API void oo_bundle_free(int b) { delete reinterpret_cast<std::shared_ptr<Bundle>*>(b); }
OO_API void oo_adopt(int h, int b, const char* root)
{
    of(h)->adopt(*reinterpret_cast<std::shared_ptr<Bundle>*>(b), root);
    of(h)->writer.assets = &of(h)->bundle->assets;
}
// ---- an application's module calls (ModuleCalls.h): 1 with the answer in oo_result, 0 with why there
OO_API int oo_modules_add(const char* text)
{   // (a bundle's, in place of any added before)
    try {
        if (ooidget::jsonDeeperThan(text, ooidget::kJsonDepthLimit)) throw std::invalid_argument("JSON nested too deeply");
        modules = std::make_unique<ooidget::ModuleCalls>(json::parse(text));
        give("");
        return 1;
    } catch (const std::exception& e) {
        give(e.what());
        return 0;
    }
}
OO_API void oo_modules_free() { modules.reset(); }
OO_API int oo_module_call(const char* module, const char* fn, const char* argument)
{
    try {
        if (!modules) throw std::invalid_argument("no modules: add them first");
        give(modules->call(module, fn, argument));
        return 1;
    } catch (const std::exception& e) {
        give(e.what());
        return 0;
    }
}
OO_API const char* oo_result() { return result.c_str(); }
OO_API const char* oo_frame(int h, float w, float ht, float zoom, float scale, double now)
{
    try {
        return give(of(h)->frameText(w, ht, zoom, scale, now));
    } catch (const std::exception& e) {
        of(h)->error = e.what();
        return give("0");
    }   // (a bad document: said, and the page keeps what it shows)
}
OO_API const char* oo_list(int h, float w, float ht, float zoom, float scale, double now)
{   // (the spec's form of the draw list)
    auto* i = of(h);
    return give(i->list(w, ht, zoom, i->devicePixels(scale), now).dump(-1, ' ', false, json::error_handler_t::replace));
}
OO_API void oo_fill(int h, int on) { of(h)->fillArea = on; }
OO_API void oo_fit(int h, int on) { of(h)->fitArea = on; }   // (a page's fitted root: layout.md's fit, whatever it says of adapting)
OO_API void oo_occlusion(int h, int on) { of(h)->writer.occlusion = on != 0; }
// the page's device pixels per layout unit (its devicePixelRatio): what dithered gradients (effects.md, Dither) and snapped strokes
// (layers.md, Pixel snap) are made on
OO_API void oo_device(int h, float ratio)
{   // (a change: written anew; the first it is told: as it starts, nothing to write again)
    auto* i = of(h);
    const float was = i->writer.pixelScale;
    if (was == ratio) return;
    i->writer.pixelScale = ratio;
    if (was != 0) i->diff.reset();
}
OO_API int oo_move(int h, float x, float y, double t) { return of(h)->pointerMove(x, y, t); }
OO_API int oo_down(int h, float x, float y, double t) { return of(h)->pointerDown(x, y, t); }
OO_API int oo_up(int h, float x, float y, double t) { return of(h)->pointerUp(x, y, t); }
OO_API int oo_cancel(int h, double t) { return of(h)->pointerCancel(t); }
OO_API int oo_menu(int h, float x, float y, double t) { return of(h)->contextMenu(x, y, t); }
OO_API int oo_wheel(int h, float x, float y, float notches, double t) { return of(h)->wheel(x, y, notches, t); }
OO_API int oo_key(int h, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{ return of(h)->key(KeyEvent{ vk, key, code, !!shift, !!ctrl, !!alt, !!meta }, t); }
OO_API int oo_key_up(int h, int vk, const char* key, const char* code, int shift, int ctrl, int alt, int meta, double t)
{ return of(h)->keyUp(KeyEvent{ vk, key, code, !!shift, !!ctrl, !!alt, !!meta }, t); }
OO_API int oo_focus_left(int h) { return of(h)->takeFocusLeft(); }
OO_API int oo_focus_in(int h, int back) { return of(h)->focusIn(back); }
OO_API void oo_focus_out(int h) { of(h)->focusOut(); }
OO_API int oo_char(int h, int ch, double t) { return of(h)->character((wchar_t)ch, t); }
OO_API int oo_edit(int h, const char* what, double t) { return of(h)->editCommand(what, t); }
OO_API void oo_modifiers(int h, int shift, int ctrl, int alt) { of(h)->setModifiers(shift, ctrl, alt); }
OO_API void oo_button(int h, int button) { of(h)->setButton(button); }
OO_API int oo_takes(int h, float x, float y) { return of(h)->takesInput(x, y); }
OO_API void oo_patch(int h, const char* text) { of(h)->applyPatch(json::parse(text, nullptr, false)); }
OO_API void oo_force(int h, const char* text) { of(h)->force = json::parse(text, nullptr, false); }
OO_API void oo_reset(int h) { of(h)->reset(); }
OO_API void oo_fresh(int h) { of(h)->fresh(); }
OO_API void oo_tokens(int h, const char* text)
{
    of(h)->setTokens(json::parse(text, nullptr, false));
    of(h)->diff.reset();
}   // ({ tokens?, themes? }: what it changes, the rest kept)
OO_API void oo_reduced_motion(int h, int on) { of(h)->reducedMotion = !!on; }
OO_API void oo_slot_fallbacks(int h, int on) { of(h)->slotFallbacks = !!on; }
OO_API void oo_env(int h, const char* text) { of(h)->hostEnv.merge_patch(json::parse(text, nullptr, false)); }
OO_API void oo_glide(int h) { of(h)->startGlide(); }
OO_API int oo_menu_chosen(int h, const char* path, const char* id, double t) { return of(h)->menuChosen(path, json::parse(id, nullptr, false), t); }
OO_API int oo_method(int h, const char* name, const char* args, double t) { return of(h)->method(name, json::parse(args, nullptr, false), t); }
OO_API void oo_profile(int h, int on)
{
    of(h)->clock = on ? Clock([] { return emscripten_get_now(); }) : Clock();
}
OO_API int oo_paste(int h, const char* text, double t) { return of(h)->paste(text, t); }
OO_API int oo_editing_free(int h) { return of(h)->editingFree(); }
OO_API int oo_animating(int h) { return of(h)->animating(); }
OO_API int oo_editing(int h) { return of(h)->editing(); }
OO_API const char* oo_caret(int h)
{   // (the edit's caret as the last frame placed it, [x, y, w, h]; "" none)
    const auto c = of(h)->caretRect();
    return give(c ? textOf({ c->x, c->y, c->w, c->h }) : std::string());
}
OO_API const char* oo_hit(int h, float x, float y)
{
    std::string p;
    return give(of(h)->hit(x, y, p) ? p : std::string());
}
OO_API const char* oo_find_all(int h, const char* key) { return give(textOf(of(h)->found(key ? key : ""))); }
OO_API void oo_draws_menus(int h, int on) { of(h)->drawsMenus = !!on; }
OO_API int oo_select(int h, const char* selection)
{   // (as selection() gives it, or null: 1; one that can't be read: 0, said in the error)
    try {
        of(h)->select(json::parse(selection));
        return 1;
    } catch (const std::exception& e) {
        of(h)->error = e.what();
        return 0;
    }
}
namespace {
// oo_get's longer answers
std::string focusRequestAnswer(Instance& i)
{
    std::string p;
    return i.takeFocusRequest(p) ? textOf(json(p)) : std::string();
}
std::string workAnswer(Instance& i)
{
    json w = i.work();
    const auto& s = i.diff.work;
    w["svgMade"] = s.made;
    w["svgRemoved"] = s.removed;
    w["svgRecords"] = s.records;
    w["svgLive"] = s.live;
    w["interruptsPeak"] = ooidget_ui::Script::peakInterrupts();
    return textOf(w);
}
std::string tooltipAnswer(Instance& i)
{
    std::string t;
    Rect r;
    float beside = -1;
    const bool live = i.tooltipLive(t, r);
    if (!live && !i.tooltip(t, r, &beside)) return {};
    return textOf({ { "text", t }, { "live", live }, { "beside", beside }, { "rect", { r.x, r.y, r.w, r.h } }, { "px", std::clamp(i.pointerX(), r.x, r.x + r.w) } });
}
}
OO_API const char* oo_get(int h, int what)
{   // (what: include/ooidget.h's OoGet, with the page's own 6 - the work counted - and 10 - the profile; not 12, OO_GET_COPIED: the page's
    //  clipboardSet port takes a copy)
    auto* i = of(h);
    switch (what) {
    case 0: return give(textOf(i->state));
    case 1: return give(textOf(json(i->takeCommands())));
    case 2: return give(textOf(i->accessibility()));
    case 3: return give(textOf(i->boxes()));
    case 4: return give(i->error);
    case 5: return give(focusRequestAnswer(*i));
    case 6: return give(workAnswer(*i));
    case 7: return give(tooltipAnswer(*i));
    case 8: return give(i->cursor());
    case 9: return give(textOf(i->tokens));
    case 10: return give(textOf(i->takeProfile()));
    case 11: return give(textOf(i->slots()));
    case 13: return give(textOf(i->selection()));
    case 14: return give(i->selectionText());
    default: return give("");
    }
}

// ---- plugins on the page (plugin/Plugins.h): each plugin its own WebAssembly instance, bridged by wasm/plugins.mjs into
// entry points of this module's table; resolved, ordered and called by the same code as natively
namespace {
ooidget::plugins::Plugins& pagePlugins()
{
    static ooidget::plugins::Plugins p;
    return p;
}
uint32_t pageGrant = OO_CAP_DRAW | OO_CAP_ASSETS;
}
OO_API void oo_plugins_add(int query, int init, int shutdown)
{ pagePlugins().addStatic(reinterpret_cast<OoPluginQuery>(query), reinterpret_cast<OoPluginInit>(init), reinterpret_cast<OoPluginShutdown>(shutdown)); }
OO_API void oo_plugins_start(int grant)
{   // (grant: the capabilities any plugin may have; each gets what it asks of them)
    pageGrant = (uint32_t)grant;
    pagePlugins().start([](const ooidget::plugins::Package& p) { return p.capabilities & pageGrant; });
}
OO_API void oo_plugins_stop() { pagePlugins().stop(); }
OO_API const char* oo_plugins_state()
{
    json packages = json::array();
    for (const auto& p : pagePlugins().packages()) {
        json exts = json::array();
        for (const auto& e : p.extensions) exts.push_back({ { "name", e.name }, { "version", e.version } });
        packages.push_back({ { "id", p.id },
                             { "version", p.version },
                             { "state", ooidget::plugins::stateName(p.state) },
                             { "reason", p.reason },
                             { "extensions", exts },
                             { "inactive", p.inactive },
                             { "granted", p.granted } });
    }
    return give(json{ { "packages", packages }, { "order", pagePlugins().order() } }.dump());
}
OO_API const char* oo_plugins_call(const char* text)
{   // ({ call: function | command | operation | layer | contributions | resolve, ... }: its answer, or null)
    const json in = json::parse(text, nullptr, false);
    auto& P = pagePlugins();
    const std::string call = in.value("call", std::string()), name = in.value("name", std::string());
    std::optional<json> r;
    if (call == "function") r = P.function(name, in.value("args", json::array()));
    else if (call == "command") r = P.command(name, in.value("params", json::object()));
    else if (call == "operation") r = P.operation(name, in.value("inputs", json()), in.value("params", json::object()));
    else if (call == "layer") r = P.layer(name, in.value("layer", json::object()), in.value("w", 0.f), in.value("h", 0.f), in.value("state", json::object()));
    else if (call == "contributions") r = json(P.contributions(name, in.value("input", json())));
    else if (call == "resolve") r = P.resolve(in.value("document", json::object())).toJson();
    return give(r ? r->dump() : std::string("null"));
}
