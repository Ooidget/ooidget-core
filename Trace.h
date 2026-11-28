// ooidget_ui::trace - a real profiler: nested, timed scopes on every thread, recorded while a capture runs (a branch and
// nothing else while it doesn't), written as a Chrome trace (Perfetto / chrome://tracing: the call tree as a flame
// chart) and summed per scope - its total and its self time (less its children), how many times, the worst.
//   OOIDGET_UI_TRACE("name");               a scope: from here to the end of the block
//   trace::start(); ... trace::stop();  a capture; trace::writeChrome(path), trace::summary()
// Header-only (inline): any target that includes it shares one recorder.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ooidget_ui::trace {

struct Event {
    const char* name;
    int64_t begin, end;
    uint32_t thread;
    uint16_t depth;
    std::string context;
};

namespace detail {
inline std::atomic<bool>& on()
{
    static std::atomic<bool> b{ false };
    return b;
}
inline std::atomic<uint32_t>& generation()
{
    static std::atomic<uint32_t> g{ 0 };
    return g;
}
inline int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Buffer {
    std::vector<Event> events;
    uint32_t thread = 0, generation = 0;
    uint16_t depth = 0;
    std::mutex m;
};
inline std::mutex& registryMutex()
{
    static std::mutex m;
    return m;
}
inline std::vector<std::shared_ptr<Buffer>>& registry()
{
    static std::vector<std::shared_ptr<Buffer>> r;
    return r;
}
inline Buffer& local()
{
    thread_local std::shared_ptr<Buffer> b = [] {
        auto p = std::make_shared<Buffer>();
        static std::atomic<uint32_t> next{ 1 };
        p->thread = next++;
        std::lock_guard l(registryMutex());
        registry().push_back(p);
        return p;
    }();
    return *b;
}
}

inline bool active() { return detail::on().load(std::memory_order_relaxed); }

// a scope: timed while a capture runs (its name must outlive the capture: a string literal)
class Scope {
public:
    explicit Scope(const char* name, const std::string* context = nullptr)
    {
        if (!active()) return;
        b_ = &detail::local();
        name_ = name;
        begin_ = detail::now();
        depth_ = b_->depth++;
        if (context) context_ = *context;
    }
    ~Scope()
    {
        if (!b_) return;
        const int64_t end = detail::now();
        --b_->depth;
        std::lock_guard l(b_->m);
        if (b_->generation != detail::generation().load()) {
            b_->events.clear();
            b_->generation = detail::generation().load();
        }
        if (b_->events.size() < 4'000'000) b_->events.push_back({ name_, begin_, end, b_->thread, depth_, std::move(context_) });
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    detail::Buffer* b_ = nullptr;
    const char* name_ = nullptr;
    int64_t begin_ = 0;
    uint16_t depth_ = 0;
    std::string context_;
};

inline void start()
{
    ++detail::generation();
    detail::on() = true;
}

// stop: every thread's events of this capture, by start time
inline std::vector<Event> stop()
{
    detail::on() = false;
    std::vector<Event> all;
    const uint32_t g = detail::generation().load();
    std::lock_guard l(detail::registryMutex());
    for (auto& b : detail::registry()) {
        std::lock_guard lb(b->m);
        if (b->generation == g) all.insert(all.end(), b->events.begin(), b->events.end());
        b->events.clear();
    }
    std::sort(all.begin(), all.end(), [](const Event& a, const Event& b) { return a.begin < b.begin; });
    return all;
}

// a Chrome trace: complete events ("X"), microseconds, one row a thread
inline bool writeChrome(const std::string& path, const std::vector<Event>& ev)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const int64_t t0 = ev.empty() ? 0 : ev.front().begin;
    std::fputs("{\"traceEvents\":[", f);
    for (size_t i = 0; i < ev.size(); ++i) {
        std::fprintf(f, "%s{\"name\":\"%s\",\"ph\":\"X\",\"pid\":1,\"tid\":%u,\"ts\":%.3f,\"dur\":%.3f", i ? "," : "", ev[i].name, ev[i].thread, (ev[i].begin - t0) / 1000.0,
                     (ev[i].end - ev[i].begin) / 1000.0);
        if (!ev[i].context.empty()) {
            std::fputs(",\"args\":{\"context\":\"", f);
            for (const unsigned char c : ev[i].context) {
                if (c == '"' || c == '\\') {
                    std::fputc('\\', f);
                    std::fputc(c, f);
                } else if (c < 32) std::fprintf(f, "\\u%04x", unsigned(c));
                else std::fputc(c, f);
            }
            std::fputs("\"}", f);
        }
        std::fputc('}', f);
    }
    std::fputs("]}", f);
    std::fclose(f);
    return true;
}

// per scope: total and self time (less the scopes nested in it on its thread), calls, worst - in ms, by self time
struct Stat {
    std::string name;
    double total = 0, self = 0, worst = 0;
    uint64_t calls = 0;
};
inline std::vector<Stat> summary(const std::vector<Event>& ev)
{
    std::map<std::string, Stat> by;
    std::map<uint32_t, std::vector<const Event*>> perThread;
    for (const auto& e : ev) perThread[e.thread].push_back(&e);
    for (auto& [t, list] : perThread) {
        std::vector<const Event*> stack;   // (open scopes: a child's time taken from its parent's self)
        std::map<const Event*, double> child;
        for (const Event* e : list) {
            while (!stack.empty() && stack.back()->end <= e->begin) stack.pop_back();
            if (!stack.empty()) child[stack.back()] += (e->end - e->begin) / 1e6;
            stack.push_back(e);
        }
        for (const Event* e : list) {
            Stat& s = by[e->name];
            s.name = e->name;
            const double d = (e->end - e->begin) / 1e6;
            s.total += d;
            s.self += d - child[e];
            s.worst = std::max(s.worst, d);
            ++s.calls;
        }
    }
    std::vector<Stat> out;
    for (auto& [k, s] : by) out.push_back(s);
    std::sort(out.begin(), out.end(), [](const Stat& a, const Stat& b) { return a.self > b.self; });
    return out;
}

}

#define OOIDGET_UI_TRACE_CAT2(a, b) a##b
#define OOIDGET_UI_TRACE_CAT(a, b) OOIDGET_UI_TRACE_CAT2(a, b)
#define OOIDGET_UI_TRACE(name) ::ooidget_ui::trace::Scope OOIDGET_UI_TRACE_CAT(ooidgetUiTraceScope_, __LINE__)(name)
