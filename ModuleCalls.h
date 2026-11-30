// A bundle's code modules called by an application (ooidget.org/spec/app-host, Module calls), for a native host and the
// web's alike: ECMAScript modules in a QuickJS of their own, apart from the components' - without their globals (measure,
// token) or any I/O - and with limits for whole documents.
#pragma once
#include <map>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace ooidget {

class ModuleCalls {
public:
    // bundle: a document's JSON (its components' "module" members are the modules). Thrown: not an object.
    explicit ModuleCalls(const nlohmann::json& bundle);
    ~ModuleCalls();
    // module's export fn called with the argument (JSON text): its result as JSON text. Thrown: no such module or
    // function, an argument that is not JSON, or a call that failed (the script's error, its memory or time spent).
    // Not thread safe: a host that calls from several threads lets one at a time in.
    std::string call(const std::string& module, const std::string& fn, const std::string& argument);

private:
    struct Runtime;
    std::map<std::string, std::string> sources;   // (module name -> source; unchanged after construction)
    std::unique_ptr<Runtime> runtime;   // (made by the first call; the modules evaluated in it stay for the next)
};

}
