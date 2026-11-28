// The global operator new and delete, counted (CountingAlloc.h). Each block carries its size in front of it, so a delete
// without a size still knows what it frees; aligned forms keep the offset back to the block's start there too.
#include "CountingAlloc.h"
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {
std::atomic<size_t> allocations{ 0 }, bytes{ 0 };
std::atomic<long long> liveBytes{ 0 }, liveBlocks{ 0 };
constexpr size_t kHeader = alignof(std::max_align_t) > sizeof(size_t) * 2 ? alignof(std::max_align_t) : sizeof(size_t) * 2;

void* take(size_t n, size_t align)
{
    const size_t a = align > kHeader ? align : kHeader;
    char* raw = static_cast<char*>(std::malloc(n + a + kHeader));
    if (!raw) return nullptr;
    char* p = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(raw) + kHeader + a - 1) & ~(uintptr_t)(a - 1));   // (room for the header, on its alignment)
    reinterpret_cast<size_t*>(p)[-1] = n;
    reinterpret_cast<size_t*>(p)[-2] = (size_t)(p - raw);   // (its size, and how far back the block starts)
    allocations.fetch_add(1, std::memory_order_relaxed);
    bytes.fetch_add(n, std::memory_order_relaxed);
    liveBytes.fetch_add((long long)n, std::memory_order_relaxed);
    liveBlocks.fetch_add(1, std::memory_order_relaxed);
    return p;
}
void give(void* p)
{
    if (!p) return;
    char* c = static_cast<char*>(p);
    const size_t n = reinterpret_cast<size_t*>(c)[-1], a = reinterpret_cast<size_t*>(c)[-2];
    liveBytes.fetch_sub((long long)n, std::memory_order_relaxed);
    liveBlocks.fetch_sub(1, std::memory_order_relaxed);
    std::free(c - a);
}
void* must(size_t n, size_t align)
{
    if (void* p = take(n, align)) return p;
    throw std::bad_alloc();
}
}

namespace counting_alloc {
Counts now() { return { allocations.load(), bytes.load(), liveBytes.load(), liveBlocks.load() }; }
}

void* operator new(size_t n) { return must(n, 0); }
void* operator new[](size_t n) { return must(n, 0); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return take(n, 0); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return take(n, 0); }
void* operator new(size_t n, std::align_val_t a) { return must(n, (size_t)a); }
void* operator new[](size_t n, std::align_val_t a) { return must(n, (size_t)a); }
void operator delete(void* p) noexcept { give(p); }
void operator delete[](void* p) noexcept { give(p); }
void operator delete(void* p, size_t) noexcept { give(p); }
void operator delete[](void* p, size_t) noexcept { give(p); }
void operator delete(void* p, std::align_val_t) noexcept { give(p); }
void operator delete[](void* p, std::align_val_t) noexcept { give(p); }
void operator delete(void* p, size_t, std::align_val_t) noexcept { give(p); }
void operator delete[](void* p, size_t, std::align_val_t) noexcept { give(p); }
