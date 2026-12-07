#include <benchmark/benchmark.h>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>
#include "orderbook.h"

using namespace me;


namespace {

constexpr uint64_t kSeed = 42;
constexpr size_t kNumEvents = 1'000'000;

// SplitMix64 (Steele, Lea, Flood 2014): tiny, fast, fully specified.
class SplitMix64 {
public:
    explicit SplitMix64(uint64_t seed) : state(seed) {}

    uint64_t next() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    // Value in [0, n). Modulo bias is under 1e-12 for these small ranges and,
    // more importantly, is the same on every platform.
    uint64_t below(uint64_t n) { return next() % n; }

    // Value in [lo, hi].
    int64_t between(int64_t lo, int64_t hi) {
        return lo + static_cast<int64_t>(below(static_cast<uint64_t>(hi - lo + 1)));
    }

private:
    uint64_t state;
};

enum class Action : uint8_t { ADD, CANCEL, MODIFY };

struct OrderEvent {
    Action action;
    Order order; // ADD: the order to add. CANCEL: order.id. MODIFY: id, new price, new quantity.
};

// Event mix (percent of events)
constexpr uint64_t kAddPct = 60;
constexpr uint64_t kCancelPct = 25; // the rest (15%) are modifies
constexpr uint64_t kMarketPct = 3;  // share of adds that are market orders
constexpr uint64_t kCrossPct = 10;  // share of limit adds priced through the mid

// Builds the event stream: adds around a slowly drifting mid, cancels and
// modifies aimed at earlier limit orders. Some of those orders will already be
// filled when the cancel/modify arrives, as happens in real markets.
std::vector<OrderEvent> makeOrderFlow(size_t numEvents, uint64_t seed) {
    SplitMix64 rng(seed);
    std::vector<OrderEvent> events;
    events.reserve(numEvents);

    // Limit orders the generator believes may still rest (some will have filled).
    struct LiveOrder { OrderId id; Price price; Side side; };
    std::vector<LiveOrder> live;
    live.reserve(numEvents);

    Price mid = 10'000;
    OrderId nextId = 1;

    auto takeLive = [&]() -> OrderId { // remove and return a random tracked id
        size_t i = rng.below(live.size());
        OrderId id = live[i].id;
        live[i] = live.back();
        live.pop_back();
        return id;
    };

    while (events.size() < numEvents) {
        // Random walk of the mid price: moves one tick on ~1% of events.
        uint64_t drift = rng.below(200);
        if (drift == 0) --mid;
        else if (drift == 1) ++mid;

        uint64_t roll = rng.below(100);

        if (roll < kAddPct || live.empty()) {
            Side side = rng.below(2) == 0 ? Side::BUY : Side::SELL;
            Quantity quantity = static_cast<Quantity>(rng.between(1, 100));

            if (rng.below(100) < kMarketPct) {
                events.push_back({Action::ADD, Order{nextId++, 0, quantity, side, OrderType::MARKET}});
                continue;
            }

            // Passive orders rest 1..20 ticks away; aggressive ones cross by 0..4 ticks.
            int64_t distance = rng.below(100) < kCrossPct ? -rng.between(0, 4) : rng.between(1, 20);
            Price price = side == Side::BUY ? mid - distance : mid + distance;

            events.push_back({Action::ADD, Order{nextId, price, quantity, side, OrderType::LIMIT}});
            live.push_back({nextId++, price, side});
        }
        else if (roll < kAddPct + kCancelPct) {
            Order order{};
            order.id = takeLive();
            events.push_back({Action::CANCEL, order});
        }
        else {
            // Modify: always a new quantity; half the time also a new passive
            // price 1..20 ticks from the current mid. The order keeps its id.
            LiveOrder& target = live[rng.below(live.size())];
            if (rng.below(2) == 0) {
                Price distance = rng.between(1, 20);
                target.price = target.side == Side::BUY ? mid - distance : mid + distance;
            }
            Order order{};
            order.id = target.id;
            order.price = target.price;
            order.quantity = static_cast<Quantity>(rng.between(1, 100));
            events.push_back({Action::MODIFY, order});
        }
    }
    return events;
}

// FNV-1a over the fields of every event, so runs on different machines can
// confirm they replayed the identical stream.
uint64_t fingerprint(const std::vector<OrderEvent>& events) {
    uint64_t hash = 0xCBF29CE484222325ULL;
    auto mix = [&](uint64_t value) {
        for (int i = 0; i < 8; ++i) {
            hash ^= (value >> (i * 8)) & 0xFF;
            hash *= 0x100000001B3ULL;
        }
    };
    for (const OrderEvent& e : events) {
        mix(static_cast<uint64_t>(e.action));
        mix(e.order.id);
        mix(static_cast<uint64_t>(e.order.price));
        mix(e.order.quantity);
        mix(static_cast<uint64_t>(e.order.side));
        mix(static_cast<uint64_t>(e.order.type));
    }
    return hash;
}

const std::vector<OrderEvent>& orderFlow() {
    static const std::vector<OrderEvent> events = makeOrderFlow(kNumEvents, kSeed);
    return events;
}

// Replays every event into the book. Returns the number of trades so the work
// cannot be optimized away.
size_t replay(Orderbook& book, const std::vector<OrderEvent>& events) {
    size_t trades = 0;
    for (const OrderEvent& e : events) {
        switch (e.action) {
            case Action::ADD:
                if (auto result = book.addOrder(e.order)) trades += result->size();
                break;
            case Action::CANCEL:
                book.cancelOrder(e.order.id);
                break;
            case Action::MODIFY:
                book.modifyOrder(e.order.id, e.order.price, e.order.quantity);
                break;
        }
    }
    return trades;
}

} // namespace

static void BM_OrderFlow(benchmark::State& state) {
    const auto& events = orderFlow();
    size_t trades = 0;

    for (auto _ : state) {
        // A fresh book every iteration so each run replays the same stream from
        // an empty book. Building and freeing the 1M-slot pool is not timed.
        state.PauseTiming();
        auto book = std::make_unique<Orderbook>();
        state.ResumeTiming();

        trades = replay(*book, events);
        benchmark::DoNotOptimize(trades);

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
}

BENCHMARK(BM_OrderFlow)->Unit(benchmark::kMillisecond);
BENCHMARK_MAIN();
