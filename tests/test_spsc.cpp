#include <gtest/gtest.h>
#include <cstdint>
#include <thread>
#include "spsc_queue.hpp"

struct TestEvent {
    std::uint64_t seq;
    double price;
};

TEST(SPSCQueueTest, SingleThreadPushPopAndWrapAround) {
    // Capacity 4 holds up to 3 items (1 slot distinguishes full vs empty)
    lob::SPSCQueue<TestEvent, 4> q;

    EXPECT_FALSE(q.try_pop().has_value());

    EXPECT_TRUE(q.try_push({1, 100.5}));
    EXPECT_TRUE(q.try_push({2, 101.0}));
    EXPECT_TRUE(q.try_push({3, 101.5}));
    EXPECT_FALSE(q.try_push({4, 102.0})); // Must report full

    auto e1 = q.try_pop();
    ASSERT_TRUE(e1.has_value());
    EXPECT_EQ(e1->seq, 1ULL);

    // Push after wrap-around
    EXPECT_TRUE(q.try_push({4, 102.0}));

    EXPECT_EQ(q.try_pop()->seq, 2ULL);
    EXPECT_EQ(q.try_pop()->seq, 3ULL);
    EXPECT_EQ(q.try_pop()->seq, 4ULL);
    EXPECT_FALSE(q.try_pop().has_value());
}

TEST(SPSCQueueTest, MultiThreadStressFIFO) {
    constexpr std::uint64_t kNumMessages = 1'000'000;
    lob::SPSCQueue<std::uint64_t, 1024> q;

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kNumMessages; ++i) {
            while (!q.try_push(i)) {
                // Spin until consumer frees a slot
            }
        }
    });

    std::thread consumer([&]() {
        for (std::uint64_t expected = 1; expected <= kNumMessages; ++expected) {
            std::optional<std::uint64_t> val;
            while (!(val = q.try_pop()).has_value()) {
                // Spin until producer publishes an item
            }
            ASSERT_EQ(*val, expected);
        }
    });

    producer.join();
    consumer.join();
}
