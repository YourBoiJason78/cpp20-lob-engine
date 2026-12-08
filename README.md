# C++20 Low-Latency Limit Order Book & Binary Feed Engine

A zero-allocation, lock-free **Limit Order Book (LOB)** and **ITCH-style binary market-data replay engine** written in modern **C++20**. Designed to demonstrate deterministic hot-path execution, cache-line awareness, and multi-threaded synchronization without OS mutexes or dynamic heap allocations during order processing.

---

## Architecture

    [ Packed Big-Endian Wire Stream ]
                   |
                   v  (Core 0: Zero-copy std::span + __builtin_bswap)
          BinaryFeedParser
                   |
                   v  (Lock-Free, Cache-Line-Padded SPSC Ring Buffer)
           SPSCQueue<Event>
                   |
                   v  (Core 2: O(1) ObjectPool + Intrusive PriceLevel Lists)
           LimitOrderBook  --> Trade Executions

### Core Components
* **`include/spsc_queue.hpp` — Lock-Free SPSC Ring Buffer:**
  * Compile-time power-of-two capacity enforced via C++20 `std::has_single_bit` for single-cycle bitwise wrap-around (`& mask_`).
  * `alignas(64)` isolation on `head_` and `tail_` atomics plus thread-local cached shadow indices (`cached_head_`, `cached_tail_`) to prevent MESI false sharing across cores.
  * Paired `std::memory_order_acquire` / `std::memory_order_release` semantics without full `seq_cst` fences.
* **`include/object_pool.hpp` — O(1) Fixed-Capacity Arena / Object Pool:**
  * Pre-allocates a contiguous slab of `Slot` unions at startup (`std::unique_ptr<std::array<Slot, Capacity>>`) and recycles freed order nodes via an intrusive free list in O(1) pointer arithmetic.
  * Uses C++20 `std::construct_at` and `std::destroy_at` with zero `malloc`/`free` calls on the matching path.
* **`include/limit_order_book.hpp` — Price-Time Priority Matching Engine:**
  * Integer tick representation (`std::int64_t`) eliminating floating-point precision errors.
  * Intrusive doubly-linked FIFO queues per `PriceLevel` combined with a contiguous `order_index_` table for O(1) order cancellation anywhere in the queue.
* **`include/itch_parser.hpp` — Zero-Copy Binary Protocol Parser:**
  * Consumes tightly packed `#pragma pack(push, 1)` wire messages via `std::span<const std::byte>` and single-instruction big-endian byte swaps (`__builtin_bswap64` / `__builtin_bswap32`).

---

## Verified Benchmarks

Measured on a 20-thread x86-64 Linux environment (`-O3 -march=native -DCMAKE_BUILD_TYPE=Release`):

### Component Microbenchmarks (Google Benchmark)
| Benchmark | Mean Latency | Notes |
| :--- | :--- | :--- |
| `BM_SPSC_SingleThreadPushPop` | **3.44 ns** | Hot-cache enqueue + dequeue |
| `BM_ObjectPoolAllocDealloc` | **2.10 ns** | **4.3x faster** than `new`/`delete` (9.19 ns) |
| `BM_LOB_AddAndCancel` | **11.1 ns** | 100 active levels per side + O(1) cancel |
| `BM_LOB_AddAndMatch` | **31.0 ns** | Resting order insert + cross-spread execution |

### End-to-End Core-Pinned Pipeline (`1,000,000` Binary Wire Messages)
* **Peak Unthrottled Throughput:** `14.36 M msgs/sec` (`69.6 ns/msg` average)
* **Paced Wire-to-Book Latency (`500k msgs/sec`):**
  * **p50 (Median):** `279 ns`
  * **p90:** `327 ns`
  * **p99:** `8,514 ns` *(OS timer-interrupt jitter on non-isolated WSL2 cores)*

---

## Build & Run

    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j
    ctest --test-dir build --output-on-failure
    ./build/lob_engine
