#include "WidgetScript.h"
#include "JsonToJs.h"
#include "ScriptCeiling.h"
#include "Trace.h"
#include "ExprTokens.h"
#include <quickjs.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cctype>
#include <cstring>
#include <regex>

namespace ooidget_ui {

namespace { std::atomic<unsigned> peak{ 0 }; }
unsigned Script::peakInterrupts() { return peak.load(std::memory_order_relaxed); }
bool Script::overBudget() const { return interrupts > kScriptBudget || ceiling_->hit(); }
void Script::watch()
{
    counting = true;
    ceiling_->start(ceiling);
}
void Script::begin()
{
    interrupts = 0;
    lastError.clear();
    watch();
}
bool Script::late()
{
    if (!ceiling_->hit()) return false;
    lastError = kScriptCeilingError;
    return true;
}
void Script::end()
{
    counting = false;
    ceiling_->stop();
    unsigned was = peak.load(std::memory_order_relaxed);
    while (interrupts > was && !peak.compare_exchange_weak(was, interrupts, std::memory_order_relaxed)) {}
}

static JSValue measureFn(JSContext* c, JSValue, int argc, JSValue* argv);   // (a script's measure: the host's answer)
static JSValue extensionFn(JSContext* c, JSValue, int argc, JSValue* argv);   // (an extension's function: the host's answer, or null)
static JSValue capHeightFn(JSContext* c, JSValue, int argc, JSValue* argv);   // (and its capHeight)

// expressions.md's globals: token(name, fallback) from env.tokens, and the colour functions (ExprTokens.h's)
namespace {
std::string strArg(JSContext* c, int argc, JSValue* argv, int k)
{
    if (k >= argc) return {};
    const char* t = JS_ToCString(c, argv[k]);
    std::string s = t ? t : "";
    if (t) JS_FreeCString(c, t);
    return s;
}
double numArg(JSContext* c, int argc, JSValue* argv, int k, double fallback)
{
    double v = fallback;
    if (k < argc && !JS_IsUndefined(argv[k])) JS_ToFloat64(c, &v, argv[k]);
    return std::isfinite(v) ? v : fallback;
}
JSValue str(JSContext* c, const std::string& s) { return JS_NewStringLen(c, s.data(), s.size()); }
JSValue tokenFn(JSContext* c, JSValue, int argc, JSValue* argv)
{
    const JSValue fallback = argc > 1 ? JS_DupValue(c, argv[1]) : JS_UNDEFINED;
    std::string name;
    if (argc > 0) {
        size_t length = 0;
        const char* text = JS_ToCStringLen(c, &length, argv[0]);
        if (!text) {
            JS_FreeValue(c, fallback);
            return JS_EXCEPTION;
        }
        name.assign(text, length);
        JS_FreeCString(c, text);
    }
    JSValue g = JS_GetGlobalObject(c), env = JS_GetPropertyStr(c, g, "env");
    JS_FreeValue(c, g);
    if (JS_IsException(env)) {
        JS_FreeValue(c, fallback);
        return env;
    }
    JSValue tokens = JS_IsObject(env) ? JS_GetPropertyStr(c, env, "tokens") : JS_UNDEFINED;
    JS_FreeValue(c, env);
    if (JS_IsException(tokens)) {
        JS_FreeValue(c, fallback);
        return tokens;
    }
    if (!JS_IsObject(tokens)) {
        JS_FreeValue(c, tokens);
        return fallback;
    }
    JSAtom at = json_values::propertyAtom(c, name);
    if (at == JS_ATOM_NULL) {
        JS_FreeValue(c, tokens);
        JS_FreeValue(c, fallback);
        return JS_EXCEPTION;
    }
    const int has = JS_HasProperty(c, tokens, at);
    if (has < 0) {
        JS_FreeAtom(c, at);
        JS_FreeValue(c, tokens);
        JS_FreeValue(c, fallback);
        return JS_EXCEPTION;
    }
    JSValue v = has > 0 ? JS_GetProperty(c, tokens, at) : JS_UNDEFINED;
    JS_FreeAtom(c, at);
    JS_FreeValue(c, tokens);
    if (has > 0) {
        JS_FreeValue(c, fallback);
        return v;
    }
    return fallback;
}
JSValue mixFn(JSContext* c, JSValue, int argc, JSValue* argv)
{
    const std::string space = argc > 3 && !JS_IsUndefined(argv[3]) ? strArg(c, argc, argv, 3) : std::string("oklab");
    return str(c, exprtokens::mix(strArg(c, argc, argv, 0), strArg(c, argc, argv, 1), numArg(c, argc, argv, 2, .5), space));
}
JSValue alphaFn(JSContext* c, JSValue, int argc, JSValue* argv) { return str(c, exprtokens::alpha(strArg(c, argc, argv, 0), numArg(c, argc, argv, 1, 1))); }
JSValue lightenFn(JSContext* c, JSValue, int argc, JSValue* argv) { return str(c, exprtokens::lighten(strArg(c, argc, argv, 0), numArg(c, argc, argv, 1, 0))); }
JSValue darkenFn(JSContext* c, JSValue, int argc, JSValue* argv) { return str(c, exprtokens::darken(strArg(c, argc, argv, 0), numArg(c, argc, argv, 1, 0))); }
JSValue luminanceFn(JSContext* c, JSValue, int argc, JSValue* argv) { return JS_NewFloat64(c, exprtokens::luminance(strArg(c, argc, argv, 0))); }

// expressions.md's Globals: what reaches outside the sandbox or depends on time taken away - eval, Function and the constructor
// every kind of function reaches it by, Math.random, Date.now and today's date (a Date of no arguments an invalid one, as
// @ooidget/web's) - before any script runs. The core compiles what it must itself (Script::callWith), from C++.
const char* kSandbox = R"JS((() => {
  const refused = () => { throw new EvalError('not in the sandbox: code from text') }
  for (const f of [function () {}, function* () {}, async function () {}, async function* () {}])
    Object.defineProperty(Object.getPrototypeOf(f), 'constructor', { value: refused, writable: false, configurable: false })
  const D = Date
  function SafeDate (...a) { return a.length ? new D(...a) : new D(NaN) }
  SafeDate.UTC = D.UTC; SafeDate.parse = D.parse; SafeDate.prototype = D.prototype
  Object.defineProperty(D.prototype, 'constructor', { value: SafeDate, writable: false, configurable: false })
  delete Math.random
  for (const k of ['eval', 'Function', 'Date']) delete globalThis[k]
  Object.defineProperty(globalThis, 'Date', { value: Object.freeze(SafeDate), writable: false, configurable: false })
})())JS";

// statementCuts' code character c at i: brackets nest, and a closing brace, semicolon or line end at the top level cuts after it
void cutAt(char c, size_t i, int& depth, std::vector<size_t>& cuts)
{
    if (c == '(' || c == '[' || c == '{') ++depth;
    else if (c == ')' || c == ']' || c == '}') {
        --depth;
        if (c == '}' && depth == 0) cuts.push_back(i + 1);
    } else if (depth == 0 && (c == ';' || c == '\n')) cuts.push_back(i + 1);
}
// the boundaries after which the rest of a block may be its last expression statement: each top-level line end, semicolon,
// closing brace and line comment's end, outside strings (the web runtime's bodyOf finds the same)
std::vector<size_t> statementCuts(const std::string& src)
{
    std::vector<size_t> cuts;
    int depth = 0;
    char quote = 0;
    for (size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'' || c == '`') {
            quote = c;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') ++i;
            if (depth == 0) cuts.push_back(i + 1);
            continue;
        }
        cutAt(c, i, depth, cuts);
    }
    return cuts;
}
std::string trimmed(std::string s)
{
    const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && space(s.back())) s.pop_back();
    if (!s.empty() && s.back() == ';') s.pop_back();
    while (!s.empty() && space(s.back())) s.pop_back();
    size_t a = 0;
    while (a < s.size() && space(s[a])) ++a;
    return s.substr(a);
}
}

Script::Script() : ceiling_(std::make_unique<ooidget::ScriptCeiling>()), strings_(std::make_unique<json_values::LongStrings>())
{
    rt = ceiling_->newRuntime();
    JS_SetMemoryLimit(rt, 32u << 20);
    JS_SetMaxStackSize(rt, 512u << 10);
    JS_SetInterruptHandler(rt, &Script::interrupt, this);
    ctx = JS_NewContext(rt);   // (the standard built-ins only: no std / os modules, nothing reaches the host)
    JS_SetContextOpaque(ctx, this);   // (but measure: a text's width, the host's answer)
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "measure", JS_NewCFunction(ctx, &measureFn, "measure", 4));
    JS_SetPropertyStr(ctx, g, "__ooExtension", JS_NewCFunction(ctx, &extensionFn, "__ooExtension", 2));
    JS_SetPropertyStr(ctx, g, "capHeight", JS_NewCFunction(ctx, &capHeightFn, "capHeight", 2));
    JS_SetPropertyStr(ctx, g, "token", JS_NewCFunction(ctx, &tokenFn, "token", 2));
    JS_SetPropertyStr(ctx, g, "mix", JS_NewCFunction(ctx, &mixFn, "mix", 4));
    JS_SetPropertyStr(ctx, g, "alpha", JS_NewCFunction(ctx, &alphaFn, "alpha", 2));
    JS_SetPropertyStr(ctx, g, "lighten", JS_NewCFunction(ctx, &lightenFn, "lighten", 2));
    JS_SetPropertyStr(ctx, g, "darken", JS_NewCFunction(ctx, &darkenFn, "darken", 2));
    JS_SetPropertyStr(ctx, g, "luminance", JS_NewCFunction(ctx, &luminanceFn, "luminance", 1));
    JS_FreeValue(ctx, g);
    const JSValue sandboxed = JS_Eval(ctx, kSandbox, std::strlen(kSandbox), "<sandbox>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(sandboxed)) lastError = exception();
    JS_FreeValue(ctx, sandboxed);
}
static JSValue extensionFn(JSContext* c, JSValue, int argc, JSValue* argv)
{
    auto* s = static_cast<Script*>(JS_GetContextOpaque(c));
    std::string name, args = "[]";
    if (argc > 0) {
        if (const char* t = JS_ToCString(c, argv[0])) {
            name = t;
            JS_FreeCString(c, t);
        }
    }
    if (argc > 1) {
        if (const char* t = JS_ToCString(c, argv[1])) {
            args = t;
            JS_FreeCString(c, t);
        }
    }
    const auto r = s && s->extensionCall ? s->extensionCall(name, args) : std::nullopt;
    if (!r) return JS_NULL;
    return JS_ParseJSON(c, r->c_str(), r->size(), "<extension>");
}
void Script::declareExtensions(const std::vector<std::string>& names)
{
    std::string src;
    for (const auto& n : names) {
        bool ok = !n.empty();
        for (const char ch : n) ok = ok && (std::isalnum((unsigned char)ch) || ch == '_');
        if (!ok) continue;   // (a name an extension may have: letters, digits, _ - nothing else reaches the source)
        src += "globalThis." + n + " = new Proxy({}, { get: (_, k) => typeof k === 'string' ? (...a) => __ooExtension('" + n + ".' + k, JSON.stringify(a)) : undefined });\n";
    }
    if (src.empty()) return;
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), "<extensions>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, v);
}
static JSValue measureFn(JSContext* c, JSValue, int argc, JSValue* argv)
{
    auto* s = static_cast<Script*>(JS_GetContextOpaque(c));
    std::string text, family;
    double size = 14;
    if (argc > 0) {
        if (const char* t = JS_ToCString(c, argv[0])) {
            text = t;
            JS_FreeCString(c, t);
        }
    }
    if (argc > 1) JS_ToFloat64(c, &size, argv[1]);
    if (argc > 2) {
        if (const char* f = JS_ToCString(c, argv[2])) {
            family = f;
            JS_FreeCString(c, f);
        }
    }
    const int weight = (int)std::clamp(numArg(c, argc, argv, 3, 0), 0.0, 1000.0);   // (a CSS weight; none: the regular)
    return JS_NewFloat64(c, s && s->measure ? s->measure(text, size, family, weight) : text.size() * size * 0.5);   // (no host: an estimate)
}
static JSValue capHeightFn(JSContext* c, JSValue, int argc, JSValue* argv)
{
    auto* s = static_cast<Script*>(JS_GetContextOpaque(c));
    double size = 14;
    std::string family;
    if (argc > 0) JS_ToFloat64(c, &size, argv[0]);
    if (argc > 1) {
        if (const char* f = JS_ToCString(c, argv[1])) {
            family = f;
            JS_FreeCString(c, f);
        }
    }
    return JS_NewFloat64(c, s && s->capHeight ? s->capHeight(size, family) : size * 0.7);   // (no host: an estimate)
}
Script::~Script()
{
    for (auto* held : { &objects, &functions }) {
        for (auto& [k, v] : *held) JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(v)));
        held->clear();
    }
    if (ctx) strings_->clear(ctx);
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
}
int Script::interrupt(JSRuntime*, void* self)
{
    auto* s = static_cast<Script*>(self);
    return s->counting && (++s->interrupts > kScriptBudget || s->ceiling_->passed()) ? 1 : 0;
}
std::string Script::exception()
{
    const JSValue e = JS_GetException(ctx);
    // (what was thrown made text is the script's code too: on the call's budget and time, or on its own outside a call)
    const bool outside = !counting;
    if (outside) watch();
    const char* s = overBudget() ? nullptr : JS_ToCString(ctx, e);
    const std::string out = interrupts > kScriptBudget ? kScriptBudgetError : ceiling_->hit() ? kScriptCeilingError : s ? s : "error";
    if (s) JS_FreeCString(ctx, s);
    else JS_FreeValue(ctx, JS_GetException(ctx));   // (what making it text threw)
    if (outside) end();
    JS_FreeValue(ctx, e);
    return out;
}
void Script::setGlobal(const std::string& name, const std::string& json)
{
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, name.c_str(), JS_ParseJSON(ctx, json.c_str(), json.size(), "<global>"));
    JS_FreeValue(ctx, g);
}

bool Script::load(const std::string& key, const std::string& source)
{
    if (!ctx) {
        lastError = "no runtime";
        return false;
    }
    if (auto it = objects.find(key); it != objects.end()) {
        JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(it->second)));
        objects.erase(it);
    }
    const std::string wrapped = "(" + source + "\n)";
    begin();
    JSValue v = JS_Eval(ctx, wrapped.c_str(), wrapped.size(), key.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) lastError = exception();
    end();
    if (JS_IsException(v)) return false;
    if (late()) {
        JS_FreeValue(ctx, v);
        return false;
    }
    if (!JS_IsObject(v)) {
        JS_FreeValue(ctx, v);
        lastError = "a script must be an object of functions";
        return false;
    }
    objects[key] = reinterpret_cast<uint64_t>(JS_VALUE_GET_PTR(v));
    return true;
}
Script::Problem Script::check(const std::string& source)
{
    Problem out;
    if (!ctx) {
        out.message = "no runtime";
        return out;
    }
    const std::string wrapped = "(" + source + "\n)";   // (as load wraps it: one character before its first line)
    const JSValue v = JS_Eval(ctx, wrapped.c_str(), wrapped.size(), "behaviour", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(v)) {
        const JSValue e = JS_GetException(ctx);
        if (const char* s = JS_ToCString(ctx, e)) {
            out.message = s;
            JS_FreeCString(ctx, s);
        } else out.message = "error";
        const JSValue st = JS_GetPropertyStr(ctx, e, "stack");
        if (const char* s = JS_ToCString(ctx, st)) {
            static const std::regex at(R"(behaviour:(\d+):(\d+))");
            std::cmatch m;
            if (std::regex_search(s, m, at)) {
                out.line = std::stoi(m[1]);
                out.column = std::stoi(m[2]) - (out.line == 1 ? 1 : 0);
            }
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, st);
        JS_FreeValue(ctx, e);
        if (out.line > 0) out.line = std::min(out.line, 1 + (int)std::count(source.begin(), source.end(), '\n'));   // (an end past the last line: on the last)
        return out;
    }
    JS_FreeValue(ctx, v);
    if (!load("\x01"
              "check",
              source)) {
        out.message = lastError;
        return out;
    }
    return out;
}
bool Script::has(const std::string& key, const char* fn)
{
    auto it = objects.find(key);
    if (it == objects.end()) return false;
    JSValue obj = JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(it->second));
    JSValue f = JS_GetPropertyStr(ctx, obj, fn);
    const bool ok = JS_IsFunction(ctx, f);
    JS_FreeValue(ctx, f);
    return ok;
}
// (a key event read as its name - k == 'Enter', a table's [k], a text's + k - while handlers written for a name alone move to k.key)
static JSValue keyEventName(JSContext* ctx, JSValueConst self, int, JSValueConst*) { return JS_GetPropertyStr(ctx, self, "key"); }

bool Script::compiles(const std::string& source, std::string* error)
{
    const JSValue v = JS_Eval(ctx, source.c_str(), source.size(), "<expression>", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    const bool ok = !JS_IsException(v);
    if (!ok) {
        const std::string e = exception();
        if (error) *error = e;
    }
    JS_FreeValue(ctx, v);
    return ok;
}

std::string Script::function(const std::string& params, const std::string& src, std::string* error)
{
    const std::string head = "(" + params + ") => ";
    std::string why;
    if (std::string one = head + "(" + src + "\n)"; compiles(one, &why)) return one;   // (one expression: most are)
    static const std::regex statement(R"(^(let|const|var|if|for|while|do|switch|try|return|throw|function|class|break|continue)\b)");
    const std::vector<size_t> cuts = statementCuts(src);
    for (auto k = cuts.rbegin(); k != cuts.rend(); ++k) {   // (the latest boundary after which what is left is an expression)
        const std::string last = trimmed(src.substr(*k));
        if (last.empty() || std::regex_search(last, statement)) continue;
        if (std::string body = head + "{ " + src.substr(0, *k) + "\nreturn (" + last + "\n) }"; compiles(body)) return body;
    }
    if (std::string block = head + "{ " + src + "\n}"; compiles(block)) return block;   // (statements with no value: undefined)
    if (error) *error = "an expression that does not parse (" + why + "): " + src;
    return head + "undefined";
}

bool Script::hasOwnDataFunction(const std::string& key, const char* fn)
{
    const auto found = objects.find(key);
    if (found == objects.end()) return false;
    const JSValue object = JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(found->second));
    if (JS_IsProxy(object)) return false;
    const JSAtom atom = JS_NewAtom(ctx, fn);
    if (atom == JS_ATOM_NULL) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return false;
    }
    JSPropertyDescriptor descriptor;
    const int own = JS_GetOwnProperty(ctx, &descriptor, object, atom);
    JS_FreeAtom(ctx, atom);
    if (own < 0) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return false;
    }
    if (!own) return false;
    const bool result = JS_IsUndefined(descriptor.getter) && JS_IsUndefined(descriptor.setter) && JS_IsFunction(ctx, descriptor.value);
    JS_FreeValue(ctx, descriptor.value);
    JS_FreeValue(ctx, descriptor.getter);
    JS_FreeValue(ctx, descriptor.setter);
    return result;
}

namespace {
using JsonValues = std::initializer_list<const nlohmann::json*>;
// whether every value converts straight to a JS value (json_values::supported), none missing
bool convertible(const JsonValues& values, const json_values::LongStrings& strings)
{
    bool supported = true;
    for (const auto* value : values)
        if (!value || !json_values::supported(*value, &strings)) supported = false;
    return supported;
}
// the values as a JS array, converted one by one; an exception when one fails
JSValue convertedArguments(JSContext* ctx, const JsonValues& values, json_values::LongStrings& strings)
{
    JSValue args = JS_NewArray(ctx);
    if (JS_IsException(args)) return args;
    uint32_t index = 0;
    for (const auto* value : values) {
        JSValue item = json_values::convert(ctx, *value, &strings);
        if (JS_IsException(item)) {
            JS_FreeValue(ctx, args);
            return item;
        }
        if (JS_DefinePropertyValueUint32(ctx, args, index++, item, JS_PROP_C_W_E) < 0) {
            JS_FreeValue(ctx, args);
            return JS_EXCEPTION;
        }
    }
    return args;
}
// the values as a JSON array's text (a missing one null), its size in serializedBytes; may throw (the dump)
std::string argumentsText(const JsonValues& values, size_t* serializedBytes)
{
    nlohmann::json array = nlohmann::json::array();
    for (const auto* value : values) array.push_back(value ? *value : nlohmann::json());
    const auto text = array.dump();
    if (serializedBytes) *serializedBytes = text.size();
    return text;
}
// the values as a JS array through JSON text; may throw (the dump)
JSValue textArguments(JSContext* ctx, const JsonValues& values, size_t* serializedBytes)
{
    OOIDGET_UI_TRACE("script.arguments.fallbackText");
    const auto text = argumentsText(values, serializedBytes);
    return JS_ParseJSON(ctx, text.data(), text.size(), "<args>");
}
// args' elements, at most 15, into argv after first (a held function, duplicated; 0 for none): how many argv holds
int64_t spreadArguments(JSContext* ctx, JSValue args, uint64_t first, JSValue* argv)
{
    int64_t n = 0;
    JS_GetLength(ctx, args, &n);
    if (n > 15) n = 15;
    const int at = first ? 1 : 0;
    if (first) argv[0] = JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(first)));
    for (int64_t i = 0; i < n; ++i) argv[at + i] = JS_GetPropertyInt64(ctx, args, i);
    return n + at;
}
// a key handler's event (its second argument) names its key when made a string
void nameKeyEvent(JSContext* ctx, const char* fn, int64_t n, JSValue* argv)
{
    if (n > 1 && JS_IsObject(argv[1]) && std::strcmp(fn, "key") == 0)
        JS_DefinePropertyValueStr(ctx, argv[1], "toString", JS_NewCFunction(ctx, keyEventName, "toString", 0), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}
// a JS string's text (frees nothing); empty for anything else
std::string stringText(JSContext* ctx, JSValue s)
{
    std::string out;
    if (const char* c = JS_IsString(s) ? JS_ToCString(ctx, s) : nullptr) {
        out = c;
        JS_FreeCString(ctx, c);
    }
    return out;
}
}

std::string Script::call(const std::string& key, const char* fn, const std::string& argsJson) { return invoke(key, fn, 0, argsJson); }

std::string Script::callValues(const std::string& key, const char* fn, std::initializer_list<const nlohmann::json*> values, size_t* serializedBytes)
{
    if (serializedBytes) *serializedBytes = 0;
    if (!hasOwnDataFunction(key, fn)) return call(key, fn, argumentsText(values, serializedBytes));
    return invoke(key, fn, 0, {}, &values, serializedBytes);
}

std::string Script::callWith(const std::string& key, const char* fn, const std::string& params, const std::string& src, const std::string& argsJson)
{
    if (!objects.contains(key)) return {};
    const uint64_t held = heldFunction(params, src);
    return held ? invoke(key, fn, held, argsJson) : std::string();
}

std::string Script::callWithValues(const std::string& key, const char* fn, const std::string& params, const std::string& src, std::initializer_list<const nlohmann::json*> values,
                                   size_t* serializedBytes)
{
    if (serializedBytes) *serializedBytes = 0;
    if (!hasOwnDataFunction(key, fn)) return callWith(key, fn, params, src, argumentsText(values, serializedBytes));
    const uint64_t held = heldFunction(params, src);
    return held ? invoke(key, fn, held, {}, &values, serializedBytes) : std::string();
}

uint64_t Script::heldFunction(const std::string& params, const std::string& src)
{
    const std::string id = params + '\n' + src;
    auto it = functions.find(id);
    if (it == functions.end()) {
        if (functions.size() > 4096) {
            for (auto& [k, v] : functions) JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(v)));
            functions.clear();
        }
        const std::string text = function(params, src);
        begin();   // (a source that closes its function's parentheses runs here)
        const JSValue f = JS_Eval(ctx, text.c_str(), text.size(), "<expression>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(f)) lastError = exception();
        end();
        if (!JS_IsFunction(ctx, f)) {
            JS_FreeValue(ctx, f);
            return 0;
        }
        it = functions.emplace(id, reinterpret_cast<uint64_t>(JS_VALUE_GET_PTR(f))).first;
    }
    return it->second;
}

// key's fn called with first (a held function, or 0 for none) then the arguments argsJson holds
std::string Script::invoke(const std::string& key, const char* fn, uint64_t first, const std::string& argsJson, const std::initializer_list<const nlohmann::json*>* values, size_t* serializedBytes)
{
    auto it = objects.find(key);
    if (it == objects.end()) return {};
    JSValue obj = JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(it->second));
    JSValue f = JS_GetPropertyStr(ctx, obj, fn);
    if (!JS_IsFunction(ctx, f)) {
        JS_FreeValue(ctx, f);
        return {};
    }
    const std::string previousError = values ? lastError : std::string();
    const unsigned previousInterrupts = interrupts;
    interrupts = 0;
    lastError.clear();
    JSValue args = JS_UNDEFINED;
    if (values) {
        OOIDGET_UI_TRACE("script.arguments.values");
        if (convertible(*values, *strings_)) args = convertedArguments(ctx, *values, *strings_);
        else {
            try {
                args = textArguments(ctx, *values, serializedBytes);
            } catch (...) {
                lastError = previousError;
                interrupts = previousInterrupts;
                JS_FreeValue(ctx, f);
                throw;
            }
        }
    } else args = JS_ParseJSON(ctx, argsJson.c_str(), argsJson.size(), "<args>");
    if (JS_IsException(args)) {
        lastError = exception();
        JS_FreeValue(ctx, f);
        return {};
    }
    JSValue argv[16];
    const int64_t n = spreadArguments(ctx, args, first, argv);
    nameKeyEvent(ctx, fn, n, argv);
    begin();
    JSValue r = JS_Call(ctx, f, obj, (int)n, argv);
    for (int64_t i = 0; i < n; ++i) JS_FreeValue(ctx, argv[i]);
    JS_FreeValue(ctx, args);
    JS_FreeValue(ctx, f);
    if (JS_IsException(r)) {
        lastError = exception();
        end();
        return {};
    }
    JSValue s = JS_JSONStringify(ctx, r, JS_UNDEFINED, JS_UNDEFINED);   // (a toJSON is script too: still on its budget)
    if (JS_IsException(s)) lastError = exception();
    end();
    JS_FreeValue(ctx, r);
    if (JS_IsException(s)) return {};
    if (late()) {
        JS_FreeValue(ctx, s);
        return {};
    }
    std::string out = stringText(ctx, s);
    JS_FreeValue(ctx, s);
    return out;
}

bool Script::callEdges(const std::string& key, int index, const std::vector<double>& rows, const std::string& restJson, std::vector<double>& out, std::string& deps)
{
    auto it = objects.find(key);
    if (it == objects.end()) return false;
    JSValue obj = JS_MKPTR(JS_TAG_OBJECT, reinterpret_cast<void*>(it->second));
    JSValue f = JS_GetPropertyStr(ctx, obj, "__edges");
    if (!JS_IsFunction(ctx, f)) {
        JS_FreeValue(ctx, f);
        return false;
    }

    interrupts = 0;
    lastError.clear();
    JSValue rest = JS_ParseJSON(ctx, restJson.c_str(), restJson.size(), "<args>");
    if (JS_IsException(rest)) {
        lastError = exception();
        JS_FreeValue(ctx, f);
        return false;
    }
    JSValue pts = JS_NewArray(ctx);
    for (size_t i = 0; i * 4 < rows.size(); ++i) {
        JSValue row = JS_NewArray(ctx);
        for (uint32_t k = 0; k < 4; ++k) JS_SetPropertyUint32(ctx, row, k, JS_NewFloat64(ctx, rows[i * 4 + k]));
        JS_SetPropertyUint32(ctx, pts, (uint32_t)i, row);
    }
    JSValue argv[4] = { JS_NewInt32(ctx, index), pts, JS_GetPropertyUint32(ctx, rest, 0), JS_GetPropertyUint32(ctx, rest, 1) };
    begin();
    JSValue r = JS_Call(ctx, f, obj, 4, argv);
    for (JSValue& a : argv) JS_FreeValue(ctx, a);
    JS_FreeValue(ctx, rest);
    JS_FreeValue(ctx, f);
    if (JS_IsException(r)) {
        lastError = exception();
        end();
        return false;
    }
    JSValue d = JS_GetPropertyStr(ctx, r, "d"), read = JS_GetPropertyStr(ctx, r, "deps");
    JSValue s = JS_JSONStringify(ctx, read, JS_UNDEFINED, JS_UNDEFINED);
    end();
    if (late()) {
        for (const JSValue v : { s, read, d, r }) JS_FreeValue(ctx, v);
        return false;
    }
    int64_t n = 0;
    JS_GetLength(ctx, d, &n);
    out.assign((size_t)std::max<int64_t>(n, 0), 0.0);
    for (int64_t i = 0; i < n; ++i) {
        JSValue v = JS_GetPropertyInt64(ctx, d, i);
        double x = 0;
        JS_ToFloat64(ctx, &x, v);
        JS_FreeValue(ctx, v);
        out[(size_t)i] = std::isfinite(x) ? x : 0;
    }
    deps = stringText(ctx, s);
    JS_FreeValue(ctx, s);
    JS_FreeValue(ctx, read);
    JS_FreeValue(ctx, d);
    JS_FreeValue(ctx, r);
    return true;
}

}
