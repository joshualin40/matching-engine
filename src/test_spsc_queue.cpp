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

// Pushes `count` items from a second thread while this one pops, checking that
// exactly `count` pops succeed and that values arrive in order.
// Bounded by a deadline so that a queue that loses items fails instead of hanging.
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

TEST(SPSCQueueTest, PopFromFreshQueueFails) {
    SPSCQueue<int, kN> q;
    int value = -1;
    EXPECT_FALSE(q.try_pop(value));
    EXPECT_FALSE(q.try_pop(value)); // repeatedly
}

TEST(SPSCQueueTest, FailedPopDoesNotCorruptState) {
    SPSCQueue<int, kN> q;
    int value = -1;
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(q.try_pop(value));

    // Still holds exactly kN items afterwards.
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(1)) << "slot " << i;
    EXPECT_FALSE(q.try_push(99));
}

// ---------------------------------------------------------------------------
// Push / pop
// ---------------------------------------------------------------------------

TEST(SPSCQueueTest, PushedItemCanBePoppedOnce) {
    SPSCQueue<int, kN> q;
    int value = -1;
    ASSERT_TRUE(q.try_push(42));
    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 42);
    EXPECT_FALSE(q.try_pop(value));
}

TEST(SPSCQueueTest, PopsSucceedOncePerPush) {
    SPSCQueue<int, kN> q;
    int value = -1;
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(q.try_push(i));
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(q.try_pop(value)) << "item " << i;
        EXPECT_EQ(value, i);
    }
    EXPECT_FALSE(q.try_pop(value));
}

TEST(SPSCQueueTest, InterleavedOperations) {
    SPSCQueue<int, kN> q;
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
    int value = -1;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));
    ASSERT_FALSE(q.try_push(99));

    for (std::size_t i = 0; i < kN; ++i) {
        ASSERT_TRUE(q.try_pop(value)) << "item " << i;
        EXPECT_EQ(value, static_cast<int>(i));
    }
    EXPECT_FALSE(q.try_pop(value));
}

TEST(SPSCQueueTest, PopFromFullQueueFreesExactlyOneSlot) {
    SPSCQueue<int, kN> q;
    int value = -1;
    for (std::size_t i = 0; i < kN; ++i) ASSERT_TRUE(q.try_push(static_cast<int>(i)));

    ASSERT_TRUE(q.try_pop(value));
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(q.try_push(100));
    EXPECT_FALSE(q.try_push(101));
}

TEST(SPSCQueueTest, CapacityOfOne) {
    SPSCQueue<int, 1> q;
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

TEST(SPSCQueueTest, RepeatedFillAndDrain) {
    SPSCQueue<int, kN> q;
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

TEST(SPSCQueueTest, WrapsAroundWhilePartiallyFull) {
    // Never drains during the loop, so the live items straddle the end of the buffer.
    SPSCQueue<int, kN> q;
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

TEST(SPSCQueueTest, NonTrivialElementType) {
    SPSCQueue<std::string, 2> q;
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

TEST(SPSCQueueTest, ConcurrentTransferDeliversEveryItem) {
    runProducerConsumer<1024>(1'000'000);
}

TEST(SPSCQueueTest, ConcurrentTransferWithTinyQueue) {
    // Capacity 2 keeps the threads hitting the full and empty boundaries.
    runProducerConsumer<2>(200'000);
}

TEST(SPSCQueueTest, KeepsTheOrderBetweenTwoThreads) {
    SPSCQueue<int, 8> queue;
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

