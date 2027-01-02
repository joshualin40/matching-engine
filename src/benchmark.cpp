#include <benchmark/benchmark.h>
#include "order_flow.h"
#include "spsc_queue.h"

#include <iostream> 
#include <atomic> 
#include <cstdlib> 
#include <new>
#include <chrono> 
#include <vector> 

static std::atomic<std::size_t> allocations{0};

void *operator new(std::size_t size)
{
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (void *p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc{};
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

using namespace me;
using namespace benchmark;

static void BM_OrderFlow(benchmark::State &state)
{
    const auto &events = orderFlow();
    size_t trades = 0;

    std::size_t replayAllocations = 0;
    for (auto _ : state)
    {
        // A fresh book every iteration so each run replays the same stream from
        // an empty book. Building and freeing the 1M-slot pool is not timed.
        state.PauseTiming();
        auto book = std::make_unique<Orderbook>();
        state.ResumeTiming();
        
        std::size_t before = allocations.load(std::memory_order_relaxed);
        trades = replay(*book, events);
        benchmark::DoNotOptimize(trades);
        replayAllocations += allocations.load(std::memory_order_relaxed) - before;

        state.PauseTiming();
        book.reset();
        state.ResumeTiming();
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations() * events.size()));
    state.counters["trades"] = static_cast<double>(trades);
    char label[32];
    std::snprintf(label, sizeof(label), "fp=%016llx",
                  static_cast<unsigned long long>(fingerprint(events)));
    state.SetLabel(label);


    state.counters["allocs"] = benchmark::Counter(
    static_cast<double>(replayAllocations), benchmark::Counter::kAvgIterations);
}

static void BM_OrderFlowLatency(benchmark::State &state) {
    const auto &events = orderFlow();
    size_t trades = 0;

    Clock clock; 
    std::vector<int64_t> samples; 
    samples.reserve(events.size()); 

    for (auto _ : state)
    {
        // A fresh book every iteration so each run replays the same stream from
        // an empty book. Building and freeing the 1M-slot pool is not timed.
        state.PauseTiming();
        auto book = std::make_unique<Orderbook>();
        state.ResumeTiming();
        
        trades = replayTimed(*book, events, clock, samples);
        benchmark::DoNotOptimize(trades);

        state.PauseTiming();
        book.reset();
        state.ResumeTiming();
    }

        // drop the first 10% as warm-up, before sorting
    samples.erase(samples.begin(), samples.begin() + samples.size() / 10);
    std::sort(samples.begin(), samples.end());

    state.counters["p50_ns"] = percentile(samples, 50);
    state.counters["p90_ns"] = percentile(samples, 90);
    state.counters["p99_ns"] = percentile(samples, 99);
}

BENCHMARK(BM_OrderFlow)->Unit(benchmark::kMillisecond)->Iterations(9);
BENCHMARK(BM_OrderFlowLatency)->Unit(benchmark::kMillisecond)->Iterations(1);
BENCHMARK_MAIN();
