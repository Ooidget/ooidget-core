#pragma once
// Every allocation of the program counted (tests/CountingAlloc.cpp replaces the global operator new and delete): how many,
// how many bytes, and what is held now - deterministic where wall time is not, so a bench can hold a frame to "no
// allocations when still" and a long run to "nothing held grows". Linked into the perf program alone.
#include <cstddef>

namespace counting_alloc {

struct Counts {
    size_t allocations = 0, bytes = 0;
    long long liveBytes = 0, liveBlocks = 0;
};
Counts now();   // (all threads' together, since the program started)
inline Counts since(const Counts& a)
{
    const Counts b = now();
    return { b.allocations - a.allocations, b.bytes - a.bytes, b.liveBytes - a.liveBytes, b.liveBlocks - a.liveBlocks };
}

}
