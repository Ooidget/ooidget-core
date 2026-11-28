#pragma once
// The core's ExtensionHost (Core.h) answered by a runtime's plugins (Plugins.h): their layer kinds drawn, their functions
// called, the extensions they provide declared to expressions.
#include "Core.h"
#include "Plugins.h"

namespace ooidget::plugins {

struct PluginExtensions final : ooidget::ExtensionHost {
    explicit PluginExtensions(const Plugins& p) : plugins(p) {}
    std::optional<nlohmann::json> layer(const std::string& kind, const nlohmann::json& l, float w, float h, const nlohmann::json& state) override { return plugins.layer(kind, l, w, h, state); }
    std::optional<nlohmann::json> function(const std::string& name, const nlohmann::json& args) override { return plugins.function(name, args); }
    std::vector<std::string> names() const override
    {
        std::vector<std::string> out;
        for (const auto& [n, v] : plugins.provided()) out.push_back(n);
        return out;
    }
    const Plugins& plugins;
};

}
