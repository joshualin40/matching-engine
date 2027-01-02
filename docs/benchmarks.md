# Benchmarks

Measured on a MacBook Pro (Apple M4, 4P + 6E cores, 16 GB RAM), macOS 26.6.2, Homebrew Clang 23.1.6, `-O3 -DNDEBUG`. To run the benchmarks yourself, see the [README](../README.md#benchmark).

## Contents

- [Order Stream](#order-stream)
- [P50, P90, and P99 Latency](#p50-p90-and-p99-latency)
- [Lock-based vs Lock-free Queues](#lock-based-vs-lock-free-queues)
- [Branching optimization (PR #4)](#branching-optimization-pr-4)
- [Heap allocation optimizations (PR #5/6/10)](#heap-allocation-optimizations-pr-5610)

## Order Stream

`src/benchmark.cpp` replays a fixed stream of 1,000,000 events (60% adds, 25% cancels, 15% modifies) into a fresh `Orderbook`. The stream comes from a seeded SplitMix64 generator and plain integer arithmetic, not `<random>` distributions, whose output varies between standard libraries. Every compiler and platform therefore produces the same orders. The benchmark label prints a fingerprint of the stream: it must read `fp=9d9f8d770b3711c7`, or you are not benchmarking the same flow.

## P50, P90, and P99 Latency

| `BM_OrderFlowLatency` (1 iteration) | Latency per event |
|---|---:|
| p50 | 41 ns (one clock tick) |
| p90 | 83 ns |
| p99 | 167 ns |

Each of the 1,000,000 events is timed individually with `std::chrono::steady_clock`. The first 10% of samples are dropped as warm-up, leaving 900,000.

- **Clock resolution.** The std::chrono::steady_clock advances in steps of about 42 ns on this machine, so the results are multiples of one tick: p50 is one tick, p90 two and p99 four. The p50 is at the limit of what the clock can resolve, so treat it as approximate.
- **Clock overhead.** The samples include some of the cost of reading the clock. Latency is measured in a separate benchmark so that this cost does not affect the previous benchmarking. 

## Lock-based vs Lock-free Queues 

| `BM_Queue` (median of 7 repetitions) | `MutexQueue` | `SPSCQueue` | Change |
|---|---:|---:|---:|
| Time per transfer | 138 ns | 23.4 ns | −83% |
| CPU per transfer | 136 ns | 23.3 ns | −83% |
| Throughput (items/s) | 7.25303M | 42.7573M | 5.9× |

Both queues were benchmarked with one producer thread and one consumer thread passing 5,000,000 `std::uint64_t` values through a 1024-slot queue.

The lock-free queue is much faster. In `MutexQueue`, every push and pop takes the same lock, so the two threads block each other even when they access different slots. In `SPSCQueue`, they can work at the same time and coordinate through an atomic `count`. 

Can we do better? 

## Branching optimization (PR #4)

| `BM_OrderFlow` (9 iterations) | Before | After | Change |
|---|---:|---:|---:|
| Time | 76.6 ms | 76.2 ms | −0.5% |
| CPU | 76.4 ms | 76.2 ms | −0.3% |
| Throughput (items/s) | 13.0823M | 13.1286M | +0.4% |

Both runs: `trades=347.84k`, `fp=9d9f8d770b3711c7`.

Why the benchmark is virtually the same: 
- Compilers emit nearly identical machine code at -O2/-O3 while cache misses dominate runtime (and compile time stays flat since header includes are much larger than one deduplicated block)
- However, it is still better for clean code, forcing logic in bids/asks to be the same 

## Heap allocation optimizations (PR #5/6/10)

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
