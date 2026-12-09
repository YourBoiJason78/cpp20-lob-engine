#include <gtest/gtest.h>
#include "limit_order_book.hpp"
#include "risk_gateway.hpp"

TEST(RiskGatewayTest, EnforcesSizePositionRateAndKillSwitch) {
    lob::RiskConfig cfg{
        .max_order_qty = 20,
        .max_net_position = 30,
        .max_orders_per_window = 2,
        .window_ns = 1'000'000
    };
    lob::PreTradeRiskGateway risk(cfg);

    // 1. Fat-finger rejection
    EXPECT_EQ(risk.validate_and_record({1, lob::Side::Buy, 50000, 25}, 100),
              lob::RiskRejectReason::MaxOrderSizeExceeded);

    // 2. Two valid buys (+15 each -> +30 net position)
    EXPECT_EQ(risk.validate_and_record({2, lob::Side::Buy, 50000, 15}, 200),
              lob::RiskRejectReason::None);
    EXPECT_EQ(risk.validate_and_record({3, lob::Side::Buy, 50000, 15}, 300),
              lob::RiskRejectReason::None);
    EXPECT_EQ(risk.net_position(), 30);

    // 3. Rate limit hit (max 2 orders per 1 ms window)
    EXPECT_EQ(risk.validate_and_record({4, lob::Side::Sell, 50000, 10}, 400),
              lob::RiskRejectReason::RateLimitExceeded);

    // 4. Advance clock past 1 ms window -> position cap still blocks another Buy (+40 > 30)
    EXPECT_EQ(risk.validate_and_record({5, lob::Side::Buy, 50000, 10}, 2'000'000),
              lob::RiskRejectReason::MaxPositionExceeded);

    // 5. Kill switch blocks everything immediately
    risk.trigger_kill_switch();
    EXPECT_EQ(risk.validate_and_record({6, lob::Side::Sell, 50000, 10}, 2'000'100),
              lob::RiskRejectReason::KillSwitchActive);
}

TEST(RiskGatewayTest, OrderBookImbalanceTriggersSignal) {
    lob::LimitOrderBook<1024> book;
    lob::OrderBookImbalanceStrategy strat(/*threshold=*/0.60, /*clip_size=*/5);

    // Heavy bid volume (90) vs thin ask volume (10) -> OBI = (90 - 10) / 100 = +0.80 >= 0.60
    book.add_limit_order(1, lob::Side::Buy, 49990, 90);
    book.add_limit_order(2, lob::Side::Sell, 50000, 10);

    auto sig = strat.evaluate(book);
    ASSERT_TRUE(sig.has_value());
    EXPECT_EQ(sig->side, lob::Side::Buy);
    EXPECT_EQ(sig->price, 50000);
    EXPECT_EQ(sig->quantity, 5U);
}
