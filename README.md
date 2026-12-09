# C++20 Low-Latency Limit Order Book, Epoll Feed Handler & Risk Gateway

A zero-allocation, lock-free **Limit Order Book (LOB)**, **edge-triggered `epoll` UDP market-data handler**, and **pre-trade risk gateway** written in modern **C++20**. Designed for deterministic hot-path execution, cache-line isolation, and multi-threaded synchronization without OS mutexes or dynamic heap allocations during order processing.

---

## Architecture

    [ External UDP Feed Publisher ]
                   |  (AF_INET SOCK_DGRAM, packed big-endian ITCH frames)
                   v
       EpollUdpReceiver (EPOLLET)
                   |  (Core 0: Zero-copy std::span + __builtin_bswap)
          BinaryFeedParser
                   |  (Lock-Free, Cache-Line-Padded SPSC Ring Buffer)
           SPSCQueue<Event>
                   |  (Core 2: O(1) ObjectPool + Contiguous Price Ladder)
           LimitOrderBook  --> OrderBookImbalanceStrategy --> PreTradeRiskGateway

### Core Components
* **`include/udp_receiver.hpp` — Edge-Triggered Linux `epoll` UDP Receiver:**
  * Non-blocking `AF_INET` `SOCK_DGRAM` socket configured with `EPOLLET`, `SO_REUSEADDR`, and a 4 MiB `SO_RCVBUF` to absorb microbursts.
  * Drains `recvfrom()` until `EAGAIN` into a 64-byte-aligned buffer and passes `std::span<const std::byte>` slices straight to the parser.
* **`include/itch_parser.hpp` — Zero-Copy Binary Protocol Parser:**
  * Consumes tightly packed `#pragma pack(push, 1)` wire messages via `std::span<const std::byte>` and single-instruction big-endian byte swaps (`__builtin_bswap64` / `__builtin_bswap32`), supporting coalesced multi-message UDP datagrams.
* **`include/spsc_queue.hpp` — Lock-Free SPSC Ring Buffer:**
  * Compile-time power-of-two capacity enforced via C++20 `std::has_single_bit` for single-cycle bitwise wrap-around (`& mask_`).
  * `alignas(64)` isolation on `head_` and `tail_` atomics plus cached shadow indices (`cached_head_`, `cached_tail_`) to prevent MESI false sharing across cores.
* **`include/object_pool.hpp` — O(1) Fixed-Capacity Arena / Object Pool:**
  * Pre-allocates a contiguous slab of `Slot` unions at startup (`std::unique_ptr<std::array<Slot, Capacity>>`) and recycles freed order nodes via an intrusive free list in O(1) pointer arithmetic.
* **`include/limit_order_book.hpp` — Cache-Contiguous Price-Time Priority Matching Engine:**
  * Contiguous sorted `std::vector<PriceLevel>` ladders (`bids_.back()` and `asks_.back()` at the inside quote) combined with intrusive doubly-linked FIFO queues and an O(1) `order_index_` lookup table.
* **`include/risk_gateway.hpp` — OBI Signal Generator & Pre-Trade Risk Gateway:**
  * Computes inside-quote Order-Book Imbalance (`(V_bid - V_ask) / (V_bid + V_ask)`) and validates every outbound order in O(1) time against fat-finger size caps, net position limits, sliding-window rate limits, and an atomic kill switch.

---

## Verified Benchmarks

Measured on a 20-thread x86-64 Linux environment (`-O3 -march=native -DCMAKE_BUILD_TYPE=Release`):

### Component Microbenchmarks (Google Benchmark)
| Benchmark | Mean Latency | Notes |
| :--- | :--- | :--- |
| `BM_SPSC_SingleThreadPushPop` | **3.44 ns** | Hot-cache enqueue + dequeue |
| `BM_ObjectPoolAllocDealloc` | **2.10 ns** | **4.3x faster** than `new`/`delete` (9.19 ns) |
| `BM_LOB_AddAndCancel` | **6.97 ns** | Contiguous price ladder + O(1) cancel |
| `BM_LOB_AddAndMatch` | **4.00 ns** | Resting order insert + cross-spread execution |

### End-to-End Core-Pinned Pipeline (`1,000,000` Binary Wire Messages)
* **Peak Unthrottled Throughput:** `14.36 M msgs/sec` (`69.7 ns/msg` average)
* **Paced Wire-to-Book Latency (`500k msgs/sec`):**
  * **p50 (Median):** `178 ns`
  * **p90:** `227 ns`

---

## Build & Run

    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j
    ctest --test-dir build --output-on-failure

    # Single-process wire-to-book profiler & microbenchmarks
    ./build/lob_engine
    ./build/bench_lob

    # Multi-process live UDP network demo (two terminals or backgrounded)
    ./build/live_gateway 19999 &
    ./build/feed_publisher 19999 100000
