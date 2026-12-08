#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <pthread.h>
#include <sched.h>
#include <thread>
#include <vector>

#include "itch_parser.hpp"
#include "limit_order_book.hpp"
#include "spsc_queue.hpp"

namespace {

void pin_current_thread_to_core(int core_id) noexcept {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core_id, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
}

struct TimedEvent {
    lob::EngineEvent event;
    std::uint64_t enqueue_ns;
};

inline std::uint64_t now_ns() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

std::vector<std::byte> generate_synthetic_feed(std::size_t num_messages) {
    std::vector<std::byte> stream;
    stream.reserve(num_messages * sizeof(lob::WireAddOrder));

    lob::OrderId next_id = 1;
    std::vector<lob::OrderId> active_ids;
    active_ids.reserve(num_messages);

    for (std::size_t i = 0; i < num_messages; ++i) {
        if (i % 3 == 2 && !active_ids.empty()) {
            const lob::OrderId cancel_id = active_ids.back();
            active_ids.pop_back();

            lob::WireCancelOrder msg{};
            msg.msg_type = 'X';
            msg.order_id = __builtin_bswap64(cancel_id);

            const auto* ptr = reinterpret_cast<const std::byte*>(&msg);
            stream.insert(stream.end(), ptr, ptr + sizeof(msg));
        } else {
            const lob::OrderId id = next_id++;
            const char side = (i % 2 == 0) ? 'B' : 'S';
            const std::int64_t price = (side == 'B')
                ? (49995 + static_cast<std::int64_t>(i % 10))
                : (50000 + static_cast<std::int64_t>(i % 10));

            lob::WireAddOrder msg{};
            msg.msg_type = 'A';
            msg.order_id = __builtin_bswap64(id);
            msg.side = side;
            msg.quantity = __builtin_bswap32(10);
            msg.price = static_cast<std::int64_t>(__builtin_bswap64(static_cast<std::uint64_t>(price)));

            const auto* ptr = reinterpret_cast<const std::byte*>(&msg);
            stream.insert(stream.end(), ptr, ptr + sizeof(msg));
            active_ids.push_back(id);
        }
    }
    return stream;
}

void run_benchmark(const std::vector<std::byte>& wire_stream, std::size_t num_messages, bool paced) {
    auto queue_ptr = std::make_unique<lob::SPSCQueue<TimedEvent, 65536>>();
    auto book_ptr = std::make_unique<lob::LimitOrderBook<262144>>();
    auto& queue = *queue_ptr;
    auto& book = *book_ptr;

    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(num_messages);

    std::atomic<bool> start_flag{false};
    std::atomic<bool> feed_done{false};
    std::uint64_t total_trades = 0;

    std::thread producer([&]() {
        pin_current_thread_to_core(0);
        while (!start_flag.load(std::memory_order_acquire)) {}

        std::span<const std::byte> cursor{wire_stream.data(), wire_stream.size()};
        while (true) {
            const std::uint64_t t0 = now_ns();
            auto ev = lob::BinaryFeedParser::parse_next(cursor);
            if (!ev) break;

            TimedEvent timed{*ev, t0};
            while (!queue.try_push(timed)) {}

            if (paced) {
                // Pace to ~500k msgs/sec (2,000 ns interval) to measure unqueued wire-to-book latency
                while ((now_ns() - t0) < 2000) {}
            }
        }
        feed_done.store(true, std::memory_order_release);
    });

    std::thread consumer([&]() {
        pin_current_thread_to_core(2);
        std::array<lob::Trade, 16> trades{};
        while (!start_flag.load(std::memory_order_acquire)) {}

        while (true) {
            if (auto item = queue.try_pop()) {
                if (item->event.type == lob::MsgType::AddOrder) {
                    total_trades += book.add_limit_order(
                        item->event.order_id, item->event.side, item->event.price,
                        item->event.quantity, trades.data(), trades.size());
                } else if (item->event.type == lob::MsgType::CancelOrder) {
                    book.cancel_order(item->event.order_id);
                }
                latencies_ns.push_back(now_ns() - item->enqueue_ns);
            } else if (feed_done.load(std::memory_order_acquire)) {
                break;
            }
        }
    });

    const auto wall_start = std::chrono::steady_clock::now();
    start_flag.store(true, std::memory_order_release);
    producer.join();
    consumer.join();
    const auto wall_end = std::chrono::steady_clock::now();

    const double elapsed_sec = std::chrono::duration<double>(wall_end - wall_start).count();
    const double throughput_mps = (static_cast<double>(latencies_ns.size()) / elapsed_sec) / 1e6;

    std::sort(latencies_ns.begin(), latencies_ns.end());
    const auto pct = [&](double p) -> std::uint64_t {
        const std::size_t idx = static_cast<std::size_t>(p * static_cast<double>(latencies_ns.size() - 1));
        return latencies_ns[idx];
    };

    if (paced) {
        std::printf("\n=== Paced Wire-to-Book Latency (500k msgs/sec) ===\n");
        std::printf("Messages Processed : %zu | Trades: %lu\n", latencies_ns.size(), total_trades);
        std::printf("Latency p50        : %lu ns\n", pct(0.50));
        std::printf("Latency p90        : %lu ns\n", pct(0.90));
        std::printf("Latency p99        : %lu ns\n", pct(0.99));
        std::printf("Latency p99.9      : %lu ns\n", pct(0.999));
    } else {
        std::printf("\n=== Unthrottled Max-Throughput Saturation Test ===\n");
        std::printf("Messages Processed : %zu | Trades: %lu\n", latencies_ns.size(), total_trades);
        std::printf("Peak Throughput    : %.2f M msgs/sec (%.1f ns/msg avg)\n",
                    throughput_mps, 1000.0 / throughput_mps);
    }
}

} // namespace

int main() {
    constexpr std::size_t kNumMessages = 1'000'000;
    const std::vector<std::byte> wire_stream = generate_synthetic_feed(kNumMessages);

    run_benchmark(wire_stream, kNumMessages, false);
    run_benchmark(wire_stream, kNumMessages, true);
    return 0;
}
