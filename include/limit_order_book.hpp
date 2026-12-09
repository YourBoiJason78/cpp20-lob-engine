#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>
#include "object_pool.hpp"

namespace lob {

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

using OrderId = std::uint64_t;
using Price = std::int64_t;
using Quantity = std::uint32_t;

struct PriceLevel;

struct Order {
    OrderId id{0};
    Price price{0};
    Quantity quantity{0};
    Side side{Side::Buy};
    PriceLevel* level{nullptr};
    Order* prev{nullptr};
    Order* next{nullptr};

    Order(OrderId i, Price p, Quantity q, Side s, PriceLevel* lvl) noexcept
        : id(i), price(p), quantity(q), side(s), level(lvl) {}
};

struct PriceLevel {
    Price price{0};
    std::uint64_t total_volume{0};
    std::uint32_t order_count{0};
    Order* head{nullptr};
    Order* tail{nullptr};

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
    }
};

struct Trade {
    OrderId maker_order_id;
    OrderId taker_order_id;
    Price price;
    Quantity quantity;
};

template <std::size_t MaxOrders = 131072>
class LimitOrderBook {
public:
    LimitOrderBook() : order_index_(MaxOrders * 2, nullptr) {}

    LimitOrderBook(const LimitOrderBook&) = delete;
    LimitOrderBook& operator=(const LimitOrderBook&) = delete;

    // Submits a limit order: matches against opposite book first, rests remainder
    std::uint32_t add_limit_order(OrderId id, Side side, Price price, Quantity qty,
                                  Trade* trade_out = nullptr, std::uint32_t max_trades = 0) noexcept {
        if (qty == 0 || id == 0 || id >= order_index_.size() || order_index_[id] != nullptr) [[unlikely]] {
            return 0;
        }

        std::uint32_t trades_recorded = 0;

        if (side == Side::Buy) {
            qty = match_against_asks(id, price, qty, trade_out, max_trades, trades_recorded);
            if (qty > 0) {
                rest_order(id, side, price, qty, bids_);
            }
        } else {
            qty = match_against_bids(id, price, qty, trade_out, max_trades, trades_recorded);
            if (qty > 0) {
                rest_order(id, side, price, qty, asks_);
            }
        }
        return trades_recorded;
    }

    // Cancels an active resting order in O(1) time
    bool cancel_order(OrderId id) noexcept {
        if (id == 0 || id >= order_index_.size()) [[unlikely]] {
            return false;
        }
        Order* order = order_index_[id];
        if (order == nullptr) [[unlikely]] {
            return false;
        }

        PriceLevel* lvl = order->level;
        lvl->remove(order);
        order_index_[id] = nullptr;

        if (lvl->order_count == 0) {
            if (order->side == Side::Buy) {
                bids_.erase(order->price);
            } else {
                asks_.erase(order->price);
            }
        }

        order_pool_.deallocate(order);
        return true;
    }

    [[nodiscard]] std::optional<Price> best_bid() const noexcept {
        if (bids_.empty()) return std::nullopt;
        return bids_.begin()->first;
    }

    [[nodiscard]] std::optional<Price> best_ask() const noexcept {
        if (asks_.empty()) return std::nullopt;
        return asks_.begin()->first;
    }

    [[nodiscard]] std::uint64_t best_bid_volume() const noexcept {
        return bids_.empty() ? 0 : bids_.begin()->second.total_volume;
    }

    [[nodiscard]] std::uint64_t best_ask_volume() const noexcept {
        return asks_.empty() ? 0 : asks_.begin()->second.total_volume;
    }

    [[nodiscard]] std::size_t active_orders() const noexcept {
        return order_pool_.allocated();
    }

private:
    template <typename BookMap>
    void rest_order(OrderId id, Side side, Price price, Quantity qty, BookMap& book) noexcept {
        auto [it, _] = book.try_emplace(price, PriceLevel{price, 0, 0, nullptr, nullptr});
        PriceLevel* lvl = &it->second;

        Order* order = order_pool_.allocate(id, price, qty, side, lvl);
        if (order == nullptr) [[unlikely]] {
            if (lvl->order_count == 0) book.erase(it);
            return;
        }
        lvl->append(order);
        order_index_[id] = order;
    }

    Quantity match_against_asks(OrderId taker_id, Price limit_price, Quantity qty,
                                Trade* trade_out, std::uint32_t max_trades,
                                std::uint32_t& trades_recorded) noexcept {
        while (qty > 0 && !asks_.empty()) {
            auto best_it = asks_.begin();
            if (best_it->first > limit_price) break;

            PriceLevel& lvl = best_it->second;
            while (qty > 0 && lvl.head != nullptr) {
                Order* maker = lvl.head;
                const Quantity fill_qty = (qty < maker->quantity) ? qty : maker->quantity;

                if (trade_out != nullptr && trades_recorded < max_trades) {
                    trade_out[trades_recorded] = Trade{maker->id, taker_id, maker->price, fill_qty};
                }
                ++trades_recorded;

                qty -= fill_qty;
                maker->quantity -= fill_qty;
                lvl.total_volume -= fill_qty;

                if (maker->quantity == 0) {
                    lvl.remove(maker);
                    order_index_[maker->id] = nullptr;
                    order_pool_.deallocate(maker);
                }
            }
            if (lvl.order_count == 0) {
                asks_.erase(best_it);
            }
        }
        return qty;
    }

    Quantity match_against_bids(OrderId taker_id, Price limit_price, Quantity qty,
                                Trade* trade_out, std::uint32_t max_trades,
                                std::uint32_t& trades_recorded) noexcept {
        while (qty > 0 && !bids_.empty()) {
            auto best_it = bids_.begin();
            if (best_it->first < limit_price) break;

            PriceLevel& lvl = best_it->second;
            while (qty > 0 && lvl.head != nullptr) {
                Order* maker = lvl.head;
                const Quantity fill_qty = (qty < maker->quantity) ? qty : maker->quantity;

                if (trade_out != nullptr && trades_recorded < max_trades) {
                    trade_out[trades_recorded] = Trade{maker->id, taker_id, maker->price, fill_qty};
                }
                ++trades_recorded;

                qty -= fill_qty;
                maker->quantity -= fill_qty;
                lvl.total_volume -= fill_qty;

                if (maker->quantity == 0) {
                    lvl.remove(maker);
                    order_index_[maker->id] = nullptr;
                    order_pool_.deallocate(maker);
                }
            }
            if (lvl.order_count == 0) {
                bids_.erase(best_it);
            }
        }
        return qty;
    }

    ObjectPool<Order, MaxOrders> order_pool_;
    std::vector<Order*> order_index_;
    std::map<Price, PriceLevel, std::greater<Price>> bids_;
    std::map<Price, PriceLevel, std::less<Price>> asks_;
};

} // namespace lob
