#include <gtest/gtest.h>
#include <cstdint>
#include "object_pool.hpp"

struct DummyOrder {
    std::uint64_t id;
    std::int64_t price;
    std::uint32_t qty;
    DummyOrder* prev{nullptr};
    DummyOrder* next{nullptr};

    DummyOrder(std::uint64_t i, std::int64_t p, std::uint32_t q)
        : id(i), price(p), qty(q) {}
};

TEST(ObjectPoolTest, AllocateDeallocateAndExhaustion) {
    lob::ObjectPool<DummyOrder, 3> pool;
    EXPECT_EQ(pool.allocated(), 0ULL);

    auto* o1 = pool.allocate(1, 1000, 10);
    auto* o2 = pool.allocate(2, 1005, 20);
    auto* o3 = pool.allocate(3, 1010, 30);
    ASSERT_NE(o1, nullptr);
    ASSERT_NE(o2, nullptr);
    ASSERT_NE(o3, nullptr);
    EXPECT_EQ(pool.allocated(), 3ULL);

    // 4th allocation must fail cleanly without crashing
    EXPECT_EQ(pool.allocate(4, 1015, 40), nullptr);

    // Free middle slot and reallocate
    pool.deallocate(o2);
    EXPECT_EQ(pool.allocated(), 2ULL);

    auto* o4 = pool.allocate(4, 1015, 40);
    ASSERT_NE(o4, nullptr);
    EXPECT_EQ(o4->id, 4ULL);
    EXPECT_EQ(pool.allocated(), 3ULL);

    pool.deallocate(o1);
    pool.deallocate(o3);
    pool.deallocate(o4);
    EXPECT_EQ(pool.allocated(), 0ULL);
}
