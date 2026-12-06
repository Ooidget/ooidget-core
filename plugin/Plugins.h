#pragma once
// The plugins of a runtime (ooidget_plugin.h): found, declared, resolved by their extensions' dependencies, initialised in
// order, and called. A plugin is a shared library loaded from a path, or linked into the program and added statically -
// both through the same entry points and checks. The core never depends on any: with none, everything falls back.
#include "Extensions.h"
#include "ooidget_plugin.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ooidget::plugins {

struct ExtensionInfo {
    std::string name, version;
    ext::Definition def;
};

struct Package {
    enum class State { Declared, Loaded, Failed, Missing, Superseded };
    std::string id, version, source;   // (source: its path, or "static")
    std::vector<ExtensionInfo> extensions;
    uint32_t capabilities = 0, granted = 0;
    OoThreads threads = OO_THREADS_MAIN;
    State state = State::Declared;
    std::string reason;   // (why it failed, is missing a dependency, or was superseded)
    std::vector<std::string> inactive;   // (its features off, each "feature: the dependency it lacks")
};

class Plugins {
public:
    using Grant = std::function<uint32_t(const Package&)>;   // (the capabilities granted it; default: draw and assets)
    using Diagnostic = std::function<void(const std::string& package, OoLevel, const std::string& message)>;

    Plugins();
    ~Plugins();
    Plugins(const Plugins&) = delete;
    Plugins& operator=(const Plugins&) = delete;

    // a plugin linked into the program: its entry points
    void addStatic(OoPluginQuery query, OoPluginInit init, OoPluginShutdown shutdown = nullptr);
    // a shared library: false (and a Failed package saying why) when it cannot be loaded or declares nothing for this ABI
    bool addLibrary(const std::filesystem::path& path);
    // every shared library in these folders, in order: the first roots first
    void discover(const std::vector<std::filesystem::path>& roots);

    // resolve and initialise: one provider an extension (the highest version), packages lacking what they require
    // dropped, the rest initialised in dependency order - what they require first, then what they enhance
    void start(const Grant& grant = {});
    void stop();   // (shut down in reverse order, libraries unloaded)

    const std::vector<Package>& packages() const { return packages_; }
    std::vector<std::string> order() const;   // (the extensions, in the order initialised)
    ext::Definitions definitions() const;   // (of every extension a loaded package provides)
    ext::Provided provided() const;   // (each extension provided: its version)
    ext::Resolution resolve(const nlohmann::json& document) const { return ext::resolve(definitions(), provided(), document); }

    // calls into what plugins registered: nullopt when nothing is registered under the name, or the call fails
    std::optional<nlohmann::json> layer(const std::string& kind, const nlohmann::json& layer, float w, float h, const nlohmann::json& state) const;
    std::optional<nlohmann::json> operation(const std::string& name, const nlohmann::json& inputs, const nlohmann::json& params) const;
    std::optional<nlohmann::json> function(const std::string& name, const nlohmann::json& args) const;
    std::optional<nlohmann::json> command(const std::string& name, const nlohmann::json& params) const;
    std::vector<std::string> layerKinds() const;
    std::vector<std::string> functions() const;
    std::vector<std::string> commands() const;
    std::vector<nlohmann::json> editor(const std::string& what) const;   // (an authoring tool's tools, panels, kinds: their descriptions)
    // an extension point's contributions called in turn with the same input: their answers
    std::vector<nlohmann::json> contributions(const std::string& point, const nlohmann::json& input) const;
    bool hasPoint(const std::string& point) const;

    Diagnostic onDiagnostic;

    struct Impl;

private:
    std::vector<Package> packages_;
    std::unique_ptr<Impl> impl_;
};

const char* stateName(Package::State s);

}
