#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include "object_pool.hpp"

namespace lob {

using OrderId = std::uint64_t;
using Price = std::int64_t;
using Quantity = std::uint32_t;

enum class Side : std::uint8_t {
    Buy = 0,
    Sell = 1
};

struct Order {
    OrderId id{0};
    Price price{0};
    Quantity quantity{0};
    Side side{Side::Buy};
    Order* prev{nullptr};
    Order* next{nullptr};
};

struct Trade {
    OrderId resting_order_id{0};
    OrderId incoming_order_id{0};
    Price price{0};
    Quantity quantity{0};
};

struct PriceLevel {
    Price price{0};
    Order* head{nullptr};
    Order* tail{nullptr};
    std::uint64_t total_volume{0};
    std::uint32_t order_count{0};

    void append(Order* order) noexcept {
        order->prev = tail;
        order->next = nullptr;
        if (tail != nullptr) {
            tail->next = order;
        } else {
            head = order;
        }
        tail = order;
        total_volume += order->quantity;
        ++order_count;
    }

    void remove(Order* order) noexcept {
        if (order->prev != nullptr) {
            order->prev->next = order->next;
        } else {
            head = order->next;
        }
        if (order->next != nullptr) {
            order->next->prev = order->prev;
        } else {
            tail = order->prev;
        }
        total_volume -= order->quantity;
        --order_count;
        order->prev = nullptr;
        order->next = nullptr;
    }
};

template <std::size_t MaxOrders = 1'048'576>
class LimitOrderBook {
public:
    LimitOrderBook() : order_index_(MaxOrders, nullptr) {
        bids_.reserve(1024);
        asks_.reserve(1024);
    }

    LimitOrderBook(const LimitOrderBook&) = delete;
    LimitOrderBook& operator=(const LimitOrderBook&) = delete;

    std::uint32_t add_limit_order(OrderId id, Side side, Price price, Quantity qty,
                                  Trade* trade_buf = nullptr, std::size_t max_trades = 0) noexcept {
        if (qty == 0 || id >= MaxOrders || order_index_[id] != nullptr) [[unlikely]] {
            return 0;
        }

        std::uint32_t trade_count = 0;

        if (side == Side::Buy) {
            // Asks sorted descending so best (lowest) ask is at asks_.back()
            while (qty > 0 && !asks_.empty() && asks_.back().price <= price) {
                PriceLevel& level = asks_.back();
                while (qty > 0 && level.head != nullptr) {
                    Order* resting = level.head;
                    const Quantity exec_qty = std::min(qty, resting->quantity);

                    if (trade_buf != nullptr && trade_count < max_trades) {
                        trade_buf[trade_count] = Trade{resting->id, id, level.price, exec_qty};
                    }
                    ++trade_count;

                    qty -= exec_qty;
                    resting->quantity -= exec_qty;
                    level.total_volume -= exec_qty;

                    if (resting->quantity == 0) {
                        level.remove(resting);
                        order_index_[resting->id] = nullptr;
                        pool_.deallocate(resting);
                    }
                }
                if (level.order_count == 0) {
                    asks_.pop_back();
                }
            }
        } else {
            // Bids sorted ascending so best (highest) bid is at bids_.back()
            while (qty > 0 && !bids_.empty() && bids_.back().price >= price) {
                PriceLevel& level = bids_.back();
                while (qty > 0 && level.head != nullptr) {
                    Order* resting = level.head;
                    const Quantity exec_qty = std::min(qty, resting->quantity);

                    if (trade_buf != nullptr && trade_count < max_trades) {
                        trade_buf[trade_count] = Trade{resting->id, id, level.price, exec_qty};
                    }
                    ++trade_count;

                    qty -= exec_qty;
                    resting->quantity -= exec_qty;
                    level.total_volume -= exec_qty;

                    if (resting->quantity == 0) {
                        level.remove(resting);
                        order_index_[resting->id] = nullptr;
                        pool_.deallocate(resting);
                    }
                }
                if (level.order_count == 0) {
                    bids_.pop_back();
                }
            }
        }

        if (qty > 0) {
            Order* order = pool_.allocate(Order{id, price, qty, side, nullptr, nullptr});
            if (order == nullptr) [[unlikely]] {
                return trade_count;
            }
            order_index_[id] = order;
            find_or_insert_level(side, price).append(order);
        }

        return trade_count;
    }

    bool cancel_order(OrderId id) noexcept {
        if (id >= MaxOrders) [[unlikely]] {
            return false;
        }
        Order* order = order_index_[id];
        if (order == nullptr) [[unlikely]] {
            return false;
        }

        order_index_[id] = nullptr;

        if (order->side == Side::Buy) {
            auto it = std::lower_bound(bids_.begin(), bids_.end(), order->price,
                [](const PriceLevel& lvl, Price p) { return lvl.price < p; });
            if (it != bids_.end() && it->price == order->price) {
                it->remove(order);
                if (it->order_count == 0) {
                    bids_.erase(it);
                }
            }
        } else {
            auto it = std::lower_bound(asks_.begin(), asks_.end(), order->price,
                [](const PriceLevel& lvl, Price p) { return lvl.price > p; });
            if (it != asks_.end() && it->price == order->price) {
                it->remove(order);
                if (it->order_count == 0) {
                    asks_.erase(it);
                }
            }
        }

        pool_.deallocate(order);
        return true;
    }

    [[nodiscard]] std::optional<Price> best_bid() const noexcept {
        return bids_.empty() ? std::nullopt : std::optional<Price>{bids_.back().price};
    }

    [[nodiscard]] std::optional<Price> best_ask() const noexcept {
        return asks_.empty() ? std::nullopt : std::optional<Price>{asks_.back().price};
    }

    [[nodiscard]] std::uint64_t best_bid_volume() const noexcept {
        return bids_.empty() ? 0 : bids_.back().total_volume;
    }

    [[nodiscard]] std::uint64_t best_ask_volume() const noexcept {
        return asks_.empty() ? 0 : asks_.back().total_volume;
    }

    [[nodiscard]] std::size_t active_orders() const noexcept {
        return pool_.allocated();
    }

private:
    PriceLevel& find_or_insert_level(Side side, Price price) noexcept {
        if (side == Side::Buy) {
            // Ascending order: best bid at back()
            auto it = std::lower_bound(bids_.begin(), bids_.end(), price,
                [](const PriceLevel& lvl, Price p) { return lvl.price < p; });
            if (it != bids_.end() && it->price == price) {
                return *it;
            }
            return *bids_.insert(it, PriceLevel{.price = price});
        } else {
            // Descending order: best ask at back()
            auto it = std::lower_bound(asks_.begin(), asks_.end(), price,
                [](const PriceLevel& lvl, Price p) { return lvl.price > p; });
            if (it != asks_.end() && it->price == price) {
                return *it;
            }
            return *asks_.insert(it, PriceLevel{.price = price});
        }
    }

    ObjectPool<Order, MaxOrders> pool_;
    std::vector<Order*> order_index_;
    std::vector<PriceLevel> bids_;
    std::vector<PriceLevel> asks_;
};

} // namespace lob
