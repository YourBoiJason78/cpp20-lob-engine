#pragma once

#include <array>
#include <cassert>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace lob {

template <typename T, std::size_t Capacity>
requires (Capacity >= 1)
class ObjectPool {
public:
    ObjectPool() noexcept {
        // Link all pre-allocated slots into a singly-linked free list at startup
        for (std::size_t i = 0; i < Capacity - 1; ++i) {
            slots_[i].next = &slots_[i + 1];
        }
        slots_[Capacity - 1].next = nullptr;
        free_head_ = &slots_[0];
    }

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;

    // Allocates raw slot in O(1) and constructs T in-place via placement new
    template <typename... Args>
    [[nodiscard]] T* allocate(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        if (free_head_ == nullptr) [[unlikely]] {
            return nullptr; // Pool exhausted
        }

        Slot* slot = free_head_;
        free_head_ = slot->next;
        ++allocated_count_;

        return std::construct_at(reinterpret_cast<T*>(&slot->storage), std::forward<Args>(args)...);
    }

    // Destroys T and returns its memory slot back to the free list in O(1)
    void deallocate(T* ptr) noexcept {
        if (ptr == nullptr) [[unlikely]] {
            return;
        }

        std::destroy_at(ptr);
        auto* slot = reinterpret_cast<Slot*>(ptr);
        slot->next = free_head_;
        free_head_ = slot;
        --allocated_count_;
    }

    [[nodiscard]] std::size_t allocated() const noexcept { return allocated_count_; }
    [[nodiscard]] constexpr std::size_t capacity() const noexcept { return Capacity; }

private:
    // Each slot holds either an active T OR a pointer to the next free slot—zero extra memory overhead
    union Slot {
        alignas(T) std::byte storage[sizeof(T)];
        Slot* next;

        Slot() noexcept : next(nullptr) {}
    };

    static_assert(sizeof(Slot) >= sizeof(Slot*), "Slot must hold a pointer");

    alignas(64) std::array<Slot, Capacity> slots_{};
    Slot* free_head_{nullptr};
    std::size_t allocated_count_{0};
};

} // namespace lob
