#include <benchmark/benchmark.h>
#include <atomic>
#include <cstdint>
#include <thread>
#include "spsc_queue.hpp"

struct OrderEvent {
    std::uint64_t order_id;
    std::int64_t price;
    std::uint32_t quantity;
    char side;
};

static void BM_SPSC_SingleThreadPushPop(benchmark::State& state) {
    lob::SPSCQueue<OrderEvent, 1024> q;
    OrderEvent sample{1001, 50250, 10, 'B'};

    for (auto _ : state) {
        bool pushed = q.try_push(sample);
        benchmark::DoNotOptimize(pushed);
        auto popped = q.try_pop();
        benchmark::DoNotOptimize(popped);
    }
}
BENCHMARK(BM_SPSC_SingleThreadPushPop);

static void BM_SPSC_PingPongRoundTrip(benchmark::State& state) {
    lob::SPSCQueue<OrderEvent, 1024> q_to_consumer;
    lob::SPSCQueue<OrderEvent, 1024> q_to_producer;
    std::atomic<bool> done{false};

    std::thread responder([&]() {
        while (!done.load(std::memory_order_acquire)) {
            if (auto msg = q_to_consumer.try_pop()) {
                while (!q_to_producer.try_push(*msg)) {}
            }
        }
    });

    OrderEvent ping{1, 100, 1, 'B'};
    for (auto _ : state) {
        while (!q_to_consumer.try_push(ping)) {}
        while (!q_to_producer.try_pop().has_value()) {}
    }

    done.store(true, std::memory_order_release);
    responder.join();
}
BENCHMARK(BM_SPSC_PingPongRoundTrip);

BENCHMARK_MAIN();
