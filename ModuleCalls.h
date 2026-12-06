// A bundle's code modules called by an application (ooidget.org/spec/app-host, Module calls), for a native host and the
// web's alike: ECMAScript modules in a QuickJS of their own, apart from the components' - without their globals (measure,
// token) or any I/O - and with limits for whole documents.
#pragma once
#include <chrono>
#include <map>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>

namespace ooidget {

// Why a module does not compile: the engine's words ("SyntaxError: ...") and the place, line and column from 1, the
// column in UTF-16 units (an authoring tool's). line 0: the engine names no place (an export of a name nothing declares).
struct ModuleError {
    std::string message;
    int line = 0;
    int column = 0;
};

// source compiled as the ECMAScript module name, and nothing of it run: no top-level statement, so no side effect and no
// loop that never ends. What it imports is not looked for (an unknown module or name is no error here: that is found as a
// module is loaded). Empty: it compiles. Thrown: no runtime. Thread safe (a runtime of its own a call).
std::optional<ModuleError> checkModule(const std::string& name, const std::string& source);

// A call's time (ScriptCeiling.h): a module that never returns fails rather than hang the app.
inline constexpr std::chrono::seconds kModuleCeiling{ 30 };

class ModuleCalls {
public:
    // bundle: a document's JSON (its components' "module" members are the modules). ceiling: a call's time, a test's
    // shorter. Thrown: not an object.
    explicit ModuleCalls(const nlohmann::json& bundle, std::chrono::milliseconds ceiling = kModuleCeiling);
    ~ModuleCalls();
    // module's export fn called with the argument (JSON text): its result as JSON text. Thrown: no such module or
    // function, an argument that is not JSON, or a call that failed (the script's error, its memory or time spent).
    // Not thread safe: a host that calls from several threads lets one at a time in.
    std::string call(const std::string& module, const std::string& fn, const std::string& argument);

private:
    struct Runtime;
    std::map<std::string, std::string> sources;   // (module name -> source; unchanged after construction)
    const std::chrono::milliseconds ceiling;
    std::unique_ptr<Runtime> runtime;   // (made by the first call; the modules evaluated in it stay for the next)
};

}
