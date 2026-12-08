#include <gtest/gtest.h>
#include <array>
#include "limit_order_book.hpp"

TEST(LimitOrderBookTest, PriceTimePriorityAndPartialFills) {
    lob::LimitOrderBook<1024> book;
    std::array<lob::Trade, 8> trades{};

    // Rest two sell orders at 10050 (FIFO order: id 1 then id 2) and one at 10040 (id 3)
    EXPECT_EQ(book.add_limit_order(1, lob::Side::Sell, 10050, 10), 0U);
    EXPECT_EQ(book.add_limit_order(2, lob::Side::Sell, 10050, 15), 0U);
    EXPECT_EQ(book.add_limit_order(3, lob::Side::Sell, 10040, 5), 0U);

    EXPECT_EQ(book.best_ask().value(), 10040);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.active_orders(), 3ULL);

    // Incoming aggressive Buy for 20 @ 10050 must sweep id 3 (5), id 1 (10), and partially fill id 2 (5)
    std::uint32_t n = book.add_limit_order(4, lob::Side::Buy, 10050, 20, trades.data(), trades.size());
    ASSERT_EQ(n, 3U);

    EXPECT_EQ(trades[0].maker_order_id, 3ULL);
    EXPECT_EQ(trades[0].price, 10040);
    EXPECT_EQ(trades[0].quantity, 5U);

    EXPECT_EQ(trades[1].maker_order_id, 1ULL);
    EXPECT_EQ(trades[1].price, 10050);
    EXPECT_EQ(trades[1].quantity, 10U);

    EXPECT_EQ(trades[2].maker_order_id, 2ULL);
    EXPECT_EQ(trades[2].price, 10050);
    EXPECT_EQ(trades[2].quantity, 5U);

    // Only order id 2 remains with 10 quantity left at 10050
    EXPECT_EQ(book.active_orders(), 1ULL);
    EXPECT_EQ(book.best_ask().value(), 10050);
    EXPECT_FALSE(book.best_bid().has_value());
}

TEST(LimitOrderBookTest, CancelMiddleOrderInQueue) {
    lob::LimitOrderBook<1024> book;
    std::array<lob::Trade, 4> trades{};

    book.add_limit_order(10, lob::Side::Buy, 5000, 10);
    book.add_limit_order(11, lob::Side::Buy, 5000, 10);
    book.add_limit_order(12, lob::Side::Buy, 5000, 10);

    // Cancel middle order (id 11)
    EXPECT_TRUE(book.cancel_order(11));
    EXPECT_FALSE(book.cancel_order(11)); // Double cancel fails cleanly
    EXPECT_EQ(book.active_orders(), 2ULL);

    // Sell 15 @ 5000 should fill id 10 (10) and id 12 (5), skipping cancelled id 11
    std::uint32_t n = book.add_limit_order(13, lob::Side::Sell, 5000, 15, trades.data(), trades.size());
    ASSERT_EQ(n, 2U);
    EXPECT_EQ(trades[0].maker_order_id, 10ULL);
    EXPECT_EQ(trades[1].maker_order_id, 12ULL);
    EXPECT_EQ(trades[1].quantity, 5U);
}
