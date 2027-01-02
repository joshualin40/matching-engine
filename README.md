## Contents

- [Overview](#overview)
- [Current Features](#current-features)
- [Design](#design)
- [Performance](#performance)
- [Building and Testing](#building-and-testing)
  - [Benchmark](#benchmark)

# Overview

A limit order book and matching engine written in C++23. 

The core of the engine is the order book, which stores resting buy and sell orders. It matches each incoming order against the opposite side of the book, and reports the resulting trades. Orders can be added, cancelled, or modified. The work is split across three threads: a gateway that feeds in a simulated order stream, a matching thread that owns the book, and a publisher that prints the results. Because only the matching thread touches the book, the book itself needs no synchronization. 

The project focuses on low latency. In the benchmark, replaying 1,000,000 order events through the book takes about 37 ms, or roughly 27 million events per second on an Apple M4.

## Current Features

- Limit and market orders
- Three-thread pipeline (gateway → matching → publisher) connected by lock-free SPSC queues
- Price-time priority matching (best price first, then oldest order first)
- `std::pmr` containers for the book and ID lookup, backed by a preallocated buffer 
- Fixed-capacity memory pool for all orders with an intrusive linked list at each price level
- Rejection of bad orders with clear reasons through std::expected
- Unit tests with GoogleTest and a benchmark with Google Benchmark

## Design

The reasoning behind these choices is in [docs/design.md](docs/design.md):

- [Data containers](docs/design.md#data-containers-stdmap-vs-stdpmrmap-vs-stdarray): `std::map` vs `std::pmr::map` vs `std::array`
- [SPSC queue](docs/design.md#lock-free-vs-lock-based-spsc-queue): lock-free vs lock-based
- [Order representation](docs/design.md#order-representation-intrusive-linked-list-and-memory-pool): intrusive linked list and memory pool

## Performance

Measured on an Apple M4 MacBook Pro. The full setup, method and results are in [docs/benchmarks.md](docs/benchmarks.md).

| Metric | Result |
|---|---:|
| Order book throughput | 26.8M events/s |
| Latency per event (p50 / p90 / p99) | 41 / 83 / 167 ns |
| Heap allocations over 1,000,000 events | 4 (down from 836k) |
| Lock-free queue throughput | 42.8M items/s (5.9× the mutex version) |

## Building and Testing

Requirements: a C++23 compiler and CMake 3.28+.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build
```
### Benchmark

`src/benchmark.cpp` replays a fixed, reproducible stream of 1,000,000 order events into a fresh `Orderbook`. See [how the stream is generated](docs/benchmarks.md#order-stream).

Build in Release, or the numbers are unoptimized:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target bench
./build-release/bench
```
