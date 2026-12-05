#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <set>
#include <type_traits>
#include <unordered_set>
#include <vector>

#include "memory_pool.h"
#include "types.h"

using namespace me;

namespace {

// ---------------------------------------------------------------------------
// Helper types
// ---------------------------------------------------------------------------

// Smallest type the pool accepts (sizeof(T) >= 8).
struct Small {
    std::uint64_t value{};
};

// Larger payload to make sure slots don't overlap for multi-cache-line types.
struct Big {
    std::uint64_t data[20]{}; // 160 bytes, spans multiple 64-byte lines
};

// Over-aligned type: the pool must honour alignof(T) when it exceeds 64.
struct alignas(128) OverAligned {
    std::uint64_t value{};
};

// Tracks constructor / destructor calls so we can verify deallocate()
// runs the destructor exactly once.
struct Tracked {
    static inline int constructed = 0;
    static inline int destroyed = 0;
    static void reset() { constructed = destroyed = 0; }

    explicit Tracked(std::uint64_t v) : value(v) { ++constructed; }
    ~Tracked() { ++destroyed; }

    std::uint64_t value{};
};

std::uintptr_t addr(const void* p) { return reinterpret_cast<std::uintptr_t>(p); }

constexpr std::size_t kN = 16;

template <typename T, std::size_t N>
std::vector<T*> drain(MemoryPool<T, N>& pool) {
    std::vector<T*> out;
    while (T* p = pool.allocate()) out.push_back(p);
    return out;
}

// ---------------------------------------------------------------------------
// Compile-time properties
// ---------------------------------------------------------------------------

using SmallPool = MemoryPool<Small, kN>;
static_assert(!std::is_copy_constructible_v<SmallPool>);
static_assert(!std::is_copy_assignable_v<SmallPool>);
static_assert(!std::is_move_constructible_v<SmallPool>);
static_assert(!std::is_move_assignable_v<SmallPool>);
static_assert(std::is_default_constructible_v<SmallPool>);
static_assert(noexcept(std::declval<SmallPool&>().allocate()));
static_assert(noexcept(std::declval<SmallPool&>().deallocate(nullptr)));

// ---------------------------------------------------------------------------
// Construction / initial state
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, FreshPoolIsNotFull) {
    MemoryPool<Small, kN> pool;
    EXPECT_FALSE(pool.isFull());
}

TEST(MemoryPoolTest, FirstAllocationIsNonNull) {
    MemoryPool<Small, kN> pool;
    EXPECT_NE(pool.allocate(), nullptr);
}

// ---------------------------------------------------------------------------
// Capacity
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, AllocatesExactlyNSlots) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    EXPECT_EQ(ptrs.size(), kN);
}

TEST(MemoryPoolTest, IsFullOnlyAfterLastSlotAllocated) {
    MemoryPool<Small, kN> pool;
    for (std::size_t i = 0; i < kN; ++i) {
        EXPECT_FALSE(pool.isFull()) << "full before allocating slot " << i;
        ASSERT_NE(pool.allocate(), nullptr) << "slot " << i;
    }
    EXPECT_TRUE(pool.isFull());
}

TEST(MemoryPoolTest, AllocateReturnsNullWhenExhausted) {
    MemoryPool<Small, kN> pool;
    drain(pool);
    EXPECT_EQ(pool.allocate(), nullptr);
    EXPECT_EQ(pool.allocate(), nullptr); // repeatedly
    EXPECT_TRUE(pool.isFull());
}

TEST(MemoryPoolTest, MinimumCapacityOfTwo) {
    MemoryPool<Small, 2> pool;
    Small* a = pool.allocate();
    Small* b = pool.allocate();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_NE(a, b);
    EXPECT_TRUE(pool.isFull());
    EXPECT_EQ(pool.allocate(), nullptr);
}

TEST(MemoryPoolTest, LargeCapacity) {
    constexpr std::size_t kLarge = 100'000;
    auto pool = std::make_unique<MemoryPool<Small, kLarge>>();
    auto ptrs = drain(*pool);
    EXPECT_EQ(ptrs.size(), kLarge);
    std::unordered_set<Small*> unique(ptrs.begin(), ptrs.end());
    EXPECT_EQ(unique.size(), kLarge);
}

// ---------------------------------------------------------------------------
// Address properties
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, AllocatedPointersAreDistinct) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    std::set<Small*> unique(ptrs.begin(), ptrs.end());
    EXPECT_EQ(unique.size(), kN);
}

TEST(MemoryPoolTest, FirstAllocationsComeOutInAddressOrder) {
    // The free list is threaded slot[0] -> slot[1] -> ... on construction.
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    EXPECT_TRUE(std::is_sorted(ptrs.begin(), ptrs.end(),
                               [](Small* a, Small* b) { return addr(a) < addr(b); }));
}

TEST(MemoryPoolTest, SlotsAreCacheLineAligned) {
    MemoryPool<Small, kN> pool;
    for (Small* p : drain(pool)) {
        EXPECT_EQ(addr(p) % 64, 0u) << "pointer " << p;
    }
}

TEST(MemoryPoolTest, SlotsDoNotShareCacheLines) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    std::set<std::uintptr_t> lines;
    for (Small* p : ptrs) lines.insert(addr(p) / 64);
    EXPECT_EQ(lines.size(), kN);
}

TEST(MemoryPoolTest, BigSlotsDoNotOverlap) {
    MemoryPool<Big, kN> pool;
    auto ptrs = drain(pool);
    std::sort(ptrs.begin(), ptrs.end(), [](Big* a, Big* b) { return addr(a) < addr(b); });
    for (std::size_t i = 1; i < ptrs.size(); ++i) {
        EXPECT_GE(addr(ptrs[i]) - addr(ptrs[i - 1]), sizeof(Big));
        EXPECT_EQ(addr(ptrs[i]) % 64, 0u);
    }
}

TEST(MemoryPoolTest, OverAlignedTypeHonoursAlignment) {
    MemoryPool<OverAligned, kN> pool;
    auto ptrs = drain(pool);
    ASSERT_EQ(ptrs.size(), kN);
    for (OverAligned* p : ptrs) {
        EXPECT_EQ(addr(p) % alignof(OverAligned), 0u) << "pointer " << p;
    }
}

TEST(MemoryPoolTest, OrderSlotsAreAlignedForOrder) {
    MemoryPool<Order, kN> pool;
    for (Order* p : drain(pool)) {
        EXPECT_EQ(addr(p) % alignof(Order), 0u);
    }
}

// ---------------------------------------------------------------------------
// Data integrity
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, ObjectsDoNotCorruptEachOther) {
    MemoryPool<Big, kN> pool;
    auto ptrs = drain(pool);
    for (std::size_t i = 0; i < ptrs.size(); ++i) {
        Big* b = std::construct_at(ptrs[i]);
        for (auto& w : b->data) w = 0xA5A5'0000'0000'0000ULL | i;
    }
    for (std::size_t i = 0; i < ptrs.size(); ++i) {
        for (auto w : ptrs[i]->data) ASSERT_EQ(w, 0xA5A5'0000'0000'0000ULL | i) << "slot " << i;
    }
}

TEST(MemoryPoolTest, FreeingOneSlotDoesNotDisturbOthers) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    for (std::size_t i = 0; i < ptrs.size(); ++i) std::construct_at(ptrs[i], Small{i * 7});

    // Free every other slot (the free-list writes into those slots).
    for (std::size_t i = 0; i < ptrs.size(); i += 2) pool.deallocate(ptrs[i]);

    for (std::size_t i = 1; i < ptrs.size(); i += 2) EXPECT_EQ(ptrs[i]->value, i * 7);
}

TEST(MemoryPoolTest, WorksWithOrder) {
    MemoryPool<Order, kN> pool;
    std::vector<Order*> orders;
    for (OrderId id = 0; id < kN; ++id) {
        Order* slot = pool.allocate();
        ASSERT_NE(slot, nullptr);
        orders.push_back(std::construct_at(slot, id, Price(100 + id), Quantity(10 * id),
                                           id % 2 ? Side::BUY : Side::SELL, OrderType::LIMIT));
    }
    EXPECT_TRUE(pool.isFull());

    for (OrderId id = 0; id < kN; ++id) {
        const Order* o = orders[id];
        EXPECT_EQ(o->id, id);
        EXPECT_EQ(o->price, Price(100 + id));
        EXPECT_EQ(o->quantity, Quantity(10 * id));
        EXPECT_EQ(o->side, id % 2 ? Side::BUY : Side::SELL);
        EXPECT_EQ(o->type, OrderType::LIMIT);
        EXPECT_EQ(o->next, nullptr);
        EXPECT_EQ(o->prev, nullptr);
    }

    for (Order* o : orders) pool.deallocate(o);
    EXPECT_FALSE(pool.isFull());
}

// ---------------------------------------------------------------------------
// Deallocation
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, DeallocateMakesPoolNotFull) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    ASSERT_TRUE(pool.isFull());
    pool.deallocate(ptrs.back());
    EXPECT_FALSE(pool.isFull());
}

TEST(MemoryPoolTest, DeallocateNullIsNoOp) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    pool.deallocate(nullptr);
    EXPECT_TRUE(pool.isFull());
    EXPECT_EQ(pool.allocate(), nullptr);
}

TEST(MemoryPoolTest, DeallocateNullOnFreshPoolKeepsCapacity) {
    MemoryPool<Small, kN> pool;
    pool.deallocate(nullptr);
    EXPECT_EQ(drain(pool).size(), kN);
}

TEST(MemoryPoolTest, FreedSlotIsReusedImmediately) {
    MemoryPool<Small, kN> pool;
    Small* a = pool.allocate();
    pool.deallocate(a);
    EXPECT_EQ(pool.allocate(), a);
}

TEST(MemoryPoolTest, FreeListIsLifo) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);

    // Free in a scrambled order; expect them back in reverse order of freeing.
    std::vector<Small*> freed = {ptrs[3], ptrs[0], ptrs[7], ptrs[1]};
    for (Small* p : freed) pool.deallocate(p);

    for (auto it = freed.rbegin(); it != freed.rend(); ++it) EXPECT_EQ(pool.allocate(), *it);
    EXPECT_TRUE(pool.isFull());
}

TEST(MemoryPoolTest, FullDrainAndRefillReturnsSameSlotSet) {
    MemoryPool<Small, kN> pool;
    auto first = drain(pool);
    for (Small* p : first) pool.deallocate(p);
    EXPECT_FALSE(pool.isFull());

    auto second = drain(pool);
    ASSERT_EQ(second.size(), kN);
    std::set<Small*> a(first.begin(), first.end()), b(second.begin(), second.end());
    EXPECT_EQ(a, b);
}

TEST(MemoryPoolTest, ExactlyFreedCountCanBeReallocated) {
    MemoryPool<Small, kN> pool;
    auto ptrs = drain(pool);
    constexpr std::size_t kFree = 5;
    for (std::size_t i = 0; i < kFree; ++i) pool.deallocate(ptrs[i]);

    for (std::size_t i = 0; i < kFree; ++i) EXPECT_NE(pool.allocate(), nullptr) << i;
    EXPECT_TRUE(pool.isFull());
    EXPECT_EQ(pool.allocate(), nullptr);
}

TEST(MemoryPoolTest, RepeatedAllocFreeOfSingleSlotNeverLeaks) {
    MemoryPool<Small, kN> pool;
    for (int i = 0; i < 10'000; ++i) {
        Small* p = pool.allocate();
        ASSERT_NE(p, nullptr) << "iteration " << i;
        pool.deallocate(p);
    }
    EXPECT_EQ(drain(pool).size(), kN);
}

TEST(MemoryPoolTest, ManyFullCyclesPreserveCapacity) {
    MemoryPool<Small, kN> pool;
    for (int cycle = 0; cycle < 100; ++cycle) {
        auto ptrs = drain(pool);
        ASSERT_EQ(ptrs.size(), kN) << "cycle " << cycle;
        ASSERT_TRUE(pool.isFull());
        for (Small* p : ptrs) pool.deallocate(p);
        ASSERT_FALSE(pool.isFull());
    }
}

// ---------------------------------------------------------------------------
// Destructor semantics
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, AllocateDoesNotConstruct) {
    Tracked::reset();
    MemoryPool<Tracked, kN> pool;
    drain(pool);
    EXPECT_EQ(Tracked::constructed, 0);
    EXPECT_EQ(Tracked::destroyed, 0);
}

TEST(MemoryPoolTest, DeallocateRunsDestructorOnce) {
    Tracked::reset();
    MemoryPool<Tracked, kN> pool;
    Tracked* t = std::construct_at(pool.allocate(), 42);
    EXPECT_EQ(Tracked::constructed, 1);
    pool.deallocate(t);
    EXPECT_EQ(Tracked::destroyed, 1);
}

TEST(MemoryPoolTest, DeallocateNullDoesNotRunDestructor) {
    Tracked::reset();
    MemoryPool<Tracked, kN> pool;
    pool.deallocate(nullptr);
    EXPECT_EQ(Tracked::destroyed, 0);
}

TEST(MemoryPoolTest, DestructorCountMatchesDeallocations) {
    Tracked::reset();
    MemoryPool<Tracked, kN> pool;
    std::vector<Tracked*> live;
    for (std::size_t i = 0; i < kN; ++i) live.push_back(std::construct_at(pool.allocate(), i));
    for (std::size_t i = 0; i < kN / 2; ++i) pool.deallocate(live[i]);
    EXPECT_EQ(Tracked::constructed, static_cast<int>(kN));
    EXPECT_EQ(Tracked::destroyed, static_cast<int>(kN / 2));
}

// ---------------------------------------------------------------------------
// Randomised stress test against a reference model
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, RandomisedAllocFreeMatchesModel) {
    constexpr std::size_t kCap = 256;
    MemoryPool<Small, kCap> pool;
    std::mt19937_64 rng(0xC0FFEE);
    std::vector<Small*> live;
    std::unordered_set<Small*> liveSet;
    std::uint64_t nextTag = 1;

    for (int step = 0; step < 200'000; ++step) {
        bool doAlloc = live.empty() || (live.size() < kCap && rng() % 2 == 0);
        if (doAlloc) {
            Small* p = pool.allocate();
            ASSERT_NE(p, nullptr) << "step " << step << " live=" << live.size();
            ASSERT_TRUE(liveSet.insert(p).second) << "pool handed out a live slot twice";
            ASSERT_EQ(addr(p) % 64, 0u);
            std::construct_at(p, Small{nextTag++});
            live.push_back(p);
        } else {
            std::size_t idx = rng() % live.size();
            Small* p = live[idx];
            live[idx] = live.back();
            live.pop_back();
            liveSet.erase(p);
            pool.deallocate(p);
        }
        ASSERT_EQ(pool.isFull(), live.size() == kCap) << "step " << step;
    }

    // Every surviving object still holds a unique, non-zero tag.
    std::unordered_set<std::uint64_t> tags;
    for (Small* p : live) {
        EXPECT_NE(p->value, 0u);
        EXPECT_TRUE(tags.insert(p->value).second);
    }

    // Remaining capacity equals what the model says.
    std::size_t remaining = drain(pool).size();
    EXPECT_EQ(remaining + live.size(), kCap);
}

// ---------------------------------------------------------------------------
// Independence of pools
// ---------------------------------------------------------------------------

TEST(MemoryPoolTest, SeparatePoolsAreIndependent) {
    MemoryPool<Small, kN> a;
    MemoryPool<Small, kN> b;
    auto pa = drain(a);
    EXPECT_TRUE(a.isFull());
    EXPECT_FALSE(b.isFull());

    auto pb = drain(b);
    std::set<Small*> sa(pa.begin(), pa.end());
    for (Small* p : pb) EXPECT_FALSE(sa.contains(p));
}

} // namespace
