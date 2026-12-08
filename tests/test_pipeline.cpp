#include <gtest/gtest.h>
#include <array>
#include <cstring>
#include <thread>
#include <vector>
#include "itch_parser.hpp"
#include "limit_order_book.hpp"
#include "spsc_queue.hpp"

namespace {

void append_add_msg(std::vector<std::byte>& stream, std::uint64_t id, char side,
                    std::uint32_t qty, std::int64_t price) {
    lob::WireAddOrder msg{};
    msg.msg_type = 'A';
    msg.order_id = __builtin_bswap64(id);
    msg.side = side;
    msg.quantity = __builtin_bswap32(qty);
    msg.price = static_cast<std::int64_t>(__builtin_bswap64(static_cast<std::uint64_t>(price)));

    const auto* ptr = reinterpret_cast<const std::byte*>(&msg);
    stream.insert(stream.end(), ptr, ptr + sizeof(msg));
}

void append_cancel_msg(std::vector<std::byte>& stream, std::uint64_t id) {
    lob::WireCancelOrder msg{};
    msg.msg_type = 'X';
    msg.order_id = __builtin_bswap64(id);

    const auto* ptr = reinterpret_cast<const std::byte*>(&msg);
    stream.insert(stream.end(), ptr, ptr + sizeof(msg));
}

} // namespace

TEST(EndToEndPipelineTest, BinaryStreamToMatchingEngine) {
    std::vector<std::byte> wire_bytes;
    append_add_msg(wire_bytes, 101, 'S', 10, 50000);
    append_add_msg(wire_bytes, 102, 'S', 10, 50010);
    append_cancel_msg(wire_bytes, 102);
    append_add_msg(wire_bytes, 103, 'B', 10, 50000); // Crosses 101

    lob::SPSCQueue<lob::EngineEvent, 1024> queue;
    lob::LimitOrderBook<1024> book;
    std::atomic<bool> feed_done{false};
    std::uint32_t total_trades = 0;

    std::thread feed_thread([&]() {
        std::span<const std::byte> cursor{wire_bytes.data(), wire_bytes.size()};
        while (auto ev = lob::BinaryFeedParser::parse_next(cursor)) {
            while (!queue.try_push(*ev)) {}
        }
        feed_done.store(true, std::memory_order_release);
    });

    std::thread engine_thread([&]() {
        std::array<lob::Trade, 4> trades{};
        while (!feed_done.load(std::memory_order_acquire) || true) {
            if (auto ev = queue.try_pop()) {
                if (ev->type == lob::MsgType::AddOrder) {
                    total_trades += book.add_limit_order(ev->order_id, ev->side, ev->price,
                                                         ev->quantity, trades.data(), trades.size());
                } else if (ev->type == lob::MsgType::CancelOrder) {
                    book.cancel_order(ev->order_id);
                }
            } else if (feed_done.load(std::memory_order_acquire)) {
                break;
            }
        }
    });

    feed_thread.join();
    engine_thread.join();

    EXPECT_EQ(total_trades, 1U);
    EXPECT_EQ(book.active_orders(), 0ULL);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}
