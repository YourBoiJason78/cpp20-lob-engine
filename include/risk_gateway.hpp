#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include "limit_order_book.hpp"

namespace lob {

enum class RiskRejectReason : std::uint8_t {
    None = 0,
    KillSwitchActive,
    InvalidQuantity,
    MaxOrderSizeExceeded,
    MaxPositionExceeded,
    RateLimitExceeded
};

struct RiskConfig {
    Quantity max_order_qty{100};
    std::int64_t max_net_position{500};
    std::uint32_t max_orders_per_window{50};
    std::uint64_t window_ns{1'000'000}; // 1 ms sliding window
};

struct StrategyOrder {
    OrderId order_id;
    Side side;
    Price price;
    Quantity quantity;
};

class PreTradeRiskGateway {
public:
    explicit PreTradeRiskGateway(RiskConfig cfg = {}) noexcept : cfg_(cfg) {}

    void trigger_kill_switch() noexcept {
        kill_switch_.store(true, std::memory_order_release);
    }

    void reset_kill_switch() noexcept {
        kill_switch_.store(false, std::memory_order_release);
    }

    [[nodiscard]] bool is_killed() const noexcept {
        return kill_switch_.load(std::memory_order_acquire);
    }

    // Validates order against all pre-trade risk checks in O(1) time
    [[nodiscard]] RiskRejectReason validate_and_record(const StrategyOrder& order,
                                                       std::uint64_t now_ns) noexcept {
        if (kill_switch_.load(std::memory_order_acquire)) [[unlikely]] {
            return RiskRejectReason::KillSwitchActive;
        }
        if (order.quantity == 0) [[unlikely]] {
            return RiskRejectReason::InvalidQuantity;
        }
        if (order.quantity > cfg_.max_order_qty) [[unlikely]] {
            return RiskRejectReason::MaxOrderSizeExceeded;
        }

        // Check worst-case projected net position
        const std::int64_t delta = (order.side == Side::Buy)
            ? static_cast<std::int64_t>(order.quantity)
            : -static_cast<std::int64_t>(order.quantity);
        const std::int64_t projected_pos = net_position_ + delta;
        if (std::abs(projected_pos) > cfg_.max_net_position) [[unlikely]] {
            return RiskRejectReason::MaxPositionExceeded;
        }

        // Fixed-window rate limiter (zero heap allocations)
        if (now_ns - window_start_ns_ >= cfg_.window_ns) {
            window_start_ns_ = now_ns;
            orders_in_window_ = 0;
        }
        if (orders_in_window_ >= cfg_.max_orders_per_window) [[unlikely]] {
            return RiskRejectReason::RateLimitExceeded;
        }

        ++orders_in_window_;
        net_position_ = projected_pos;
        return RiskRejectReason::None;
    }

    [[nodiscard]] std::int64_t net_position() const noexcept { return net_position_; }

private:
    RiskConfig cfg_;
    std::atomic<bool> kill_switch_{false};
    std::int64_t net_position_{0};
    std::uint64_t window_start_ns_{0};
    std::uint32_t orders_in_window_{0};
};

class OrderBookImbalanceStrategy {
public:
    explicit OrderBookImbalanceStrategy(double threshold = 0.65, Quantity clip_size = 10) noexcept
        : threshold_(threshold), clip_size_(clip_size) {}

    template <std::size_t MaxOrders>
    [[nodiscard]] std::optional<StrategyOrder> evaluate(const LimitOrderBook<MaxOrders>& book) noexcept {
        const auto bid = book.best_bid();
        const auto ask = book.best_ask();
        if (!bid || !ask) {
            return std::nullopt;
        }

        const double v_bid = static_cast<double>(book.best_bid_volume());
        const double v_ask = static_cast<double>(book.best_ask_volume());
        const double denom = v_bid + v_ask;
        if (denom <= 0.0) {
            return std::nullopt;
        }

        const double obi = (v_bid - v_ask) / denom;
        if (obi >= threshold_) {
            return StrategyOrder{next_strategy_id_++, Side::Buy, *ask, clip_size_};
        }
        if (obi <= -threshold_) {
            return StrategyOrder{next_strategy_id_++, Side::Sell, *bid, clip_size_};
        }
        return std::nullopt;
    }

private:
    double threshold_;
    Quantity clip_size_;
    OrderId next_strategy_id_{900'000'000ULL};
};

} // namespace lob
