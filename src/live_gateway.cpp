#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <pthread.h>
#include <sched.h>
#include <thread>

#include "itch_parser.hpp"
#include "limit_order_book.hpp"
#include "risk_gateway.hpp"
#include "spsc_queue.hpp"
#include "udp_receiver.hpp"

namespace {

std::atomic<bool> g_running{true};

void handle_sigint(int) noexcept {
    g_running.store(false, std::memory_order_release);
}

void pin_thread(int core_id) noexcept {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core_id, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
}

inline std::uint64_t now_ns() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

} // namespace

int main(int argc, char** argv) {
    const std::uint16_t port = (argc > 1) ? static_cast<std::uint16_t>(std::atoi(argv[1])) : 19999;
    std::signal(SIGINT, handle_sigint);

    lob::EpollUdpReceiver receiver("127.0.0.1", port);
    auto queue_ptr = std::make_unique<lob::SPSCQueue<lob::EngineEvent, 65536>>();
    auto book_ptr = std::make_unique<lob::LimitOrderBook<262144>>();
    auto& queue = *queue_ptr;
    auto& book = *book_ptr;

    lob::PreTradeRiskGateway risk({
        .max_order_qty = 50,
        .max_net_position = 200,
        .max_orders_per_window = 20,
        .window_ns = 1'000'000
    });
    lob::OrderBookImbalanceStrategy strategy(/*threshold=*/0.65, /*clip_size=*/10);

    std::atomic<std::uint64_t> rx_packets{0};
    std::atomic<std::uint64_t> rx_events{0};
    std::uint64_t market_trades = 0;
    std::uint64_t strategy_signals = 0;
    std::uint64_t risk_approved = 0;
    std::uint64_t risk_rejected = 0;

    std::thread net_thread([&]() {
        pin_thread(0);
        while (g_running.load(std::memory_order_acquire)) {
            receiver.poll_packets([&](std::span<const std::byte> pkt) {
                rx_packets.fetch_add(1, std::memory_order_relaxed);
                while (auto ev = lob::BinaryFeedParser::parse_next(pkt)) {
                    while (!queue.try_push(*ev) && g_running.load(std::memory_order_acquire)) {}
                    rx_events.fetch_add(1, std::memory_order_relaxed);
                }
            }, /*timeout_ms=*/1);
        }
    });

    std::thread engine_thread([&]() {
        pin_thread(2);
        std::array<lob::Trade, 16> trades{};
        while (g_running.load(std::memory_order_acquire)) {
            if (auto ev = queue.try_pop()) {
                if (ev->type == lob::MsgType::AddOrder) {
                    market_trades += book.add_limit_order(
                        ev->order_id, ev->side, ev->price, ev->quantity, trades.data(), trades.size());
                } else if (ev->type == lob::MsgType::CancelOrder) {
                    book.cancel_order(ev->order_id);
                }

                if (auto sig = strategy.evaluate(book)) {
                    ++strategy_signals;
                    if (risk.validate_and_record(*sig, now_ns()) == lob::RiskRejectReason::None) {
                        ++risk_approved;
                        market_trades += book.add_limit_order(
                            sig->order_id, sig->side, sig->price, sig->quantity, trades.data(), trades.size());
                    } else {
                        ++risk_rejected;
                    }
                }
            }
        }
    });

    std::printf("Live gateway listening on 127.0.0.1:%u (Ctrl+C to stop)...\n", port);
    net_thread.join();
    engine_thread.join();

    std::printf("\n=== Live Gateway Session Summary ===\n");
    std::printf("UDP Packets RX     : %lu\n", rx_packets.load());
    std::printf("Wire Events Parsed : %lu\n", rx_events.load());
    std::printf("Market Trades      : %lu\n", market_trades);
    std::printf("OBI Signals Emitted: %lu\n", strategy_signals);
    std::printf("Risk Approved      : %lu\n", risk_approved);
    std::printf("Risk Rejected      : %lu\n", risk_rejected);
    std::printf("Final Net Position : %ld\n", risk.net_position());
    return 0;
}
