#include <benchmark/benchmark.h>
#include <cstdint>
#include "object_pool.hpp"

struct OrderNode {
    std::uint64_t id;
    std::int64_t price;
    std::uint32_t qty;
    OrderNode* prev{nullptr};
    OrderNode* next{nullptr};

    OrderNode(std::uint64_t i, std::int64_t p, std::uint32_t q)
        : id(i), price(p), qty(q) {}
};

static void BM_StandardNewDelete(benchmark::State& state) {
    for (auto _ : state) {
        auto* node = new OrderNode(1001, 50000, 10);
        benchmark::DoNotOptimize(node);
        delete node;
    }
}
BENCHMARK(BM_StandardNewDelete);

static void BM_ObjectPoolAllocDealloc(benchmark::State& state) {
    lob::ObjectPool<OrderNode, 65536> pool;
    for (auto _ : state) {
        auto* node = pool.allocate(1001, 50000, 10);
        benchmark::DoNotOptimize(node);
        pool.deallocate(node);
    }
}
BENCHMARK(BM_ObjectPoolAllocDealloc);

BENCHMARK_MAIN();
