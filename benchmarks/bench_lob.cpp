#include <benchmark/benchmark.h>
#include <array>
#include "limit_order_book.hpp"

static void BM_LOB_AddAndCancel(benchmark::State& state) {
    lob::LimitOrderBook<131072> book;
    // Pre-populate 100 price levels on each side so tree depth is realistic
    for (lob::OrderId i = 1; i <= 100; ++i) {
        book.add_limit_order(i, lob::Side::Buy, 10000 - static_cast<lob::Price>(i), 10);
        book.add_limit_order(i + 100, lob::Side::Sell, 10001 + static_cast<lob::Price>(i), 10);
    }

    lob::OrderId next_id = 1000;
    for (auto _ : state) {
        book.add_limit_order(next_id, lob::Side::Buy, 9950, 10);
        book.cancel_order(next_id);
        ++next_id;
        if (next_id >= 260000) next_id = 1000;
    }
}
BENCHMARK(BM_LOB_AddAndCancel);

static void BM_LOB_AddAndMatch(benchmark::State& state) {
    lob::LimitOrderBook<131072> book;
    std::array<lob::Trade, 4> trades{};
    lob::OrderId next_id = 1;

    for (auto _ : state) {
        book.add_limit_order(next_id, lob::Side::Sell, 10000, 10);
        book.add_limit_order(next_id + 1, lob::Side::Buy, 10000, 10, trades.data(), trades.size());
        next_id += 2;
        if (next_id >= 260000) next_id = 1;
    }
}
BENCHMARK(BM_LOB_AddAndMatch);

BENCHMARK_MAIN();
