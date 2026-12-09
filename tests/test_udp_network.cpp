#include <gtest/gtest.h>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "itch_parser.hpp"
#include "limit_order_book.hpp"
#include "spsc_queue.hpp"
#include "udp_receiver.hpp"

namespace {

void send_udp_packet(int tx_sock, const sockaddr_in& dest, const void* data, std::size_t len) {
    const ssize_t sent = ::sendto(tx_sock, data, len, 0,
                                  reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));
    ASSERT_EQ(sent, static_cast<ssize_t>(len));
}

} // namespace

TEST(UdpNetworkPipelineTest, LoopbackPacketToLimitOrderBookMatch) {
    constexpr std::uint16_t kTestPort = 19876;
    lob::EpollUdpReceiver receiver("127.0.0.1", kTestPort);

    auto queue_ptr = std::make_unique<lob::SPSCQueue<lob::EngineEvent, 1024>>();
    auto book_ptr = std::make_unique<lob::LimitOrderBook<1024>>();
    auto& queue = *queue_ptr;
    auto& book = *book_ptr;

    std::atomic<bool> stop_flag{false};
    std::atomic<std::uint32_t> trades_matched{0};
    std::atomic<std::size_t> events_processed{0};

    // Network Feed Thread: polls epoll and pushes parsed events to SPSCQueue
    std::thread net_thread([&]() {
        while (!stop_flag.load(std::memory_order_acquire)) {
            receiver.poll_packets([&](std::span<const std::byte> packet) {
                while (auto ev = lob::BinaryFeedParser::parse_next(packet)) {
                    while (!queue.try_push(*ev)) {}
                }
            }, /*timeout_ms=*/1);
        }
    });

    // Matching Engine Thread: pops events and updates the LimitOrderBook
    std::thread engine_thread([&]() {
        std::array<lob::Trade, 8> trades{};
        while (!stop_flag.load(std::memory_order_acquire) || events_processed.load(std::memory_order_acquire) < 3) {
            if (auto ev = queue.try_pop()) {
                if (ev->type == lob::MsgType::AddOrder) {
                    const std::uint32_t n = book.add_limit_order(
                        ev->order_id, ev->side, ev->price, ev->quantity, trades.data(), trades.size());
                    trades_matched.fetch_add(n, std::memory_order_relaxed);
                } else if (ev->type == lob::MsgType::CancelOrder) {
                    book.cancel_order(ev->order_id);
                }
                events_processed.fetch_add(1, std::memory_order_release);
            }
        }
    });

    // Publisher Socket: sends 3 packed binary ITCH packets over 127.0.0.1 UDP
    int tx_sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    ASSERT_GE(tx_sock, 0);

    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(kTestPort);
    ::inet_pton(AF_INET, "127.0.0.1", &dest.sin_addr);

    // 1. Add Sell Order #1: 10 @ 50000
    lob::WireAddOrder add_sell{'A', __builtin_bswap64(1), 'S', __builtin_bswap32(10),
                               static_cast<std::int64_t>(__builtin_bswap64(50000))};
    send_udp_packet(tx_sock, dest, &add_sell, sizeof(add_sell));

    // 2. Add Sell Order #2: 10 @ 50010, then immediately cancel it
    lob::WireAddOrder add_sell2{'A', __builtin_bswap64(2), 'S', __builtin_bswap32(10),
                                static_cast<std::int64_t>(__builtin_bswap64(50010))};
    lob::WireCancelOrder cancel_sell2{'X', __builtin_bswap64(2)};

    // Pack two messages into a single coalesced UDP datagram!
    std::array<std::byte, sizeof(add_sell2) + sizeof(cancel_sell2)> coalesced{};
    std::memcpy(coalesced.data(), &add_sell2, sizeof(add_sell2));
    std::memcpy(coalesced.data() + sizeof(add_sell2), &cancel_sell2, sizeof(cancel_sell2));
    send_udp_packet(tx_sock, dest, coalesced.data(), coalesced.size());

    // Wait briefly for first 3 messages, then send crossing Buy Order #3: 10 @ 50000
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    lob::WireAddOrder add_buy{'A', __builtin_bswap64(3), 'B', __builtin_bswap32(10),
                              static_cast<std::int64_t>(__builtin_bswap64(50000))};
    send_udp_packet(tx_sock, dest, &add_buy, sizeof(add_buy));

    // Wait until all 4 events complete
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (events_processed.load(std::memory_order_acquire) < 4 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    stop_flag.store(true, std::memory_order_release);
    net_thread.join();
    engine_thread.join();
    ::close(tx_sock);

    EXPECT_EQ(events_processed.load(), 4ULL);
    EXPECT_EQ(trades_matched.load(), 1U);
    EXPECT_EQ(book.active_orders(), 0ULL);
}
