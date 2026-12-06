#include "Plugins.h"
#include <algorithm>
#include <set>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

struct OoBuffer { std::string data; };

namespace ooidget::plugins {
using json = nlohmann::json;
namespace fs = std::filesystem;

const char* stateName(Package::State s)
{
    switch (s) {
    case Package::State::Declared: return "declared";
    case Package::State::Loaded: return "loaded";
    case Package::State::Failed: return "failed";
    case Package::State::Missing: return "missing a dependency";
    case Package::State::Superseded: return "superseded";
    }
    return "?";
}

namespace {
#ifdef _WIN32
using Library = HMODULE;
// (what it links found beside it first - a package's own libraries - then where the system looks)
Library openLibrary(const fs::path& p) { return LoadLibraryExW(fs::absolute(p).wstring().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS); }
void* symbol(Library l, const char* n) { return reinterpret_cast<void*>(GetProcAddress(l, n)); }
void closeLibrary(Library l) { FreeLibrary(l); }
const char* const kLibraryExt = ".dll";
#else
using Library = void*;
Library openLibrary(const fs::path& p) { return dlopen(p.string().c_str(), RTLD_NOW | RTLD_LOCAL); }
void* symbol(Library l, const char* n) { return dlsym(l, n); }
void closeLibrary(Library l) { dlclose(l); }
#ifdef __APPLE__
const char* const kLibraryExt = ".dylib";
#else
const char* const kLibraryExt = ".so";
#endif
#endif

const char* str(const char* s) { return s ? s : ""; }

// a's major.minor.patch above b's
bool newer(const std::string& a, const std::string& b)
{
    const auto parts = [](const std::string& v) {
        std::vector<int> out;
        size_t i = 0;
        while (i <= v.size()) {
            const size_t d = v.find('.', i);
            out.push_back(std::atoi(v.substr(i, d - i).c_str()));
            if (d == std::string::npos) break;
            i = d + 1;
        }
        return out;
    };
    return parts(a) > parts(b);
}

// a name an extension adds: itself, or itself, ".", a suffix
bool owns(const std::string& ext, const std::string& name) { return name == ext || (name.size() > ext.size() + 1 && name.compare(0, ext.size(), ext) == 0 && name[ext.size()] == '.'); }
}

template <class Fn> struct Entry {
    std::string extension;
    Fn fn = nullptr;
    void* self = nullptr;
    size_t package = 0;
};

struct Plugins::Impl {
    struct Plugin {
        OoPluginQuery query = nullptr;
        OoPluginInit init = nullptr;
        OoPluginShutdown shutdown = nullptr;
        Library library{};
        const OoPluginInfo* info = nullptr;
        // what the host gives it: tables whose first argument leads back here
        OoHost host{};
        OoRegistry registry{};
        OoPoints points{};
        Plugins* owner = nullptr;
        size_t index = 0;
        bool initialised = false;
    };
    std::vector<std::unique_ptr<Plugin>> plugins;   // (one a package, same index)
    std::vector<std::string> order;   // (extensions initialised, in order)
    std::map<std::string, size_t> provider;   // (an extension: the package providing it)
    std::map<std::string, Entry<OoLayerFn>> layers;
    std::map<std::string, Entry<OoOperationFn>> operations;
    std::map<std::string, Entry<OoFunctionFn>> functions;
    std::map<std::string, Entry<OoCommandFn>> commands;
    std::map<std::string, Entry<OoImportFn>> importers;
    std::map<std::string, Entry<OoExportFn>> exporters;
    std::map<std::string, std::string> points;   // (a point: the extension that opened it)
    std::map<std::string, std::vector<Entry<OoContributionFn>>> contributions;
    std::vector<Entry<OoPeerReadyFn>> peerReady;   // (an extension, told of each present one it depends on)
    std::map<std::string, std::vector<json>> editor;

    // every registration of a package taken back
    void forget(size_t package)
    {
        const auto drop = [&](auto& table) {
            for (auto it = table.begin(); it != table.end();) it = it->second.package == package ? table.erase(it) : std::next(it);
        };
        drop(layers);
        drop(operations);
        drop(functions);
        drop(commands);
        drop(importers);
        drop(exporters);
        for (auto& [k, list] : contributions) list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& e) { return e.package == package; }), list.end());
        peerReady.erase(std::remove_if(peerReady.begin(), peerReady.end(), [&](const auto& e) { return e.package == package; }), peerReady.end());
        for (auto& [k, list] : editor) list.erase(std::remove_if(list.begin(), list.end(), [&](const json& d) { return d.value("package", size_t(-1)) == package; }), list.end());
    }

    // start's steps, in order: providers chosen, the rest superseded, what lacks a requirement dropped, features off
    // where theirs are absent; then each package in dependency order bound (host, registry, points) and initialised,
    // and its peers told
    std::map<std::string, size_t> chooseProviders(const std::vector<Package>& packages) const;
    static void supersede(std::vector<Package>& packages, std::map<std::string, size_t>& best);
    static void dropMissing(std::vector<Package>& packages, const std::map<std::string, size_t>& best);
    void disableFeatures(std::vector<Package>& packages) const;
    std::vector<size_t> loadOrder(const std::vector<Package>& packages);
    static void bindHost(Plugin& pl, uint32_t granted);
    static void bindRegistry(Plugin& pl);
    static void bindHooks(Plugin& pl);
    static void bindPoints(Plugin& pl);
    void initialise(Package& p, Plugin& pl, size_t i);
    void tellPeers(const std::vector<Package>& packages, const std::set<size_t>& started) const;
};

namespace {
using Plugin = Plugins::Impl::Plugin;
Plugin& of(void* p) { return *static_cast<Plugin*>(p); }
}

Plugins::Plugins() : impl_(std::make_unique<Impl>()) {}
Plugins::~Plugins() { stop(); }

namespace {
// its declaration copied: what it says it is, before anything of it runs
Package declare(const OoPluginInfo& info, std::string source)
{
    Package p;
    p.source = std::move(source);
    p.id = str(info.id);
    p.version = str(info.version);
    p.capabilities = info.capabilities;
    p.threads = info.threads;
    for (size_t i = 0; i < info.extensions_count; ++i) {
        const OoExtensionInfo& e = info.extensions[i];
        ExtensionInfo x;
        x.name = str(e.name);
        x.version = str(e.version);
        for (size_t d = 0; d < e.dependencies_count; ++d) {
            const OoDependency& dep = e.dependencies[d];
            (dep.kind == OO_ENHANCES ? x.def.enhances : x.def.needs).push_back({ str(dep.name), str(dep.version) });
        }
        for (size_t f = 0; f < e.features_count; ++f) {
            auto& needs = x.def.features[str(e.features[f].name)];
            for (size_t n = 0; n < e.features[f].needs_count; ++n) needs.push_back(str(e.features[f].needs[n]));
        }
        p.extensions.push_back(std::move(x));
    }
    return p;
}
}

void Plugins::addStatic(OoPluginQuery query, OoPluginInit init, OoPluginShutdown shutdown)
{
    auto pl = std::make_unique<Impl::Plugin>();
    pl->query = query;
    pl->init = init;
    pl->shutdown = shutdown;
    pl->info = query ? query(OO_PLUGIN_ABI_MAJOR) : nullptr;
    Package p = pl->info ? declare(*pl->info, "static") : Package{};
    if (!pl->info) {
        p.source = "static";
        p.state = Package::State::Failed;
        p.reason = "declares nothing for ABI " + std::to_string(OO_PLUGIN_ABI_MAJOR);
    }
    packages_.push_back(std::move(p));
    impl_->plugins.push_back(std::move(pl));
}

bool Plugins::addLibrary(const fs::path& path)
{
    auto pl = std::make_unique<Impl::Plugin>();
    Package p;
    p.source = path.string();
    const auto fail = [&](std::string why) {
        p.state = Package::State::Failed;
        p.reason = std::move(why);
        packages_.push_back(std::move(p));
        impl_->plugins.push_back(std::move(pl));
        return false;
    };
    pl->library = openLibrary(path);
    if (!pl->library) return fail("not a library this program can load");
    pl->query = reinterpret_cast<OoPluginQuery>(symbol(pl->library, OO_PLUGIN_QUERY_SYMBOL));
    pl->init = reinterpret_cast<OoPluginInit>(symbol(pl->library, OO_PLUGIN_INIT_SYMBOL));
    pl->shutdown = reinterpret_cast<OoPluginShutdown>(symbol(pl->library, OO_PLUGIN_SHUTDOWN_SYMBOL));
    if (!pl->query || !pl->init) return fail("exports no oo_plugin_query and oo_plugin_init");
    pl->info = pl->query(OO_PLUGIN_ABI_MAJOR);
    if (!pl->info || pl->info->size < sizeof(OoPluginInfo) - sizeof(OoThreads) || pl->info->abi_major != OO_PLUGIN_ABI_MAJOR)
        return fail("declares nothing for ABI " + std::to_string(OO_PLUGIN_ABI_MAJOR));
    Package d = declare(*pl->info, p.source);
    packages_.push_back(std::move(d));
    impl_->plugins.push_back(std::move(pl));
    return true;
}

void Plugins::discover(const std::vector<fs::path>& roots)
{
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        std::vector<fs::path> found;
        for (const auto& e : fs::directory_iterator(root, ec))
            if (e.is_regular_file() && e.path().extension() == kLibraryExt) found.push_back(e.path());
        std::sort(found.begin(), found.end());
        for (const auto& f : found) addLibrary(f);
    }
}

namespace {
// the registry's calls: each checks that the calling plugin declares `extension` and that the name is that extension's
template <class Fn>
OoStatus put(void* r, const char* extension, const char* name, Fn fn, void* self, std::map<std::string, Entry<Fn>> Plugins::Impl::* table, Plugins::Impl& impl, const std::vector<Package>& packages)
{
    Plugin& pl = of(r);
    const std::string e = str(extension), n = str(name);
    const auto& exts = packages[pl.index].extensions;
    if (!fn || std::none_of(exts.begin(), exts.end(), [&](const ExtensionInfo& x) { return x.name == e; }) || !owns(e, n)) return OO_DENIED;
    if ((impl.*table).count(n)) return OO_DENIED;
    (impl.*table)[n] = { e, fn, self, pl.index };
    return OO_OK;
}
bool declares(const Package& p, const std::string& e)
{
    return std::any_of(p.extensions.begin(), p.extensions.end(), [&](const ExtensionInfo& x) { return x.name == e; });
}
const ExtensionInfo* infoOf(const Package& p, const std::string& e)
{
    for (const auto& x : p.extensions)
        if (x.name == e) return &x;
    return nullptr;
}
}

// one provider an extension: one already loaded (a start after another), else the highest version, the first found on a tie
std::map<std::string, size_t> Plugins::Impl::chooseProviders(const std::vector<Package>& packages) const
{
    std::map<std::string, size_t> best;
    for (const auto& [n, i] : provider) best[n] = i;
    for (size_t i = 0; i < packages.size(); ++i) {
        if (packages[i].state != Package::State::Declared) continue;
        for (const auto& e : packages[i].extensions) {
            const auto it = best.find(e.name);
            if (it == best.end()) {
                best[e.name] = i;
                continue;
            }
            if (packages[it->second].state == Package::State::Loaded) continue;
            const auto& other = *infoOf(packages[it->second], e.name);
            if (newer(e.version, other.version)) it->second = i;
        }
    }
    return best;
}

// a declared package any of whose extensions another provides: superseded
void Plugins::Impl::supersede(std::vector<Package>& packages, std::map<std::string, size_t>& best)
{
    for (size_t i = 0; i < packages.size(); ++i) {
        if (packages[i].state != Package::State::Declared) continue;
        for (const auto& e : packages[i].extensions)
            if (best[e.name] != i) {
                packages[i].state = Package::State::Superseded;
                packages[i].reason = e.name + " is provided by " + packages[best[e.name]].id + " " + packages[best[e.name]].version;
                break;
            }
    }
}

// what each requires, present at its minimum - dropped until nothing more is
void Plugins::Impl::dropMissing(std::vector<Package>& packages, const std::map<std::string, size_t>& best)
{
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < packages.size(); ++i) {
            Package& p = packages[i];
            if (p.state != Package::State::Declared) continue;
            for (const auto& e : p.extensions)
                for (const auto& r : e.def.needs) {
                    const auto it = best.find(r.name);
                    const bool ok = it != best.end() && (packages[it->second].state == Package::State::Declared || packages[it->second].state == Package::State::Loaded) &&
                                    ext::satisfies(infoOf(packages[it->second], r.name)->version, r.version);
                    if (!ok && p.state == Package::State::Declared) {
                        p.state = Package::State::Missing;
                        p.reason = e.name + " requires " + r.name + " " + r.version;
                        changed = true;
                    }
                }
        }
    }
}

// features off where what they need is absent
void Plugins::Impl::disableFeatures(std::vector<Package>& packages) const
{
    const auto present = [&](const std::string& n, const std::string& minimum) {
        const auto it = provider.find(n);
        return it != provider.end() && ext::satisfies(infoOf(packages[it->second], n)->version, minimum);
    };
    for (auto& p : packages) {
        if (p.state != Package::State::Declared) continue;
        for (const auto& e : p.extensions)
            for (const auto& [f, needs] : e.def.features)
                for (const auto& d : needs) {
                    std::string minimum;
                    for (const auto* l : { &e.def.needs, &e.def.enhances })
                        for (const auto& x : *l)
                            if (x.name == d) minimum = x.version;
                    if (!present(d, minimum)) {
                        p.inactive.push_back(f + ": " + d + " " + minimum + " absent");
                        break;
                    }
                }
    }
}

// order: a package after those whose extensions it requires, then after those it enhances (an enhancement both ways:
// by the order found, and each told on_peer_ready once all are in). The declared ones alone: what an earlier start
// loaded is placed for the order, not started again
std::vector<size_t> Plugins::Impl::loadOrder(const std::vector<Package>& packages)
{
    std::vector<size_t> sequence;
    std::set<size_t> placed, visiting;
    std::function<void(size_t)> place = [&](size_t i) {
        if (placed.count(i) || visiting.count(i)) return;
        visiting.insert(i);
        for (const auto& e : packages[i].extensions) {
            for (const auto& r : e.def.needs)
                if (provider.count(r.name)) place(provider[r.name]);
            for (const auto& r : e.def.enhances)
                if (provider.count(r.name)) place(provider[r.name]);
        }
        visiting.erase(i);
        placed.insert(i);
        sequence.push_back(i);
    };
    for (size_t i = 0; i < packages.size(); ++i)
        if (packages[i].state == Package::State::Declared) place(i);
    std::erase_if(sequence, [&](size_t i) { return packages[i].state != Package::State::Declared; });
    return sequence;
}

// what the host gives a plugin: its buffers, diagnostics, the extensions present and (when granted) assets
void Plugins::Impl::bindHost(Plugin& pl, uint32_t granted)
{
    pl.host = { sizeof(OoHost),
                OO_PLUGIN_ABI_MAJOR,
                OO_PLUGIN_ABI_MINOR,
                granted,
                &pl,
                [](void*, OoBuffer* out, const char* data, size_t length) {
                    if (out) out->data.assign(data ? data : "", data ? length : 0);
                },
                [](void* h, OoLevel level, const char* message) {
                    Plugin& q = of(h);
                    if (q.owner->onDiagnostic) q.owner->onDiagnostic(q.owner->packages_[q.index].id, level, str(message));
                },
                [](void* h, const char* extension, OoBuffer* out) -> OoStatus {
                    Plugin& q = of(h);
                    const auto& prov = q.owner->impl_->provider;
                    const auto it = prov.find(str(extension));
                    if (it == prov.end() || !q.owner->impl_->plugins[it->second]->initialised && it->second != q.index) return OO_UNSUPPORTED;
                    if (out) out->data = infoOf(q.owner->packages_[it->second], str(extension))->version;
                    return OO_OK;
                },
                [](void* h, const char*, OoBuffer*) -> OoStatus { return (of(h).host.granted & OO_CAP_ASSETS) ? OO_UNSUPPORTED : OO_DENIED; },
                [](void*) -> OoBuffer* { return new OoBuffer; },
                [](void*, OoBuffer* b, size_t* length) -> const char* {
                    if (!b) return nullptr;
                    if (length) *length = b->data.size();
                    return b->data.c_str();
                },
                [](void*, OoBuffer* b) { delete b; } };
}

// what a plugin registers - layer kinds, operations, functions, commands, importers and exporters: each call checks the
// extension is the plugin's (and, where it names one, that the name is the extension's) and that the capability it
// needs was granted
void Plugins::Impl::bindRegistry(Plugin& pl)
{
    pl.registry.size = sizeof(OoRegistry);
    pl.registry.registry = &pl;
    pl.registry.layer_kind = [](void* r, const char* e, const char* n, OoLayerFn fn, void* self) {
        Plugin& q = of(r);
        return put(r, e, n, fn, self, &Impl::layers, *q.owner->impl_, q.owner->packages_);
    };
    pl.registry.operation = [](void* r, const char* e, const char* n, OoOperationFn fn, void* self) {
        Plugin& q = of(r);
        return put(r, e, n, fn, self, &Impl::operations, *q.owner->impl_, q.owner->packages_);
    };
    pl.registry.function = [](void* r, const char* e, const char* n, OoFunctionFn fn, void* self) {
        Plugin& q = of(r);
        return put(r, e, n, fn, self, &Impl::functions, *q.owner->impl_, q.owner->packages_);
    };
    pl.registry.command = [](void* r, const char* e, const char* n, OoCommandFn fn, void* self) -> OoStatus {
        Plugin& q = of(r);
        if (!(q.host.granted & OO_CAP_COMMANDS)) return OO_DENIED;
        return put(r, e, n, fn, self, &Impl::commands, *q.owner->impl_, q.owner->packages_);
    };
    // (a file format's media type is no name of the extension's: checked only that the extension is the plugin's)
    pl.registry.importer = [](void* r, const char* e, const char* type, OoImportFn fn, void* self) -> OoStatus {
        Plugin& q = of(r);
        if (!fn || !declares(q.owner->packages_[q.index], str(e)) || q.owner->impl_->importers.count(str(type))) return OO_DENIED;
        q.owner->impl_->importers[str(type)] = { str(e), fn, self, q.index };
        return OO_OK;
    };
    pl.registry.exporter = [](void* r, const char* e, const char* type, OoExportFn fn, void* self) -> OoStatus {
        Plugin& q = of(r);
        if (!fn || !declares(q.owner->packages_[q.index], str(e)) || q.owner->impl_->exporters.count(str(type))) return OO_DENIED;
        q.owner->impl_->exporters[str(type)] = { str(e), fn, self, q.index };
        return OO_OK;
    };
}

// what a plugin opens or joins: extension points (its own, by name), contributions to another's, the peers it waits
// for, and (when granted) what it adds to the authoring tool
void Plugins::Impl::bindHooks(Plugin& pl)
{
    pl.registry.point = [](void* r, const char* e, const char* n, const char*) -> OoStatus {
        Plugin& q = of(r);
        Impl& m = *q.owner->impl_;
        if (!declares(q.owner->packages_[q.index], str(e)) || !owns(str(e), str(n)) || m.points.count(str(n))) return OO_DENIED;
        m.points[str(n)] = str(e);
        return OO_OK;
    };
    pl.registry.contribute = [](void* r, const char* e, const char* point, OoContributionFn fn, void* self) -> OoStatus {
        Plugin& q = of(r);
        Impl& m = *q.owner->impl_;
        const auto* x = infoOf(q.owner->packages_[q.index], str(e));
        if (!x || !fn) return OO_DENIED;
        const auto it = m.points.find(str(point));
        if (it == m.points.end()) return OO_UNSUPPORTED;   // (its owner absent, or has no such point)
        const auto depends = [&](const std::vector<ext::Dependency>& l) { return std::any_of(l.begin(), l.end(), [&](const ext::Dependency& d) { return d.name == it->second; }); };
        if (!depends(x->def.needs) && !depends(x->def.enhances)) return OO_DENIED;
        m.contributions[str(point)].push_back({ str(e), fn, self, q.index });
        return OO_OK;
    };
    pl.registry.on_peer_ready = [](void* r, const char* e, OoPeerReadyFn fn, void* self) -> OoStatus {
        Plugin& q = of(r);
        if (!fn) return OO_INVALID;
        if (!declares(q.owner->packages_[q.index], str(e))) return OO_DENIED;
        q.owner->impl_->peerReady.push_back({ str(e), fn, self, q.index });
        return OO_OK;
    };
    pl.registry.editor = [](void* r, const char* e, const char* what, const char* description) -> OoStatus {
        Plugin& q = of(r);
        if (!(q.host.granted & OO_CAP_EDITOR)) return OO_DENIED;
        if (!declares(q.owner->packages_[q.index], str(e))) return OO_DENIED;
        json d = json::parse(str(description), nullptr, false);
        if (d.is_discarded()) return OO_INVALID;
        d["extension"] = str(e);
        d["package"] = q.index;
        q.owner->impl_->editor[str(what)].push_back(std::move(d));
        return OO_OK;
    };
}

// the extension points a plugin opened: their contributions counted and called (by the point's owner alone)
void Plugins::Impl::bindPoints(Plugin& pl)
{
    pl.points = { sizeof(OoPoints), &pl,
                  [](void* h, const char* point) -> size_t {
                      const auto& c = of(h).owner->impl_->contributions;
                      const auto it = c.find(str(point));
                      return it == c.end() ? 0 : it->second.size();
                  },
                  [](void* h, const char* point, size_t index, const char* input, OoBuffer* out) -> OoStatus {
                      Plugin& q = of(h);
                      Impl& m = *q.owner->impl_;
                      const auto it = m.points.find(str(point));
                      if (it == m.points.end() || !declares(q.owner->packages_[q.index], it->second)) return OO_DENIED;   // (only the point's owner calls it)
                      const auto c = m.contributions.find(str(point));
                      if (c == m.contributions.end() || index >= c->second.size()) return OO_INVALID;
                      return c->second[index].fn(c->second[index].self, str(input), out);
                  } };
}

// a plugin's init called: Loaded, its extensions in the order; failed (or thrown), nothing of it used - what it
// registered before failing taken back
void Plugins::Impl::initialise(Package& p, Plugin& pl, size_t i)
{
    OoStatus s = OO_ERROR;
    try {
        s = pl.init(&pl.host, &pl.registry, &pl.points);
    } catch (...) {
        s = OO_ERROR;
    }
    if (s != OO_OK) {
        p.state = Package::State::Failed;
        p.reason = "its registration failed (" + std::to_string(s) + ")";
        forget(i);
        for (const auto& e : p.extensions) {
            provider.erase(e.name);
            for (auto it = points.begin(); it != points.end();) it = it->second == e.name ? points.erase(it) : std::next(it);
        }
        return;
    }
    p.state = Package::State::Loaded;
    pl.initialised = true;
    for (const auto& e : p.extensions) order.push_back(e.name);
}

// each that asked: told of every extension it depends on that is loaded - once, in the start that loaded it
void Plugins::Impl::tellPeers(const std::vector<Package>& packages, const std::set<size_t>& started) const
{
    for (const auto& e : peerReady) {
        if (!started.count(e.package)) continue;
        const auto& x = *infoOf(packages[e.package], e.extension);
        for (const auto* l : { &x.def.needs, &x.def.enhances })
            for (const auto& d : *l)
                if (provider.count(d.name)) e.fn(e.self, d.name.c_str());
    }
}

void Plugins::start(const Grant& grant)
{
    Impl& im = *impl_;
    std::map<std::string, size_t> best = im.chooseProviders(packages_);
    Impl::supersede(packages_, best);
    Impl::dropMissing(packages_, best);
    for (auto& [n, i] : best)
        if (packages_[i].state == Package::State::Declared || packages_[i].state == Package::State::Loaded) im.provider[n] = i;
    im.disableFeatures(packages_);
    std::set<size_t> started;
    for (const size_t i : im.loadOrder(packages_)) {
        started.insert(i);
        Package& p = packages_[i];
        Plugin& pl = *im.plugins[i];
        pl.owner = this;
        pl.index = i;
        p.granted = (grant ? grant(p) : (OO_CAP_DRAW | OO_CAP_ASSETS)) | OO_CAP_DRAW;
        Impl::bindHost(pl, p.granted);
        Impl::bindRegistry(pl);
        Impl::bindHooks(pl);
        Impl::bindPoints(pl);
        im.initialise(p, pl, i);
    }
    im.tellPeers(packages_, started);
}

void Plugins::stop()
{
    if (!impl_) return;
    Impl& im = *impl_;
    for (size_t k = im.plugins.size(); k-- > 0;) {
        auto& pl = *im.plugins[k];
        if (pl.initialised && pl.shutdown) {
            try {
                pl.shutdown();
            } catch (...) {}
        }
        pl.initialised = false;
    }
    im.layers.clear();
    im.operations.clear();
    im.functions.clear();
    im.commands.clear();
    im.importers.clear();
    im.exporters.clear();
    im.points.clear();
    im.contributions.clear();
    im.peerReady.clear();
    im.editor.clear();
    im.order.clear();
    im.provider.clear();
    for (auto& pl : im.plugins)
        if (pl->library) {
            closeLibrary(pl->library);
            pl->library = {};
        }
}

std::vector<std::string> Plugins::order() const { return impl_->order; }

ext::Definitions Plugins::definitions() const
{
    ext::Definitions out;
    for (const auto& [n, i] : impl_->provider)
        if (packages_[i].state == Package::State::Loaded) out[n] = infoOf(packages_[i], n)->def;
    return out;
}

ext::Provided Plugins::provided() const
{
    ext::Provided out;
    for (const auto& [n, i] : impl_->provider)
        if (packages_[i].state == Package::State::Loaded) out[n] = infoOf(packages_[i], n)->version;
    return out;
}

namespace {
template <class Call> std::optional<json> answer(Call call)
{
    OoBuffer out;
    OoStatus s = OO_ERROR;
    try {
        s = call(&out);
    } catch (...) {
        return std::nullopt;
    }
    if (s != OO_OK) return std::nullopt;
    json j = json::parse(out.data, nullptr, false);
    if (j.is_discarded()) return std::nullopt;
    return j;
}
template <class Map> std::vector<std::string> keys(const Map& m)
{
    std::vector<std::string> out;
    for (const auto& [k, v] : m) out.push_back(k);
    return out;
}
}

std::optional<json> Plugins::layer(const std::string& kind, const json& l, float w, float h, const json& state) const
{
    const auto it = impl_->layers.find(kind);
    if (it == impl_->layers.end()) return std::nullopt;
    const std::string ls = l.dump(), ss = state.dump();
    return answer([&](OoBuffer* o) { return it->second.fn(it->second.self, ls.c_str(), w, h, ss.c_str(), o); });
}
std::optional<json> Plugins::operation(const std::string& name, const json& inputs, const json& params) const
{
    const auto it = impl_->operations.find(name);
    if (it == impl_->operations.end()) return std::nullopt;
    const std::string i = inputs.dump(), p = params.dump();
    return answer([&](OoBuffer* o) { return it->second.fn(it->second.self, i.c_str(), p.c_str(), o); });
}
std::optional<json> Plugins::function(const std::string& name, const json& args) const
{
    const auto it = impl_->functions.find(name);
    if (it == impl_->functions.end()) return std::nullopt;
    const std::string a = args.dump();
    return answer([&](OoBuffer* o) { return it->second.fn(it->second.self, a.c_str(), o); });
}
std::optional<json> Plugins::command(const std::string& name, const json& params) const
{
    const auto it = impl_->commands.find(name);
    if (it == impl_->commands.end()) return std::nullopt;
    const std::string p = params.dump();
    return answer([&](OoBuffer* o) { return it->second.fn(it->second.self, p.c_str(), o); });
}
std::vector<std::string> Plugins::layerKinds() const { return keys(impl_->layers); }
std::vector<std::string> Plugins::functions() const { return keys(impl_->functions); }
std::vector<std::string> Plugins::commands() const { return keys(impl_->commands); }
std::vector<json> Plugins::editor(const std::string& what) const
{
    const auto it = impl_->editor.find(what);
    return it == impl_->editor.end() ? std::vector<json>{} : it->second;
}
bool Plugins::hasPoint(const std::string& point) const { return impl_->points.count(point) > 0; }

std::vector<json> Plugins::contributions(const std::string& point, const json& input) const
{
    std::vector<json> out;
    const auto it = impl_->contributions.find(point);
    if (it == impl_->contributions.end()) return out;
    const std::string in = input.dump();
    for (const auto& c : it->second)
        if (auto a = answer([&](OoBuffer* o) { return c.fn(c.self, in.c_str(), o); })) out.push_back(std::move(*a));
    return out;
}

}
