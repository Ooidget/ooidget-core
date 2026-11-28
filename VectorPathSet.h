#pragma once
#include "VectorPath.h"

namespace ooidget::vector_path {
// Control-thread document/preset metadata. No active DSP state or mode indices.
template <size_t Slots> class PathSet {
    static_assert(Slots > 0);
    std::array<nlohmann::json, Slots> slots_{};
    static std::optional<nlohmann::json> canonical(const nlohmann::json& source, std::string* error)
    {
        if (source.is_null()) return nlohmann::json();
        if (!PreparedPath::prepare(source, error)) return std::nullopt;
        nlohmann::json nodes = nlohmann::json::array();
        for (const auto& node : source["nodes"]) {
            nlohmann::json saved = nlohmann::json::object();
            for (const char* key : { "id", "x", "y", "inX", "inY", "outX", "outY" }) saved[key] = node[key];
            nodes.push_back(std::move(saved));
        }
        return nlohmann::json{ { "version", 1 }, { "closed", source["closed"] }, { "nodes", std::move(nodes) } };
    }

public:
    bool empty() const
    {
        return std::all_of(slots_.begin(), slots_.end(), [](const auto& v) { return v.is_null(); });
    }
    nlohmann::json document() const
    {
        nlohmann::json values = nlohmann::json::array();
        for (const auto& model : slots_) values.push_back(model);
        return { { "version", 1 }, { "slots", std::move(values) } };
    }
    bool set(size_t slot, const nlohmann::json& model, std::string* error = nullptr)
    {
        if (error) error->clear();
        if (slot >= Slots) {
            if (error) *error = "Path slot out of range";
            return false;
        }
        auto value = canonical(model, error);
        if (!value) return false;
        slots_[slot] = std::move(*value);
        return true;
    }
    // Validate the whole bank before publishing any entry. Missing legacy data
    // is represented by null and resets every slot to empty.
    bool restore(const nlohmann::json& document, std::string* error = nullptr)
    {
        if (error) error->clear();
        PathSet next;
        if (document.is_null()) {
            *this = std::move(next);
            return true;
        }
        if (!document.is_object() || !document.contains("version") || !document["version"].is_number_integer() || document["version"] != 1 || !document.contains("slots") ||
            !document["slots"].is_array() || document["slots"].size() != Slots) {
            if (error) *error = "Invalid vector path collection";
            return false;
        }
        for (size_t i = 0; i < Slots; ++i)
            if (!next.set(i, document["slots"][i], error)) return false;
        *this = std::move(next);
        return true;
    }
};

// Immutable fixed-storage geometry prepared on the control thread. Hosts may
// transfer this value using their own ownership/publication policy. This class
// itself supplies no synchronization and activates no playback mode.
template <size_t Slots> class PreparedPathSet {
    static_assert(Slots > 0);
    std::array<PreparedPath, Slots> paths_{};

public:
    static constexpr size_t capacity() noexcept { return Slots; }
    const PreparedPath* get(size_t slot) const noexcept { return slot < Slots && paths_[slot].segmentCount() > 0 ? &paths_[slot] : nullptr; }
    bool empty() const noexcept
    {
        return std::all_of(paths_.begin(), paths_.end(), [](const auto& p) { return p.segmentCount() == 0; });
    }
    std::optional<Sample> evaluate(size_t slot, double position) const noexcept
    {
        const auto* path = get(slot);
        return path ? path->evaluate(position) : std::nullopt;
    }
    static std::optional<PreparedPathSet> prepare(const nlohmann::json& source, std::string* error = nullptr)
    {
        PathSet<Slots> validated;
        if (!validated.restore(source, error)) return std::nullopt;
        const auto document = validated.document();
        PreparedPathSet prepared;
        for (size_t slot = 0; slot < Slots; ++slot) {
            const auto& model = document["slots"][slot];
            if (model.is_null()) continue;
            const auto path = PreparedPath::prepare(model, error);
            if (!path) return std::nullopt;
            prepared.paths_[slot] = *path;
        }
        return prepared;
    }
};
}
