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
//   bool try_pop();          // false if empty, otherwise discards the front item
//
// Nothing in this interface exposes a stored value, so these tests cover
// occupancy only (full, empty, number of items). They cannot check FIFO order
// or that values arrive intact.

namespace {

constexpr std::size_t kN = 8;

// Pushes `count` items from a second thread while this one pops, checking that
// exactly `count` pops succeed. Bounded by a deadline so that a queue that
// loses items fails instead of hanging.
template <std::size_t Capacity>
void runProducerConsumer(std::uint64_t count) {
    using Clock = std::chrono::steady_clock;

    auto q = std::make_unique<SPSCQueue<std::uint64_t, Capacity>>();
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

    while (received < count) {
        if (q->try_pop()) {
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
    EXPECT_FALSE(q->try_pop()) << "more items popped than were pushed";
}

// ---------------------------------------------------------------------------
// Empty queue
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, PopFromFreshQueueFails) {
    SPSCQueue<int, kN> q;
    EXPECT_FALSE(q.try_pop());
    EXPECT_FALSE(q.try_pop()); // repeatedly
}

TEST(SPSCQueueTest, FailedPopDoesNotCorruptState) {
    SPSCQueue<int, kN> q;
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(q.try_pop());

    // Still holds exactly kN items afterwards.
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(1)) << "slot " << i;
    EXPECT_FALSE(q.try_push(99));
}

// ---------------------------------------------------------------------------
// Push / pop
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, PushedItemCanBePoppedOnce) {
    SPSCQueue<int, kN> q;
    ASSERT_TRUE(q.try_push(42));
    EXPECT_TRUE(q.try_pop());
    EXPECT_FALSE(q.try_pop());
}

TEST(SPSCQueueTest, PopsSucceedOncePerPush) {
    SPSCQueue<int, kN> q;
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(q.try_push(i));
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(q.try_pop()) << "item " << i;
    EXPECT_FALSE(q.try_pop());
}

TEST(SPSCQueueTest, InterleavedOperations) {
    SPSCQueue<int, kN> q;
    ASSERT_TRUE(q.try_push(1));
    ASSERT_TRUE(q.try_push(2));
    ASSERT_TRUE(q.try_pop());
    ASSERT_TRUE(q.try_push(3));
    ASSERT_TRUE(q.try_pop());
    ASSERT_TRUE(q.try_pop());
    EXPECT_FALSE(q.try_pop());
}

// ---------------------------------------------------------------------------
// Capacity
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, HoldsExactlyCapacityItems) {
    SPSCQueue<int, kN> q;
    for (std::size_t i = 0; i < kN; ++i) {
        ASSERT_TRUE(q.try_push(static_cast<int>(i))) << "slot " << i;
    }
    EXPECT_FALSE(q.try_push(99));
    EXPECT_FALSE(q.try_push(99)); // repeatedly
}

TEST(SPSCQueueTest, RejectedPushDoesNotAddAnItem) {
    SPSCQueue<int, kN> q;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));
    ASSERT_FALSE(q.try_push(99));

    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_pop()) << "item " << i;
    EXPECT_FALSE(q.try_pop());
}

TEST(SPSCQueueTest, PopFromFullQueueFreesExactlyOneSlot) {
    SPSCQueue<int, kN> q;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));

    ASSERT_TRUE(q.try_pop());
    EXPECT_TRUE(q.try_push(100));
    EXPECT_FALSE(q.try_push(101));
}

TEST(SPSCQueueTest, CapacityOfOne) {
    SPSCQueue<int, 1> q;
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(q.try_push(i));
        ASSERT_FALSE(q.try_push(99));
        ASSERT_TRUE(q.try_pop());
        ASSERT_FALSE(q.try_pop());
    }
}

// ---------------------------------------------------------------------------
// Wrap-around
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, RepeatedFillAndDrain) {
    SPSCQueue<int, kN> q;
    for (int round = 0; round < 10; ++round) {
        for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(round)) << "round " << round;
        ASSERT_FALSE(q.try_push(-1)) << "round " << round;

        for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_pop()) << "round " << round;
        ASSERT_FALSE(q.try_pop()) << "round " << round;
    }
}

TEST(SPSCQueueTest, WrapsAroundWhilePartiallyFull) {
    // Never drains during the loop, so the live items straddle the end of the buffer.
    SPSCQueue<int, kN> q;
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(q.try_push(i));
    for (int i = 3; i < 100; ++i) {
        ASSERT_TRUE(q.try_push(i));
        ASSERT_TRUE(q.try_pop());
    }

    // The original three items' worth of occupancy remains.
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(q.try_pop()) << "item " << i;
    EXPECT_FALSE(q.try_pop());
}

// ---------------------------------------------------------------------------
// Element types
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, NonTrivialElementType) {
    SPSCQueue<std::string, 2> q;
    ASSERT_TRUE(q.try_push(std::string(100, 'a'))); // long enough to be heap allocated
    ASSERT_TRUE(q.try_push(std::string(100, 'b')));
    EXPECT_FALSE(q.try_push(std::string(100, 'c')));
    ASSERT_TRUE(q.try_pop());
    ASSERT_TRUE(q.try_pop());
    EXPECT_FALSE(q.try_pop());
}

// ---------------------------------------------------------------------------
// One producer thread, one consumer thread
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, ConcurrentTransferDeliversEveryItem) {
    runProducerConsumer<1024>(1'000'000);
}

TEST(SPSCQueueTest, ConcurrentTransferWithTinyQueue) {
    // Capacity 2 keeps the threads hitting the full and empty boundaries.
    runProducerConsumer<2>(200'000);
}
} // namespace

