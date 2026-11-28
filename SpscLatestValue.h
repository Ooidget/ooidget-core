#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>

namespace ooidget {
// Exactly one producer and one consumer. Intermediate publications may be
// superseded. A reference returned by current() belongs to the consumer until
// its next consume() call; producer publication alone cannot invalidate it.
template <class T> class SpscLatestValue {
    static_assert(std::is_trivially_copyable_v<T> && std::is_nothrow_copy_assignable_v<T>);
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    static constexpr uint32_t fresh = 4;
    std::array<T, 3> values_{};
    uint32_t producer_ = 0, consumer_ = 1;
    std::atomic<uint32_t> middle_{ 2 };

public:
    SpscLatestValue() = default;
    SpscLatestValue(const SpscLatestValue&) = delete;
    SpscLatestValue& operator=(const SpscLatestValue&) = delete;
    void publish(const T& value) noexcept
    {
        values_[producer_] = value;
        producer_ = middle_.exchange(producer_ | fresh, std::memory_order_acq_rel) & ~fresh;
    }
    bool consume() noexcept
    {
        if (!(middle_.load(std::memory_order_acquire) & fresh)) return false;
        consumer_ = middle_.exchange(consumer_, std::memory_order_acq_rel) & ~fresh;
        return true;
    }
    const T& current() const noexcept { return values_[consumer_]; }
};
}
