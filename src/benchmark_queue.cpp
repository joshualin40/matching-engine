#include <benchmark/benchmark.h>
#include "order_flow.h"
#include "spsc_queue.h"

#include <iostream> 
#include <atomic> 
#include <thread> 
#include <vector> 

using namespace me;
using namespace benchmark;

template <typename Queue> 
static void BM_Queue(benchmark::State &state) {
    static Queue queue; 
    std::uint64_t value = 0; 
    if (state.thread_index() == 0) {  // producer
        for (auto _ : state) 
            while (!queue.try_push(value))
                std::this_thread::yield(); 
    }
    else {
        for (auto _ : state) {
            while (!queue.try_pop(value))
                std::this_thread::yield(); 
            benchmark::DoNotOptimize(value);
        }
        state.SetItemsProcessed(state.iterations()); // count each transfer once
    }
}

BENCHMARK(BM_Queue<SPSCQueue<std::uint64_t, 1024>>)
->Threads(2)->UseRealTime()->Iterations(5'000'000)->Repetitions(7)->ReportAggregatesOnly();
BENCHMARK(BM_Queue<MutexQueue<std::uint64_t, 1024>>)
->Threads(2)->UseRealTime()->Iterations(5'000'000)->Repetitions(7)->ReportAggregatesOnly();
BENCHMARK_MAIN();
