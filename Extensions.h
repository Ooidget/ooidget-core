#pragma once
// A document's extensions resolved against what the runtime provides (the spec's Extensions page, "Resolving a document's
// extensions"): minimum versions, requires and enhances, features, and legacy spellings read as the current names. The
// core knows no extension by name: what it resolves against comes from the runtime's plugins and the registry's entries.
#include <nlohmann/json.hpp>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ooidget::ext {

struct Dependency { std::string name, version; };   // (version: the minimum, "" any)
struct Definition {
    std::vector<std::string> legacy;   // (its earlier spellings, read as it)
    std::vector<Dependency> needs, enhances;   // (requires: without them it cannot work; enhances: they add features)
    std::map<std::string, std::vector<std::string>> features;   // (a feature: the dependencies it needs)
};
using Definitions = std::map<std::string, Definition>;
using Provided = std::map<std::string, std::string>;   // (an extension the runtime has: its version)

// { name: { legacy?, requires, enhances, features } }, as the registry and the suite's cases write them
Definitions definitionsFromJson(const nlohmann::json& j);

// a version "MAJOR.MINOR" satisfies a minimum: the same major, a minor at least the minimum's; "" is any
bool satisfies(std::string_view provided, std::string_view minimum);

// a name in its current spelling: a legacy one's extension, else itself
std::string spelling(const Definitions& defs, const std::string& name);

struct Status {
    bool supported = false, required = false;
    std::vector<std::string> features;
};   // (features: active ones, sorted)
struct Resolution {
    bool refused = false;
    std::vector<std::string> missing;   // (required extensions unsupported, required features inactive: sorted)
    std::map<std::string, Status> extensions;
    nlohmann::json toJson() const;   // (the suite's form: { refused, missing, extensions })
};
Resolution resolve(const Definitions& defs, const Provided& runtime, const nlohmann::json& document);

// the document with every extension name in its current spelling - its lists and every `extensions` object's keys, at any
// depth; data under both spellings: the current one's
nlohmann::json respell(const Definitions& defs, nlohmann::json document);

}
