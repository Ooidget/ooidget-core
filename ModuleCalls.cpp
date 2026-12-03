#include "ModuleCalls.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <quickjs.h>
#include <stdexcept>
#ifdef __EMSCRIPTEN__
#include <cstdlib>
#include <malloc.h>
#elif defined(_WIN32)
#include <windows.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif

namespace ooidget {
namespace {

// A call's limits, far past what a component's script gets (WidgetScript.h): the app calls with whole documents - a
// document of megabytes - which must not fail where a smaller one worked.
constexpr size_t kMemory = size_t{ 512 } << 20;
constexpr size_t kStack = 256u << 10;   // (inside the smallest thread's: macOS's 512 KB)
constexpr std::chrono::seconds kDeadline{ 30 };   // (a module that never returns fails rather than hang the app)
// (a script that recurses deep - a typesetter's, a parser's - gets what its thread has to give, up to this, less a
// margin for the engine's own frames past its check)
constexpr size_t kMostStack = size_t{ 4 } << 20;
constexpr size_t kStackMargin = 128u << 10;

// the stack the calling thread has left, below here; 0 where it cannot be told (Emscripten's is fixed when built)
size_t stackLeft()
{
    const char here = 0;
    const auto at = reinterpret_cast<uintptr_t>(&here);
    uintptr_t lowest = 0;
#if defined(_WIN32)
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    lowest = low;
#elif defined(__APPLE__)
    const pthread_t self = pthread_self();
    lowest = reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(self)) - pthread_get_stacksize_np(self);
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
    pthread_attr_t attributes;
    if (pthread_getattr_np(pthread_self(), &attributes) == 0) {
        void* base = nullptr;
        size_t size = 0;
        if (pthread_attr_getstack(&attributes, &base, &size) == 0) lowest = reinterpret_cast<uintptr_t>(base);
        pthread_attr_destroy(&attributes);
    }
#endif
    return lowest && at > lowest ? at - lowest : 0;
}

// QuickJS counts what it holds by the allocator's word on each block's size, which it does not know to ask Emscripten's:
// there the memory limit would hold for one allocation alone, so the runtime is given an allocator that says
JSRuntime* newRuntime()
{
#ifdef __EMSCRIPTEN__
    static const JSMallocFunctions functions = { [](void*, size_t n, size_t size) { return std::calloc(n, size); }, [](void*, size_t size) { return std::malloc(size); },
                                                 [](void*, void* p) { std::free(p); }, [](void*, void* p, size_t size) { return std::realloc(p, size); },
                                                 [](const void* p) { return malloc_usable_size(const_cast<void*>(p)); } };
    return JS_NewRuntime2(&functions, nullptr);
#else
    return JS_NewRuntime();
#endif
}

// the calling thread's stack, as far as a script may use it
void takeStack(JSRuntime* rt)
{
    JS_UpdateStackTop(rt);
    const size_t room = stackLeft();
    JS_SetMaxStackSize(rt, room > kStack + kStackMargin ? std::min(room - kStackMargin, kMostStack) : kStack);
}

// a JSValue freed with its scope
struct Value {
    JSContext* c;
    JSValue v;
    Value(JSContext* context, JSValue value) : c(context), v(value) {}
    ~Value() { JS_FreeValue(c, v); }
    void reset()
    {
        JS_FreeValue(c, v);
        v = JS_UNDEFINED;
    }
    Value(const Value&) = delete;
    Value& operator=(const Value&) = delete;
};

std::string textOf(JSContext* c, JSValueConst v)
{
    size_t length = 0;
    const char* text = JS_ToCStringLen(c, &length, v);
    if (!text) {
        JS_FreeValue(c, JS_GetException(c));
        return "(unreadable)";
    }
    std::string out(text, length);
    JS_FreeCString(c, text);
    return out;
}

}

struct ModuleCalls::Runtime {
    const std::map<std::string, std::string>& sources;
    JSRuntime* rt = newRuntime();
    JSContext* c = nullptr;
    std::chrono::steady_clock::time_point until;

    explicit Runtime(const std::map<std::string, std::string>& modules) : sources(modules)
    {
        if (rt) c = JS_NewContext(rt);   // (the standard built-ins only: no std / os modules, nothing reaches the host)
        if (!c) {
            if (rt) JS_FreeRuntime(rt);
            throw std::runtime_error("no script runtime");
        }
        JS_SetMemoryLimit(rt, kMemory);
        JS_SetModuleLoaderFunc(rt, nullptr, &load, this);
        JS_SetInterruptHandler(rt, [](JSRuntime*, void* self) { return std::chrono::steady_clock::now() > static_cast<Runtime*>(self)->until ? 1 : 0; }, this);
    }
    ~Runtime()
    {
        JS_FreeContext(c);
        JS_FreeRuntime(rt);
    }
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // a module by the name an import (or a call) gives it, ".js" or not
    static JSModuleDef* load(JSContext* c, const char* name, void* self)
    {
        std::string key = name;
        if (key.ends_with(".js")) key.resize(key.size() - 3);
        const auto& sources = static_cast<Runtime*>(self)->sources;
        const auto found = sources.find(key);
        if (found == sources.end()) {
            JS_ThrowReferenceError(c, "the bundle has no module %s", key.c_str());
            return nullptr;
        }
        const JSValue compiled = JS_Eval(c, found->second.c_str(), found->second.size(), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(compiled)) return nullptr;
        auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled));
        JS_FreeValue(c, compiled);   // (the context keeps the module)
        return module;
    }

    // why a call failed: its memory or time spent said as such (out of memory, QuickJS may have none left for an error
    // to name it: null)
    std::string why(JSValueConst error)
    {
        if (std::chrono::steady_clock::now() > until) return "stopped: it took over " + std::to_string(kDeadline.count()) + " s";
        const std::string text = JS_IsNull(error) ? "out of memory" : textOf(c, error);
        if (text.find("out of memory") == std::string::npos) return text;
        return "out of memory: the text needs more than the " + std::to_string(kMemory >> 20) + " MB a call has";
    }

    [[noreturn]] void fail(const std::string& what, JSValue error)
    {
        const Value held(c, error);
        throw std::runtime_error(what + ": " + why(held.v));
    }

    // value, thrown with the script's error when it is an exception
    JSValue checked(const std::string& what, JSValue value)
    {
        if (JS_IsException(value)) fail(what, JS_GetException(c));
        return value;
    }

    // the module's exports (loaded and evaluated the first time)
    JSValue exports(const std::string& module)
    {
        const Value promise(c, checked(module, JS_LoadModule(c, "", module.c_str())));
        JSContext* ran = nullptr;
        while (JS_ExecutePendingJob(rt, &ran) > 0) {}
        if (JS_PromiseState(c, promise.v) != JS_PROMISE_FULFILLED) fail(module, JS_PromiseResult(c, promise.v));
        return JS_PromiseResult(c, promise.v);
    }

    std::string call(const std::string& module, const std::string& fn, const std::string& argument)
    {
        takeStack(rt);
        until = std::chrono::steady_clock::now() + kDeadline;
        const std::string name = module + "#" + fn;
        const Value ns(c, exports(module));
        const Value function(c, checked(name, JS_GetPropertyStr(c, ns.v, fn.c_str())));
        if (!JS_IsFunction(c, function.v)) throw std::invalid_argument("the module " + module + " exports no function " + fn);
        const Value value(c, checked(name, JS_ParseJSON(c, argument.c_str(), argument.size(), "<argument>")));
        Value result(c, checked(name, JS_Call(c, function.v, JS_UNDEFINED, 1, const_cast<JSValue*>(&value.v))));
        const Value json(c, checked(name, JS_JSONStringify(c, result.v, JS_UNDEFINED, JS_UNDEFINED)));
        result.reset();   // (the tree let go of before its text is copied)
        if (!JS_IsString(json.v)) throw std::runtime_error(name + " returned no value JSON can hold");
        return textOf(c, json.v);
    }
};

namespace {

// what a check's imports resolve to: a module of nothing, never initialised. The names taken from it are looked for only
// as a module is linked, which a check never does.
JSModuleDef* standIn(JSContext* c, const char* name, void*)
{
    return JS_NewCModule(c, name, [](JSContext*, JSModuleDef*) { return 0; });
}

// a runtime for one check, freed with its scope
struct Compiler {
    JSRuntime* rt = newRuntime();
    JSContext* c = rt ? JS_NewContext(rt) : nullptr;
    Compiler()
    {
        if (!c) {
            if (rt) JS_FreeRuntime(rt);
            throw std::runtime_error("no script runtime");
        }
        JS_SetMemoryLimit(rt, kMemory);
        takeStack(rt);
        JS_SetModuleLoaderFunc(rt, nullptr, &standIn, nullptr);
    }
    ~Compiler()
    {
        JS_FreeContext(c);
        JS_FreeRuntime(rt);
    }
    Compiler(const Compiler&) = delete;
    Compiler& operator=(const Compiler&) = delete;
};

// where line (from 1) of source starts, its lines ended as the engine counts them: "\n", "\r\n" or "\r"
size_t lineStart(const std::string& source, int line)
{
    size_t at = 0;
    while (line > 1) {
        const size_t end = source.find_first_of("\r\n", at);
        if (end == std::string::npos) return source.size();
        at = end + (source.compare(end, 2, "\r\n") == 0 ? 2 : 1);
        --line;
    }
    return at;
}

// the engine's column - bytes into the line, from 1 - in UTF-16 units, from 1
int utf16Column(const std::string& source, int line, int column)
{
    const size_t start = lineStart(source, line);
    const size_t end = std::min(source.size(), start + static_cast<size_t>(std::max(column, 1) - 1));
    int units = 1;
    for (size_t at = start; at < end; ++at) {
        const auto byte = static_cast<unsigned char>(source[at]);
        if ((byte & 0xC0) != 0x80) units += byte >= 0xF0 ? 2 : 1;   // (past U+FFFF: a surrogate pair)
    }
    return units;
}

// the number text holds, whole; 0 when it holds none
int numberIn(std::string_view text)
{
    int out = 0;
    const auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), out);
    return failed == std::errc() && end == text.data() + text.size() ? out : 0;
}

// the place a parse error's stack begins with, "    at <name>:<line>:<column>", put in out
void place(const std::string& stack, const std::string& name, const std::string& source, ModuleError& out)
{
    const std::string head = "    at " + name + ":";
    if (!stack.starts_with(head)) return;
    const std::string_view rest = std::string_view(stack).substr(head.size(), stack.find('\n', head.size()) - head.size());
    const size_t colon = rest.find(':');
    if (colon == std::string_view::npos) return;
    const int line = numberIn(rest.substr(0, colon));
    const int column = numberIn(rest.substr(colon + 1));
    if (line < 1 || column < 1) return;
    out.line = line;
    out.column = utf16Column(source, line, column);
}

}

std::optional<ModuleError> checkModule(const std::string& name, const std::string& source)
{
    const Compiler engine;
    JSContext* c = engine.c;
    const Value compiled(c, JS_Eval(c, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY));
    if (!JS_IsException(compiled.v)) return std::nullopt;   // (the context keeps the module: freed with it)
    const Value error(c, JS_GetException(c));
    ModuleError out{ JS_IsNull(error.v) ? "out of memory" : textOf(c, error.v) };
    if (JS_IsError(error.v)) {
        const Value stack(c, JS_GetPropertyStr(c, error.v, "stack"));
        if (JS_IsString(stack.v)) place(textOf(c, stack.v), name, source, out);
    }
    return out;
}

ModuleCalls::ModuleCalls(const nlohmann::json& bundle)
{
    if (!bundle.is_object()) throw std::invalid_argument("a bundle is a JSON object");
    const auto components = bundle.value("components", nlohmann::json::object());
    for (const auto& [name, component] : components.items())
        if (component.is_object() && component.contains("module") && component["module"].is_string()) sources[name] = component["module"].get<std::string>();
}

ModuleCalls::~ModuleCalls() = default;

std::string ModuleCalls::call(const std::string& module, const std::string& fn, const std::string& argument)
{
    if (!runtime) runtime = std::make_unique<Runtime>(sources);
    try {
        std::string result = runtime->call(module, fn, argument);
        JS_RunGC(runtime->rt);   // (what the call left in cycles freed now, not kept till the next)
        return result;
    } catch (...) {
        runtime.reset();   // (a failed call - its memory spent, perhaps - leaves nothing behind: the next starts afresh)
        throw;
    }
}

}
