#pragma once
// Widget behaviour scripts (QuickJS): a page's data can bring JS that decides how its parts move and read - a
// knob's drag to a value, a value to the pointer's angle, a lamp, the text a display shows. Sandboxed as expressions.md's
// Globals has it: no modules, no I/O, no eval or Function, no clock or randomness; a memory cap and a budget per call;
// values cross as JSON data: JSON text, or equivalent fresh values for full views.
//
// A script is one JS expression evaluating to an object of functions, e.g.
//   ({ view(v, w) { return [{ model: "knob_pointer", angle: -148 + 296 * v }] },
//      drag(v, dx, dy, w) { return Math.min(1, Math.max(0, v - dy / 200)) } })
#include <chrono>
#include <functional>
#include <initializer_list>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <vector>
#include <string>
#include <unordered_map>
#include <vector>

struct JSRuntime;
struct JSContext;

namespace ooidget { class ScriptCeiling; }

namespace ooidget_ui {

namespace json_values { class LongStrings; }

// The budget of a call, in QuickJS's interrupts (one each 10000 of its polls, at loops and calls): a count, so the same script
// stops at the same place on every platform and however busy the machine. Past it: stopped, uncatchably, with this error.
inline constexpr unsigned kScriptBudget = 3500;
inline constexpr const char* kScriptBudgetError = "script budget exceeded";
// And its time, for what the count does not bound: a loop that fills large arrays comes to the budget's end only after
// hours (ScriptCeiling.h). Past it: stopped, with this error. Neither holds a getter, setter or proxy a script puts where
// the host itself reads or writes (a function's lookup, has, setGlobal). Far past what a call within its budget takes (most
// measured, objects made all the way to the budget: 0.8 s in a release build, 3.3 s in a debug one).
inline constexpr std::chrono::seconds kScriptCeiling{ 10 };
inline constexpr const char* kScriptCeilingError = "script time exceeded";

class Script {
public:
    Script();
    ~Script();
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;

    // compiles source under key (replacing what was there); false with lastError on a syntax/runtime error
    bool load(const std::string& key, const std::string& source);
    bool loaded(const std::string& key) const { return objects.contains(key); }
    bool has(const std::string& key, const char* fn);
    // Side-effect-free gate: no Proxy descriptor trap or accessor execution.
    bool hasOwnDataFunction(const std::string& key, const char* fn);
    // calls key's fn with argsJson (a JSON array: the arguments); the result as JSON text, "" when it has no such
    // function or the call failed (lastError says why)
    std::string call(const std::string& key, const char* fn, const std::string& argsJson);
    // Fresh full JSON arguments without text serialization; unsupported JSON uses dump/parse.
    // serializedBytes reports only fallback argument text (zero for direct values).
    std::string callValues(const std::string& key, const char* fn, std::initializer_list<const nlohmann::json*> values, size_t* serializedBytes = nullptr);
    // expressions.md's Syntax: an expression's source as the source of a function of params - one expression returned, or a
    // block whose last expression statement is returned (found by compiling, as the web runtime finds it); one that does not
    // parse a function giving undefined, the parser's error in error
    std::string function(const std::string& params, const std::string& src, std::string* error = nullptr);
    // as call, the first argument src compiled here as function(params, src) - kept for the next call - before argsJson's: what
    // a script compiles itself, now that its sandbox has no Function to do it with
    std::string callWith(const std::string& key, const char* fn, const std::string& params, const std::string& src, const std::string& argsJson);
    // as callWith, the arguments after src fresh values as callValues passes them: no JSON text where the key's fn is its own
    std::string callWithValues(const std::string& key, const char* fn, const std::string& params, const std::string& src, std::initializer_list<const nlohmann::json*> values,
                               size_t* serializedBytes = nullptr);
    // an outline's points through key's __edges with no text for them: rows of 4 numbers in, one number a row out (what is no finite
    // number: 0), what it read as JSON text in deps. restJson: the arguments after the rows, a JSON array. False when the call failed
    bool callEdges(const std::string& key, int index, const std::vector<double>& rows, const std::string& restJson, std::vector<double>& out, std::string& deps);
    void setGlobal(const std::string& name, const std::string& json);   // (a value every script sees by that name)
    std::string lastError;   // (the last load's or call's: empty when it went well)
    // a behaviour's source checked as load takes it - its syntax, then that it is an object of functions - its first
    // problem with its line and column in source (1-based; 0 when it has no place); none, an empty message
    struct Problem {
        std::string message;
        int line = 0, column = 0;
    };
    Problem check(const std::string& source);
    bool overBudget() const;   // (the last call past its budget or its time)
    unsigned lastInterrupts() const { return interrupts; }
    static unsigned peakInterrupts();   // (the most any call in this process has used, for calibrating)
    // measure(text, size, family, weight) in a script: the text's width in px, as the host lays it out (a check box's focus
    // rect round its label) at that CSS weight (0, or none given: the face's regular) - the host's to answer; unset, an
    // estimate
    std::function<double(const std::string& text, double size, const std::string& family, int weight)> measure;
    std::chrono::milliseconds ceiling = kScriptCeiling;   // (a call's time: a test's is shorter)
    // capHeight(size, family): the face's cap height in px (text centred optically: its caps in a row's middle, a menu's
    // labels) - the host's to answer; unset, an estimate (0.7 em)
    std::function<double(double size, const std::string& family)> capHeight;
    // An extension's function, PREFIX_NAME.FN(...) in a script: its name and arguments (a JSON array) to its value (JSON
    // text), or nullopt - and then the call is null (the spec's Extensions page). Unset: every such call is null.
    std::function<std::optional<std::string>(const std::string& name, const std::string& argsJson)> extensionCall;
    // the extensions a script may call into, each a global by its name; any function of it called through extensionCall
    void declareExtensions(const std::vector<std::string>& names);

private:
    std::unique_ptr<ooidget::ScriptCeiling> ceiling_;   // (the runtime's: it outlives rt)
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    std::unordered_map<std::string, uint64_t> objects;   // key -> its object (a JSValue, held)
    std::unordered_map<std::string, uint64_t> functions;   // callWith's: params and source -> the function compiled (a JSValue, held)
    std::unique_ptr<json_values::LongStrings> strings_;   // (the long strings handed to calls lately, as ctx holds them)
    bool counting = false;   // (a call running: its interrupts count)
    unsigned interrupts = 0;
    void begin();   // (script about to run: counted and timed afresh, until end)
    void watch();   // (counted and timed from here)
    void end();
    bool late();   // (the call found past its time, though it may have returned: lastError says so)
    static int interrupt(JSRuntime*, void* self);
    std::string exception();
    uint64_t heldFunction(const std::string& params, const std::string& src);   // (callWith's function compiled, kept; 0: it does not compile, lastError why)
    bool compiles(const std::string& source, std::string* error = nullptr);
    std::string invoke(const std::string& key, const char* fn, uint64_t first, const std::string& argsJson, const std::initializer_list<const nlohmann::json*>* values = nullptr,
                       size_t* serializedBytes = nullptr);
};

}
