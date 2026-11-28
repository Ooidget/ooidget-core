#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace ooidget::project {
struct ComponentSource {
    std::string name;
    std::filesystem::path file, project;
    bool imported = false;
};

// one line of a doc comment's text: without its indent, its leading "*" (and the space after it) and its trailing space
inline std::string docCommentLine(std::string ln)
{
    size_t k = ln.find_first_not_of(" \t\r");
    ln = k == std::string::npos ? "" : ln.substr(k);
    if (!ln.empty() && ln[0] == '*') ln = ln.substr(ln.size() > 1 && ln[1] == ' ' ? 2 : 1);
    while (!ln.empty() && std::isspace((unsigned char)ln.back())) ln.pop_back();
    return ln;
}

// the doc comment's text doc into j: its "@folder " line as folder, its other lines joined as about
inline void readDocComment(const std::string& doc, nlohmann::json& j)
{
    std::string about;
    size_t a = 0;
    while (a <= doc.size()) {
        size_t b = doc.find('\n', a);
        if (b == std::string::npos) b = doc.size();
        const std::string ln = docCommentLine(doc.substr(a, b - a));
        if (ln.rfind("@folder ", 0) == 0) j["folder"] = ln.substr(8);
        else if (!ln.empty()) about += (about.empty() ? "" : " ") + ln;
        a = b + 1;
    }
    if (!about.empty()) j["about"] = about;
}

inline nlohmann::json componentInteractionSource(const std::string& text)
{
    nlohmann::json j = nlohmann::json::object();
    size_t at = 0;
    while (at < text.size() && std::isspace((unsigned char)text[at])) ++at;
    if (text.compare(at, 3, "/**") == 0) {
        const size_t end = text.find("*/", at);
        readDocComment(text.substr(at + 3, end == std::string::npos ? std::string::npos : end - at - 3), j);
        at = end == std::string::npos ? text.size() : end + 2;
    }
    const size_t ex = text.find("export default", at);
    std::string src = ex == std::string::npos ? text.substr(at) : text.substr(ex + 14);
    const size_t k = src.find_first_not_of(" \t\r\n");
    src = k == std::string::npos ? "" : src.substr(k);
    while (!src.empty() && (std::isspace((unsigned char)src.back()) || src.back() == ';')) src.pop_back();
    j["interaction"] = src;
    return j;
}

inline bool componentSourceName(const std::string& name)
{
    if (name.empty() || name.front() == '/' || name.find('\\') != std::string::npos || name.find(':') != std::string::npos) return false;
    size_t at = 0;
    while (at <= name.size()) {
        const auto end = name.find('/', at);
        const auto part = name.substr(at, end == std::string::npos ? end : end - at);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return true;
}

// the length of a component file's suffix (.interaction.js, .behaviour.js or .json), 0 for any other file
inline size_t componentSuffix(const std::string& filename)
{
    const auto ends = [&](const std::string& suffix) { return filename.size() >= suffix.size() && filename.compare(filename.size() - suffix.size(), suffix.size(), suffix) == 0; };
    return ends(".interaction.js") ? 15 : ends(".behaviour.js") ? 13 : ends(".json") ? 5 : 0;
}

// the project's own components: every component file under its components directory, by its name there
inline std::vector<ComponentSource> ownComponentSources(const std::filesystem::path& project)
{
    namespace fs = std::filesystem;
    std::vector<ComponentSource> result;
    for (const auto& entry : fs::recursive_directory_iterator(project / "components")) {
        if (!entry.is_regular_file()) continue;
        const size_t suffix = componentSuffix(entry.path().filename().string());
        if (!suffix) continue;
        const auto rel = fs::relative(entry.path(), project / "components").generic_string();
        const auto name = rel.substr(0, rel.size() - suffix);
        if (!componentSourceName(name)) throw std::runtime_error("Invalid component name: " + name);
        result.push_back({ name, entry.path(), project, false });
    }
    return result;
}

// the project's project.json, or an empty object when it has none
inline nlohmann::json projectMetadata(const std::filesystem::path& project)
{
    using json = nlohmann::json;
    json metadata = json::object();
    if (std::ifstream file(project / "project.json"); file) {
        metadata = json::parse(file, nullptr, false);
        if (!metadata.is_object()) throw std::runtime_error("Invalid project metadata: " + project.generic_string());
    }
    return metadata;
}

// a component library's path, checked to be relative to the project
inline std::string libraryPath(const nlohmann::json& library)
{
    if (!library.is_object() || !library.contains("path") || !library["path"].is_string()) throw std::runtime_error("Invalid component library");
    const auto path = library["path"].get<std::string>();
    if (path.empty() || path.find(':') != std::string::npos || std::filesystem::u8path(path).is_absolute()) throw std::runtime_error("Library path must be project-relative");
    return path;
}

// the names a component library selects: an explicit, nonempty list of valid names, none twice
inline std::set<std::string> librarySelection(const nlohmann::json& library)
{
    const auto selected = library.find("components");
    if (selected == library.end() || !selected->is_array() || selected->empty()) throw std::runtime_error("Library components must be an explicit nonempty name list");
    std::set<std::string> names;
    for (const auto& value : *selected) {
        if (!value.is_string() || !componentSourceName(value.get<std::string>())) throw std::runtime_error("Invalid library component name");
        if (!names.insert(value.get<std::string>()).second) throw std::runtime_error("Duplicate library selection");
    }
    return names;
}

// the selected components of a library's available ones appended to result, marked imported: each defined once there and
// not already in result
inline void importLibraryComponents(std::vector<ComponentSource>& result, const std::set<std::string>& names, const std::vector<ComponentSource>& available)
{
    for (const auto& name : names) {
        if (std::any_of(result.begin(), result.end(), [&](const auto& source) { return source.name == name; })) throw std::runtime_error("Component defined twice: " + name);
        const auto count = std::count_if(available.begin(), available.end(), [&](const auto& source) { return source.name == name; });
        if (count != 1) throw std::runtime_error(std::string(count ? "Ambiguous" : "Missing") + " library component: " + name);
        auto source = *std::find_if(available.begin(), available.end(), [&](const auto& source) { return source.name == name; });
        source.imported = true;
        result.push_back(std::move(source));
    }
}

// a project's components: its own, then those it selects from its component libraries (each a project, read the same way;
// ancestors: the projects importing this one, a cycle among them an error)
inline std::vector<ComponentSource> projectComponentSources(const std::filesystem::path& directory, std::vector<std::filesystem::path> ancestors = {})
{
    namespace fs = std::filesystem;
    const auto project = fs::canonical(directory);
    for (const auto& parent : ancestors)
        if (fs::equivalent(project, parent)) throw std::runtime_error("Component library cycle: " + project.generic_string());
    ancestors.push_back(project);
    std::vector<ComponentSource> result = ownComponentSources(project);
    const nlohmann::json metadata = projectMetadata(project);
    const auto libraries = metadata.find("componentLibraries");
    if (libraries == metadata.end()) return result;
    if (!libraries->is_array()) throw std::runtime_error("componentLibraries must be an array");
    for (const auto& library : *libraries) {
        const auto path = libraryPath(library);
        const auto names = librarySelection(library);
        const auto available = projectComponentSources(project / fs::u8path(path), ancestors);
        importLibraryComponents(result, names, available);
    }
    return result;
}

inline std::map<std::string, std::filesystem::path> projectResourceSources(const std::filesystem::path& directory, const std::vector<ComponentSource>& components)
{
    namespace fs = std::filesystem;
    std::set<fs::path> owners{ fs::canonical(directory) };
    for (const auto& source : components) owners.insert(source.project);
    std::map<std::string, fs::path> result;
    for (const auto& owner : owners) {
        const auto root = owner / "resources";
        if (!fs::is_directory(root)) continue;
        for (const auto& entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file()) {
                const auto name = fs::relative(entry.path(), root).generic_string();
                const auto [at, added] = result.emplace(name, entry.path());
                if (added || fs::equivalent(at->second, entry.path())) continue;
                bool equal = fs::file_size(at->second) == fs::file_size(entry.path());
                if (equal) {
                    std::ifstream left(at->second, std::ios::binary), right(entry.path(), std::ios::binary);
                    if (!left || !right) throw std::runtime_error("Cannot read resource: " + name);
                    equal = std::equal(std::istreambuf_iterator<char>(left), {}, std::istreambuf_iterator<char>(right), {});
                }
                if (!equal) throw std::runtime_error("Conflicting project resource: " + name);
            }
    }
    return result;
}

inline nlohmann::json readComponentSource(const ComponentSource& source)
{
    std::ifstream input(source.file, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read component: " + source.name);
    if (source.file.extension() != ".json") return componentInteractionSource(std::string(std::istreambuf_iterator<char>(input), {}));
    auto result = nlohmann::json::parse(input);
    if (!result.is_object()) throw std::runtime_error("Invalid component: " + source.name);
    auto module = source.file;
    module.replace_extension(".js");
    if (std::ifstream file(module, std::ios::binary); file) result["module"] = std::string(std::istreambuf_iterator<char>(file), {});
    return result;
}
}
