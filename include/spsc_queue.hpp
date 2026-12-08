#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <optional>
#include <type_traits>

namespace lob {

template <typename T, std::size_t Capacity>
requires (Capacity >= 2 && std::has_single_bit(Capacity) && std::is_trivially_copyable_v<T>)
class SPSCQueue {
public:
    SPSCQueue() noexcept = default;

    // Non-copyable and non-movable because atomics and pinned threads own it
    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;

    // Called ONLY by the single producer thread
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const std::size_t current_tail = tail_.load(std::memory_order_relaxed);
        const std::size_t next_tail = (current_tail + 1) & mask_;

        // Check against cached head first to avoid cross-core cache invalidation
        if (next_tail == cached_head_) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (next_tail == cached_head_) {
                return false; // Queue is full
            }
        }

        buffer_[current_tail] = item;
        // Release ensures buffer_ write is visible before consumer sees updated tail_
        tail_.store(next_tail, std::memory_order_release);
        return true;
    }

    // Called ONLY by the single consumer thread
    [[nodiscard]] std::optional<T> try_pop() noexcept {
        const std::size_t current_head = head_.load(std::memory_order_relaxed);

        // Check against cached tail first to avoid cross-core cache invalidation
        if (current_head == cached_tail_) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (current_head == cached_tail_) {
                return std::nullopt; // Queue is empty
            }
        }

        T item = buffer_[current_head];
        const std::size_t next_head = (current_head + 1) & mask_;
        // Release ensures buffer_ read completes before producer can overwrite slot
        head_.store(next_head, std::memory_order_release);
        return item;
    }

private:
    static constexpr std::size_t mask_ = Capacity - 1;
    static constexpr std::size_t kCacheLineSize = 64;

    // Producer-owned variables isolated on their own 64-byte cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    // Consumer-owned variables isolated on their own 64-byte cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    // Underlying ring buffer aligned to cache line boundary
    alignas(kCacheLineSize) std::array<T, Capacity> buffer_{};
};

} // namespace lob
