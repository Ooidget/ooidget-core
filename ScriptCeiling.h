#pragma once
// The time a script's call has, held while it allocates (WidgetScript.cpp, ModuleCalls.cpp). QuickJS asks its interrupt
// handler once in 10000 of its polls (loops, calls) alone, so a loop whose turns each fill a large array goes minutes or
// hours between two asks. So the allocator looks at the clock too: past the ceiling it gives no large block, such turns
// fail at once - caught by the script or not - and the handler, soon asked, stops it uncatchably. Small blocks are still
// given: the error that stops it must be made. Not held: a loop whose turns spend long in a built-in that asks for no
// large block (the handler's asks alone), or one built-in that never ends.
#include <chrono>
#include <cstdlib>
#include <quickjs.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__FreeBSD__)
#include <malloc_np.h>
#else
#include <malloc.h>
#endif

namespace ooidget {

class ScriptCeiling {
public:
    // the next time of this long is a script's
    void start(std::chrono::milliseconds time)
    {
        until = std::chrono::steady_clock::now() + time;
        over = false;
    }
    void stop() { until = kNever; }   // (what the host asks for the script's runtime between calls: given)
    // whether the running script's time is spent, by the clock now; never between scripts
    bool passed()
    {
        if (until == kNever) return false;
        if (std::chrono::steady_clock::now() > until) over = true;
        return over;
    }
    // whether this call was found past its time - a script may have caught what that threw, and returned
    bool hit() const { return over; }

    // a runtime whose memory is asked of this ceiling, which must outlive it; null: none could be made. Its interrupt
    // handler is the caller's to set, and to ask passed()
    JSRuntime* newRuntime()
    {
        // (QuickJS serves small blocks from arenas of its own: what reaches these is an arena or a large block. It counts
        // what it holds by the allocator's word on each block's size, which it does not know to ask Emscripten's: so it
        // is told here)
        static const JSMallocFunctions functions = { [](void* self, size_t n, size_t size) { return of(self).refuses(n * size) ? nullptr : std::calloc(n, size); },
                                                     [](void* self, size_t size) { return of(self).refuses(size) ? nullptr : std::malloc(size); }, [](void*, void* p) { std::free(p); },
                                                     [](void* self, void* p, size_t size) { return of(self).refuses(size) ? nullptr : std::realloc(p, size); }, &usableSize };
        return JS_NewRuntime2(&functions, this);
    }

private:
    static constexpr auto kNever = std::chrono::steady_clock::time_point::max();
    std::chrono::steady_clock::time_point until = kNever;
    bool over = false;

    // the largest block given past the time: far over an arena or an error's text; a turn that fills one is short
    static constexpr size_t kSmall = 64u << 10;

    bool refuses(size_t bytes) { return bytes > kSmall && passed(); }
    static ScriptCeiling& of(void* self) { return *static_cast<ScriptCeiling*>(self); }
    static size_t usableSize(const void* p)
    {
#if defined(__APPLE__)
        return malloc_size(p);
#elif defined(_WIN32)
        return _msize(const_cast<void*>(p));
#else
        return malloc_usable_size(const_cast<void*>(p));
#endif
    }
};

}
