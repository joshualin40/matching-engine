# Matching Engine

A limit order book and matching engine written in C++23. 

## Current Features

- Limit and market orders
- Order cancellation by ID in O(1) lookup
- Price-time priority matching (best price first, then oldest order first)
- Fixed-capacity memory pool, so the hot path does no heap allocation for orders
- Rejection of bad orders with clear reasons (`ZeroQuantity`, `DuplicateId`, `PoolFull`) through `std::expected`
- Debug invariant checks for every price level
- Unit tests with GoogleTest and a benchmark with Google Benchmark

## Benchmarking

### Branching optimization (PR #4)

| `BM_OrderFlow` (9 iterations) | Before | After | Change |
|---|---:|---:|---:|
| Time | 76.6 ms | 76.2 ms | −0.5% |
| CPU | 76.4 ms | 76.2 ms | −0.3% |
| Throughput (items/s) | 13.0823M | 13.1286M | +0.4% |

Both runs: `trades=347.84k`, `fp=9d9f8d770b3711c7`.

Why the benchmark is virtually the same: 
- Compilers emit nearly identical machine code at -O2/-O3 while cache misses dominate runtime (and compile time stays flat since header includes are much larger than one deduplicated block)
- However, it is still better for clean code, forcing logic in bids/asks to be the same 

### Heap allocation optimizations (PR #5/6/10)

Various optimizations were made to reduce heap allocations in the hot path. Allocations were counted by overloading the global `operator new` in the benchmark build.

| `BM_OrderFlow` (9 iterations) | Before | After | Change |
|---|---:|---:|---:|
| Time | 79.4 ms | 37.3 ms | −53% |
| CPU | 79.2 ms | 37.2 ms | −53% |
| **Heap allocations** | **836.431k** | **4** | **−99.99%** |
| Throughput (items/s) | 12.6264M | 26.8458M | 2.13× |

Both runs: `fp=9d9f8d770b3711c7`. Trades went from `347.84k` to `362.317k` only because trades from `modifyOrder()` are now counted.

| Step | Allocations | Time | Throughput (items/s) |
|---|---:|---:|---:|
| Baseline | 836.431k | 79.4 ms | 12.6264M |
| 1. Reserve hash buckets | 836.414k | ~70 ms | 15.3136M |
| 2. Reuse trade buffer | 500.012k | ~65 ms | 19.3603M |
| 3. Pool map nodes | 45 | 37.9 ms | 26.3735M |
| 4. Back pool with a monotonic buffer | 4 | 37.3 ms | 26.8458M |

1. **Reserve hash buckets.** The `Orderbook` constructor calls `lookup.reserve(ORDER_CAPACITY)`, so the hash map does not need to rehash as the book fills. This removes few allocations, but avoids the cost of rehashing.
2. **Reuse one trade buffer.** `addOrder()` takes a `std::vector<Trade>&` from the caller instead of creating a new vector on each call. The original signature remains as a wrapper that returns a vector.
3. **Pool map nodes.** The `bids`, `asks` and `lookup` maps are now `std::pmr` containers sharing one `std::pmr::unsynchronized_pool_resource`, which recycles freed nodes instead of allocating on the global heap for each one. `modifyOrder()` was also changed to reuse the caller's trade buffer, which removed the last ~14k allocations.
4. **Back the pool with a monotonic buffer.** The node pool uses upstream resource `std::pmr::monotonic_buffer_resource`, sized from `ORDER_CAPACITY` and allocated up front, instead of from the heap. 

## Building and Testing

Requirements: a C++23 compiler, CMake 3.28+, and [Google Benchmark](https://github.com/google/benchmark) installed. GoogleTest is vendored in `external/`.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

To build with AddressSanitizer so the pool poisoning is enforced:

```bash
cmake -S . -B build-asan -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer"
cmake --build build-asan
ctest --test-dir build-asan
```

### Benchmark

`src/benchmark.cpp` replays a fixed stream of 1,000,000 events (60% adds, 25% cancels, 15% modifies) into a fresh `Orderbook`. The stream comes from a seeded SplitMix64 generator and plain integer arithmetic, not `<random>` distributions, whose output varies between standard libraries. Every compiler and platform therefore produces the same orders. The benchmark label prints a fingerprint of the stream: it must read `fp=9d9f8d770b3711c7`, or you are not benchmarking the same flow.

Build in Release, or the numbers are unoptimized:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target bench
./build-release/bench
```