#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "spsc_queue.h"

// Interface under test:
//   bool try_push(T value);  // false if full
//   bool try_pop(T& value);  // false if empty, otherwise pops the front item into value

namespace {

constexpr std::size_t kN = 8;

// Every test below runs once per implementation. To add a queue, write a tag
// struct for it and list it in Implementations.
struct SPSC {
    static constexpr const char* name = "SPSC";
    template <typename T, std::size_t N> using Queue = SPSCQueue<T, N>;
};

struct Mutex {
    static constexpr const char* name = "Mutex";
    template <typename T, std::size_t N> using Queue = MutexQueue<T, N>;
};

struct OptimizedSPSC {
    static constexpr const char* name = "OptimizedSPSC";
    template <typename T, std::size_t N> using Queue = OptimizedSPSCQueue<T, N>;
};

template <typename Impl, typename T, std::size_t N>
using QueueOf = typename Impl::template Queue<T, N>;

template <typename Impl>
class QueueTest : public ::testing::Test {};

// Names the suites QueueTest/SPSC, QueueTest/Mutex instead of QueueTest/0, /1.
struct ImplName {
    template <typename Impl>
    static std::string GetName(int) { return Impl::name; }
};

using Implementations = ::testing::Types<SPSC, Mutex, OptimizedSPSC>;
TYPED_TEST_SUITE(QueueTest, Implementations, ImplName);

// Pushes `count` items from a second thread while this one pops, checking that
// exactly `count` pops succeed and that values arrive in order.
// Bounded by a deadline so that a queue that loses items fails instead of hanging.
template <typename Impl, std::size_t Capacity>
void runProducerConsumer(std::uint64_t count) {
    using Clock = std::chrono::steady_clock;

    auto q = std::make_unique<QueueOf<Impl, std::uint64_t, Capacity>>();
    std::atomic<bool> stop{false};

    std::thread producer([&] {
        for (std::uint64_t i = 0; i < count; ++i) {
            while (!q->try_push(i)) {
                if (stop.load(std::memory_order_relaxed)) return;
                std::this_thread::yield();
            }
        }
    });

    const auto deadline = Clock::now() + std::chrono::seconds(10);
    std::uint64_t received = 0;
    std::uint64_t out_of_order = 0;
    std::uint64_t value = 0;

    while (received < count) {
        value = count; // never pushed, so an unwritten value is detected
        if (q->try_pop(value)) {
            if (value != received) ++out_of_order;
            ++received;
        } else if (Clock::now() > deadline) {
            break;
        } else {
            std::this_thread::yield();
        }
    }

    // Always release and join the producer before asserting.
    stop.store(true, std::memory_order_relaxed);
    producer.join();

    ASSERT_EQ(received, count) << "timed out waiting for items";
    EXPECT_EQ(out_of_order, 0u) << "items arrived corrupted or out of order";
    EXPECT_FALSE(q->try_pop(value)) << "more items popped than were pushed";
}

// ---------------------------------------------------------------------------
// Empty queue
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, PopFromFreshQueueFails) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    EXPECT_FALSE(q.try_pop(value));
    EXPECT_FALSE(q.try_pop(value)); // repeatedly
}

TYPED_TEST(QueueTest, FailedPopDoesNotCorruptState) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(q.try_pop(value));

    // Still holds exactly kN items afterwards.
    for (std::size_t i = 0; i < kN - 1; ++i) ASSERT_TRUE(q.try_push(1)) << "slot " << i;
    EXPECT_FALSE(q.try_push(99));
}

// ---------------------------------------------------------------------------
// Push / pop
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, PushedItemCanBePoppedOnce) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    ASSERT_TRUE(q.try_push(42));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 42);
    EXPECT_FALSE(q.try_pop(value));
}

TYPED_TEST(QueueTest, PopsSucceedOncePerPush) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(q.try_push(i));
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(q.try_pop(value)) << "item " << i;
        EXPECT_EQ(value, i);
    }
    EXPECT_FALSE(q.try_pop(value));
}

TYPED_TEST(QueueTest, InterleavedOperations) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    ASSERT_TRUE(q.try_push(1));
    ASSERT_TRUE(q.try_push(2));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 1);
    ASSERT_TRUE(q.try_push(3));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 2);
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 3);
    EXPECT_FALSE(q.try_pop(value));
}

// ---------------------------------------------------------------------------
// Capacity
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, HoldsExactlyCapacityItems) {
    QueueOf<TypeParam, int, kN> q;
    for (std::size_t i = 0; i < kN; ++i) {
        ASSERT_TRUE(q.try_push(static_cast<int>(i))) << "slot " << i;
    }
    EXPECT_FALSE(q.try_push(99));
    EXPECT_FALSE(q.try_push(99)); // repeatedly
}

TYPED_TEST(QueueTest, RejectedPushDoesNotAddAnItem) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));
    ASSERT_FALSE(q.try_push(99));

    for (std::size_t i = 0; i < kN; ++i) {
        ASSERT_TRUE(q.try_pop(value)) << "item " << i;
        EXPECT_EQ(value, static_cast<int>(i));
    }
    EXPECT_FALSE(q.try_pop(value));
}

TYPED_TEST(QueueTest, PopFromFullQueueFreesExactlyOneSlot) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));

    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(q.try_push(100));
    EXPECT_FALSE(q.try_push(101));
}

TYPED_TEST(QueueTest, CapacityOfOne) {
    QueueOf<TypeParam, int, 1> q;
    int value = -1;
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(q.try_push(i));
        ASSERT_FALSE(q.try_push(99));
        ASSERT_TRUE(q.try_pop(value));
        EXPECT_EQ(value, i);
        ASSERT_FALSE(q.try_pop(value));
    }
}

// ---------------------------------------------------------------------------
// Wrap-around
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, RepeatedFillAndDrain) {
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (int round = 0; round < 10; ++round) {
        const int base = round * static_cast<int>(kN);
        for (std::size_t i = 0; i < kN; ++i) {
            ASSERT_TRUE(q.try_push(base + static_cast<int>(i))) << "round " << round;
        }
        ASSERT_FALSE(q.try_push(-1)) << "round " << round;

        for (std::size_t i = 0; i < kN; ++i) {
            ASSERT_TRUE(q.try_pop(value)) << "round " << round;
            EXPECT_EQ(value, base + static_cast<int>(i)) << "round " << round;
        }
        ASSERT_FALSE(q.try_pop(value)) << "round " << round;
    }
}

TYPED_TEST(QueueTest, WrapsAroundWhilePartiallyFull) {
    // Never drains during the loop, so the live items straddle the end of the buffer.
    QueueOf<TypeParam, int, kN> q;
    int value = -1;
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(q.try_push(i));
    for (int i = 3; i < 100; ++i) {
        ASSERT_TRUE(q.try_push(i));
        ASSERT_TRUE(q.try_pop(value));
        EXPECT_EQ(value, i - 3);
    }

    // The last three items pushed remain.
    for (int i = 97; i < 100; ++i) {
        ASSERT_TRUE(q.try_pop(value)) << "item " << i;
        EXPECT_EQ(value, i);
    }
    EXPECT_FALSE(q.try_pop(value));
}

// ---------------------------------------------------------------------------
// Element types
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, NonTrivialElementType) {
    QueueOf<TypeParam, std::string, 2> q;
    std::string value;
    ASSERT_TRUE(q.try_push(std::string(100, 'a'))); // long enough to be heap allocated
    ASSERT_TRUE(q.try_push(std::string(100, 'b')));
    EXPECT_FALSE(q.try_push(std::string(100, 'c')));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, std::string(100, 'a'));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, std::string(100, 'b'));
    EXPECT_FALSE(q.try_pop(value));
}

// ---------------------------------------------------------------------------
// One producer thread, one consumer thread
// ---------------------------------------------------------------------------

TYPED_TEST(QueueTest, ConcurrentTransferDeliversEveryItem) {
    runProducerConsumer<TypeParam, 1024>(1'000'000);
}

TYPED_TEST(QueueTest, ConcurrentTransferWithTinyQueue) {
    // Capacity 2 keeps the threads hitting the full and empty boundaries.
    runProducerConsumer<TypeParam, 2>(200'000);
}

TYPED_TEST(QueueTest, KeepsTheOrderBetweenTwoThreads) {
    QueueOf<TypeParam, int, 8> queue;
    std::jthread producer([&] {
        for (int i = 0; i < 100'000; ++i)
            while (!queue.try_push(i)) 
                std::this_thread::yield();
    });
    for (int i = 0; i < 100'000; ++i) {
    int value = -1;
    while (!queue.try_pop(value)) std::this_thread::yield();
    EXPECT_EQ(value, i);
    }
}
} // namespace

