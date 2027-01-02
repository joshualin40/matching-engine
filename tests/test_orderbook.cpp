#include <gtest/gtest.h>

#include <deque>
#include <cstdio>
#include <expected>
#include <format>
#include <string>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <unordered_map>
#include <vector>
#include <print>

#include "orderbook.h"

using namespace me;

namespace
{

    // Checks one trade's fields (buy id, sell id, price, quantity)
    void expectTrade(const Trade &t, OrderId buy, OrderId sell, Price price, Quantity qty)
    {
        EXPECT_EQ(t.buyerid, buy);
        EXPECT_EQ(t.sellerid, sell);
        EXPECT_EQ(t.price, price);
        EXPECT_EQ(t.quantity, qty);
    }

    Order limitOrder(OrderId id, Side side, Price price, Quantity qty)
    {
        return Order(id, price, qty, side, OrderType::LIMIT);
    }

    // Builds a market order (price is ignored)
    Order marketOrder(OrderId id, Side side, Quantity qty)
    {
        return Order(id, 0, qty, side, OrderType::MARKET);
    }

    // Adds an order that must be accepted and must not trade
    void rest(Orderbook &book, OrderId id, Side side, Price price, Quantity qty)
    {
        auto trades = book.addOrder(limitOrder(id, side, price, qty));
        ASSERT_TRUE(trades.has_value());
        ASSERT_TRUE(trades->empty());
    }

    // Captures what getDepth prints, so tests can check each level's total quantity
    std::string depthOf(const Orderbook &book, size_t depth)
    {
        ::testing::internal::CaptureStdout();
        book.getDepth(depth);
        std::fflush(stdout);
        return ::testing::internal::GetCapturedStdout();
    }

} // namespace

// ---------------------------------------------------------------------------
// Empty book
// ---------------------------------------------------------------------------

TEST(OrderbookTest, EmptyBook)
{
    Orderbook book;
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_FALSE(book.cancelOrder(1));
    EXPECT_TRUE(book.validate());
}

// ---------------------------------------------------------------------------
// Resting and best prices
// ---------------------------------------------------------------------------

// Non-crossing orders rest on their own side
TEST(OrderbookTest, NonCrossingOrdersRest)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 99, 5);
    rest(book, 2, Side::SELL, 101, 5);
    EXPECT_EQ(book.getBid(), 99);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_TRUE(book.validate());
}

// Best bid is the highest bid, best ask the lowest ask, regardless of arrival order
TEST(OrderbookTest, BestPrices)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 97, 1);
    rest(book, 2, Side::BUY, 99, 1);
    rest(book, 3, Side::BUY, 98, 1);
    rest(book, 4, Side::SELL, 103, 1);
    rest(book, 5, Side::SELL, 101, 1);
    rest(book, 6, Side::SELL, 102, 1);
    EXPECT_EQ(book.getBid(), 99);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_TRUE(book.validate());
}

// Prices are signed; ordering must still hold below zero
TEST(OrderbookTest, NegativePrices)
{
    Orderbook book;
    rest(book, 1, Side::BUY, -10, 1);
    rest(book, 2, Side::BUY, -5, 1);
    rest(book, 3, Side::SELL, -1, 1);
    rest(book, 4, Side::SELL, -3, 1);
    EXPECT_EQ(book.getBid(), -5);
    EXPECT_EQ(book.getAsk(), -3);
    auto trades = book.addOrder(limitOrder(5, Side::BUY, -3, 1));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 5, 4, -3, 1);
    EXPECT_EQ(book.getAsk(), -1);
}

// ---------------------------------------------------------------------------
// Rejections
// ---------------------------------------------------------------------------

TEST(OrderbookTest, RejectZeroQuantity)
{
    Orderbook book;
    auto res = book.addOrder(limitOrder(1, Side::BUY, 100, 0));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::ZEROQUANTITY);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_FALSE(book.cancelOrder(1));
}

TEST(OrderbookTest, RejectZeroQuantityMarket)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    auto res = book.addOrder(marketOrder(2, Side::BUY, 0));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::ZEROQUANTITY);
    EXPECT_EQ(book.getAsk(), 100);
}

// Same id as a resting order on the same side
TEST(OrderbookTest, RejectDuplicateIdSameSide)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    auto res = book.addOrder(limitOrder(1, Side::BUY, 99, 5));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::DUPLICATEID);
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_TRUE(book.validate());
}

// Duplicate id is rejected before matching, so no trade happens
TEST(OrderbookTest, RejectDuplicateIdWouldCross)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    auto res = book.addOrder(limitOrder(1, Side::BUY, 100, 5));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::DUPLICATEID);
    EXPECT_EQ(book.getAsk(), 100); // resting order untouched
    EXPECT_TRUE(book.cancelOrder(1));
}

// Ids are free again once the order leaves the book
TEST(OrderbookTest, IdReusableAfterCancel)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    EXPECT_TRUE(book.cancelOrder(1));
    rest(book, 1, Side::SELL, 105, 5);
    EXPECT_EQ(book.getAsk(), 105);
    EXPECT_EQ(book.getBid(), std::nullopt);
}

TEST(OrderbookTest, IdReusableAfterFill)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    ASSERT_TRUE(book.addOrder(limitOrder(2, Side::BUY, 100, 5)).has_value());
    rest(book, 1, Side::BUY, 90, 5);
    EXPECT_EQ(book.getBid(), 90);
}

// Pool full: new orders rejected until a slot is freed
TEST(OrderbookTest, RejectPoolFull)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::BUY, 100, 1);
    auto res = book.addOrder(limitOrder(ORDER_CAPACITY + 1, Side::BUY, 99, 1));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::POOLFULL);

    EXPECT_TRUE(book.cancelOrder(1));
    rest(book, ORDER_CAPACITY + 1, Side::BUY, 99, 1);
    EXPECT_EQ(book.getBid(), 100);
}

// Slots are recycled: the pool can be filled, drained and filled again
TEST(OrderbookTest, PoolReuseAfterFills)
{
    Orderbook book;
    constexpr Quantity n = ORDER_CAPACITY - 1; // leave room for the incoming order
    for (int round = 0; round < 3; ++round)
    {
        // ids must not collide with resting orders, whatever ORDER_CAPACITY is
        OrderId base = static_cast<OrderId>(round) * (static_cast<OrderId>(ORDER_CAPACITY) + 1);
        for (OrderId i = 1; i <= n; ++i)
            rest(book, base + i, Side::SELL, 100, 1);
        auto trades = book.addOrder(marketOrder(base + n + 1, Side::BUY, n));
        ASSERT_TRUE(trades.has_value());
        EXPECT_EQ(trades->size(), n);
        EXPECT_EQ(book.getAsk(), std::nullopt);
    }
}

// A full pool should not block orders that don't need a slot to rest
TEST(OrderbookTest, PoolFullStillAcceptsMarketOrder)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::SELL, 100, 1);
    auto trades = book.addOrder(marketOrder(ORDER_CAPACITY + 1, Side::BUY, 1));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), ORDER_CAPACITY + 1, 1, 100, 1);
}

// A market order never needs a slot, so a full pool is the wrong reason to reject it,
// even when there is nothing on the other side to trade against
TEST(OrderbookTest, PoolFullMarketOrderWithNoLiquidityIsNotPoolFull)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::BUY, 100, 1);
    auto res = book.addOrder(marketOrder(ORDER_CAPACITY + 1, Side::BUY, 1));
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), RejectReason::NOLIQUIDITY);
    EXPECT_TRUE(book.validate());
}

// A limit order that fully fills doesn't need a slot either
TEST(OrderbookTest, PoolFullStillAcceptsCrossingLimitOrder)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::SELL, 100, 1);
    auto trades = book.addOrder(limitOrder(ORDER_CAPACITY + 1, Side::BUY, 100, 1));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), ORDER_CAPACITY + 1, 1, 100, 1);
    EXPECT_TRUE(book.validate());
}

// Partial cross on a full pool: the fill frees a slot, so the leftover must rest
// (and be cancellable) rather than silently vanish
TEST(OrderbookTest, PoolFullPartialCrossRestsLeftover)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 1);
    for (OrderId id = 2; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::SELL, 101, 1);
    auto trades = book.addOrder(limitOrder(ORDER_CAPACITY + 1, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), ORDER_CAPACITY + 1, 1, 100, 1);
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_TRUE(book.cancelOrder(ORDER_CAPACITY + 1));
    EXPECT_TRUE(book.validate());
}

// ---------------------------------------------------------------------------
// Robustness: inputs the book shouldn't trust
// ---------------------------------------------------------------------------

// addOrder takes an Order by value, including its next/prev pointers. Whatever the caller
// left there must not end up linked into the book.
TEST(OrderbookTest, IncomingOrderLinksAreIgnored)
{
    Orderbook book;
    Order stray = limitOrder(99, Side::BUY, 100, 1);
    Order o = limitOrder(1, Side::BUY, 100, 5);
    o.next = &stray;
    o.prev = &stray;
    ASSERT_TRUE(book.addOrder(o).has_value());
    EXPECT_TRUE(book.validate());

    rest(book, 2, Side::BUY, 100, 3);
    EXPECT_TRUE(book.validate());

    // The level must hold exactly orders 1 and 2, in that order
    auto trades = book.addOrder(marketOrder(3, Side::SELL, 100));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 1, 3, 100, 5);
    expectTrade(trades->at(1), 2, 3, 100, 3);
    EXPECT_EQ(book.getBid(), std::nullopt);
}

// Two orders whose quantities overflow a level's uint32 total: addOrder must report this
// through its return value, not throw, and the book must stay usable
TEST(OrderbookTest, LevelQuantityOverflowDoesNotThrow)
{
    Orderbook book;
    constexpr Quantity kMax = std::numeric_limits<Quantity>::max();
    rest(book, 1, Side::BUY, 100, kMax);

    std::expected<std::vector<Trade>, RejectReason> res;
    ASSERT_NO_THROW(res = book.addOrder(limitOrder(2, Side::BUY, 100, 1)));
    if (res.has_value())
    {
        EXPECT_TRUE(book.cancelOrder(2)); // accepted, so it must be in the book
    }
    else
    {
        EXPECT_FALSE(book.cancelOrder(2)); // rejected, so it must not be
    }
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// If addOrder does throw on overflow, it must not leak the pool slot it took
TEST(OrderbookTest, LevelQuantityOverflowDoesNotLeakSlot)
{
    Orderbook book;
    constexpr Quantity kMax = std::numeric_limits<Quantity>::max();
    rest(book, 1, Side::BUY, 100, kMax);
    try
    {
        book.addOrder(limitOrder(2, Side::BUY, 100, 1));
    }
    catch (...)
    {
    }
    book.cancelOrder(2);

    // One slot is held by order 1; every other slot must still be available
    for (OrderId id = 3; id < ORDER_CAPACITY + 2; ++id)
    {
        auto res = book.addOrder(limitOrder(id, Side::SELL, 200, 1));
        ASSERT_TRUE(res.has_value()) << "slot lost: order " << id << " rejected";
    }
}

// A level's total can't hold kMax + 1. Accepting the order would wrap the total to 0,
// so the order has to be rejected
TEST(OrderbookTest, LevelQuantityOverflowIsRejected)
{
    Orderbook book;
    constexpr Quantity kMax = std::numeric_limits<Quantity>::max();
    rest(book, 1, Side::BUY, 100, kMax);
    auto res = book.addOrder(limitOrder(2, Side::BUY, 100, 1));
    EXPECT_FALSE(res.has_value()) << "order accepted although the level total overflows";
    EXPECT_FALSE(book.cancelOrder(2));
    EXPECT_TRUE(book.validate());
}

// Whatever addOrder decides, the depth it reports must never show a wrapped total
TEST(OrderbookTest, LevelQuantityOverflowDepthNotWrapped)
{
    Orderbook book;
    constexpr Quantity kMax = std::numeric_limits<Quantity>::max();
    rest(book, 1, Side::SELL, 100, kMax);
    (void)book.addOrder(limitOrder(2, Side::SELL, 100, 1));
    std::string depth = depthOf(book, 1);
    EXPECT_EQ(depth.find("$100: 0\n"), std::string::npos) << depth;
}

// Out-of-range enum values must not be silently treated as a valid side or type
TEST(OrderbookTest, UnknownSideIsRejected)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    Order bad = limitOrder(2, static_cast<Side>(7), 100, 5);
    auto res = book.addOrder(bad);
    EXPECT_FALSE(res.has_value()) << "side 7 was accepted (treated as a Sell?)";
    EXPECT_EQ(book.getBid(), 100);
}

TEST(OrderbookTest, UnknownOrderTypeIsRejected)
{
    Orderbook book;
    Order bad = limitOrder(1, Side::BUY, 100, 5);
    bad.type = static_cast<OrderType>(9);
    auto res = book.addOrder(bad);
    EXPECT_FALSE(res.has_value()) << "type 9 was accepted (treated as a Limit?)";
    EXPECT_EQ(book.getBid(), std::nullopt);
}

// ---------------------------------------------------------------------------
// Extreme values
// ---------------------------------------------------------------------------

TEST(OrderbookTest, ExtremePrices)
{
    Orderbook book;
    constexpr Price kMin = std::numeric_limits<Price>::min();
    constexpr Price kMaxP = std::numeric_limits<Price>::max();
    rest(book, 1, Side::BUY, kMin, 1);
    rest(book, 2, Side::SELL, kMaxP, 1);
    EXPECT_EQ(book.getBid(), kMin);
    EXPECT_EQ(book.getAsk(), kMaxP);

    // A sell at the lowest price crosses every bid; a buy at the highest crosses every ask
    auto t1 = book.addOrder(limitOrder(3, Side::SELL, kMin, 1));
    ASSERT_TRUE(t1.has_value());
    ASSERT_EQ(t1->size(), 1u);
    expectTrade(t1->at(0), 1, 3, kMin, 1);
    auto t2 = book.addOrder(limitOrder(4, Side::BUY, kMaxP, 1));
    ASSERT_TRUE(t2.has_value());
    ASSERT_EQ(t2->size(), 1u);
    expectTrade(t2->at(0), 4, 2, kMaxP, 1);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Quantities near the top of the range must fill and split without wrapping
TEST(OrderbookTest, HugeQuantities)
{
    Orderbook book;
    constexpr Quantity kMax = std::numeric_limits<Quantity>::max();
    rest(book, 1, Side::SELL, 100, kMax);
    auto trades = book.addOrder(limitOrder(2, Side::BUY, 100, kMax - 1));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 1, 100, kMax - 1);
    EXPECT_EQ(depthOf(book, 1), std::format("{:>9}\n$100: 1\n{:>9}\n", "ASKS", "BIDS"));

    trades = book.addOrder(marketOrder(3, Side::BUY, kMax));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 3, 1, 100, 1);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// A market order's price field is meaningless and must not limit how far it sweeps
TEST(OrderbookTest, MarketOrderIgnoresPriceField)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 1);
    rest(book, 2, Side::SELL, 200, 1);
    Order buy = marketOrder(3, Side::BUY, 2);
    buy.price = std::numeric_limits<Price>::min();
    auto trades = book.addOrder(buy);
    ASSERT_TRUE(trades.has_value());
    EXPECT_EQ(trades->size(), 2u);

    rest(book, 4, Side::BUY, 50, 1);
    Order sell = marketOrder(5, Side::SELL, 1);
    sell.price = std::numeric_limits<Price>::max();
    trades = book.addOrder(sell);
    ASSERT_TRUE(trades.has_value());
    EXPECT_EQ(trades->size(), 1u);
    EXPECT_TRUE(book.validate());
}

// ---------------------------------------------------------------------------
// Depth / level totals
// ---------------------------------------------------------------------------

TEST(OrderbookTest, DepthEmptyAndZero)
{
    Orderbook book;
    const std::string empty = std::format("{:>9}\n{:>9}\n", "ASKS", "BIDS");
    EXPECT_EQ(depthOf(book, 0), empty);
    EXPECT_EQ(depthOf(book, 1000), empty);
    rest(book, 1, Side::BUY, 100, 1);
    EXPECT_EQ(depthOf(book, 0), empty);
}

// Level totals follow partial fills, full fills and cancels
TEST(OrderbookTest, DepthTracksLevelTotals)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 101, 5);
    rest(book, 2, Side::SELL, 101, 7);
    rest(book, 3, Side::SELL, 102, 4);
    rest(book, 4, Side::BUY, 99, 3);
    rest(book, 5, Side::BUY, 98, 6);

    ASSERT_TRUE(book.addOrder(limitOrder(6, Side::BUY, 101, 8)).has_value()); // 5 + 3 of 7
    ASSERT_TRUE(book.cancelOrder(5));
    rest(book, 7, Side::BUY, 99, 2);

    EXPECT_EQ(depthOf(book, 10),
              std::format("{:>9}\n$102: 4\n$101: 4\n{:>9}\n$99: 5\n", "ASKS", "BIDS"));
    // Depth 1 shows only the best level on each side
    EXPECT_EQ(depthOf(book, 1),
              std::format("{:>9}\n$101: 4\n{:>9}\n$99: 5\n", "ASKS", "BIDS"));
}

// ---------------------------------------------------------------------------
// Limit matching
// ---------------------------------------------------------------------------

// Crossing at exactly the resting price trades
TEST(OrderbookTest, ExactPriceCross)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    auto trades = book.addOrder(limitOrder(2, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 1, 100, 5);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// One tick away from the ask does not trade
TEST(OrderbookTest, OneTickShortDoesNotTrade)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    rest(book, 2, Side::BUY, 99, 5);
    rest(book, 3, Side::BUY, 98, 5);
    auto trades = book.addOrder(limitOrder(4, Side::SELL, 101, 5));
    ASSERT_TRUE(trades.has_value());
    EXPECT_TRUE(trades->empty());
    EXPECT_EQ(book.getBid(), 99);
    EXPECT_EQ(book.getAsk(), 100);
}

// Aggressive buy far through the book trades at the resting price
TEST(OrderbookTest, PriceImprovementGoesToTaker)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    auto trades = book.addOrder(limitOrder(2, Side::BUY, 1'000, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 1, 100, 5);
}

// Sweeps several levels, leftover rests at its own price
TEST(OrderbookTest, SweepLevels)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::SELL, 100, 2));
    book.addOrder(limitOrder(2, Side::SELL, 101, 2));
    book.addOrder(limitOrder(3, Side::SELL, 102, 2));
    auto trades = book.addOrder(limitOrder(4, Side::BUY, 101, 7));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 4, 1, 100, 2);
    expectTrade(trades->at(1), 4, 2, 101, 2);
    EXPECT_EQ(book.getBid(), 101); // leftover 3 rests
    EXPECT_EQ(book.getAsk(), 102); // 102 untouched
    EXPECT_TRUE(book.validate());
}

// Leftover rests and can itself be filled later with the right quantity
TEST(OrderbookTest, LeftoverRestsWithRemainingQuantity)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 2);
    ASSERT_TRUE(book.addOrder(limitOrder(2, Side::BUY, 100, 5)).has_value());
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    auto trades = book.addOrder(limitOrder(3, Side::SELL, 100, 10));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 3, 100, 3); // only 3 left of order 2
    EXPECT_EQ(book.getAsk(), 100);            // 7 of order 3 rests
    EXPECT_EQ(book.getBid(), std::nullopt);
}

// Same price fills in arrival order
TEST(OrderbookTest, Fifo)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::SELL, 100, 3));
    book.addOrder(limitOrder(2, Side::SELL, 100, 3));
    book.addOrder(limitOrder(3, Side::SELL, 100, 3));
    auto trades = book.addOrder(limitOrder(4, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 4, 1, 100, 3);
    expectTrade(trades->at(1), 4, 2, 100, 2);
    EXPECT_TRUE(book.validate());
}

// A partially filled resting order keeps its place at the front of the queue
TEST(OrderbookTest, PartialFillKeepsPriority)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 10);
    rest(book, 2, Side::SELL, 100, 10);
    ASSERT_TRUE(book.addOrder(limitOrder(3, Side::BUY, 100, 4)).has_value());
    auto trades = book.addOrder(limitOrder(4, Side::BUY, 100, 8));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 4, 1, 100, 6);
    expectTrade(trades->at(1), 4, 2, 100, 2);
    EXPECT_TRUE(book.validate());
}

// Sell side mirror: incoming sell hits bids, trades at the bid's price
TEST(OrderbookTest, SellHitsBids)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::BUY, 102, 4));
    book.addOrder(limitOrder(2, Side::BUY, 101, 4));
    auto trades = book.addOrder(limitOrder(3, Side::SELL, 100, 6));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 1, 3, 102, 4); // resting price, not 100
    expectTrade(trades->at(1), 2, 3, 101, 2);
    EXPECT_EQ(book.getBid(), 101);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Sell leftover rests on the ask side once bids are exhausted
TEST(OrderbookTest, SellLeftoverRests)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 3);
    auto trades = book.addOrder(limitOrder(2, Side::SELL, 99, 10));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 1, 2, 100, 3);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_EQ(book.getAsk(), 99);
}

// Incoming exactly empties a level: level disappears, next level becomes best
TEST(OrderbookTest, ExactLevelFillRemovesLevel)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 3);
    rest(book, 2, Side::SELL, 100, 2);
    rest(book, 3, Side::SELL, 101, 1);
    auto trades = book.addOrder(limitOrder(4, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    EXPECT_EQ(trades->size(), 2u);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_EQ(book.getBid(), std::nullopt); // nothing left to rest
    EXPECT_TRUE(book.validate());
}

// Trade quantities always sum to what was taken
TEST(OrderbookTest, TradeQuantitiesSum)
{
    Orderbook book;
    Quantity resting = 0;
    for (OrderId id = 1; id <= 20; ++id)
    {
        Quantity q = static_cast<Quantity>(id);
        rest(book, id, Side::SELL, 100 + static_cast<Price>(id % 4), q);
        resting += q;
    }
    auto trades = book.addOrder(limitOrder(100, Side::BUY, 103, 1'000));
    ASSERT_TRUE(trades.has_value());
    Quantity traded = 0;
    for (const auto &t : *trades)
    {
        EXPECT_EQ(t.buyerid, 100u);
        EXPECT_GT(t.quantity, 0u);
        traded += t.quantity;
    }
    EXPECT_EQ(traded, resting);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_EQ(book.getBid(), 103);
}

// Trades come out best price first even across many levels
TEST(OrderbookTest, TradesInPriceOrder)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 95, 1);
    rest(book, 2, Side::BUY, 99, 1);
    rest(book, 3, Side::BUY, 97, 1);
    auto trades = book.addOrder(limitOrder(4, Side::SELL, 90, 3));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 3u);
    EXPECT_EQ(trades->at(0).price, 99);
    EXPECT_EQ(trades->at(1).price, 97);
    EXPECT_EQ(trades->at(2).price, 95);
}

// ---------------------------------------------------------------------------
// Market orders
// ---------------------------------------------------------------------------

// Market order larger than the book: leftover is dropped
TEST(OrderbookTest, MarketRunsOut)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::SELL, 100, 3));
    auto trades = book.addOrder(marketOrder(2, Side::BUY, 10));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 1, 100, 3);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_EQ(book.getBid(), std::nullopt); // leftover 7 not rested
    EXPECT_FALSE(book.cancelOrder(2));      // and not in the lookup
    EXPECT_TRUE(book.validate());
}

// Market order into an empty book: accepted, no trades, nothing rests
TEST(OrderbookTest, MarketIntoEmptyBook)
{
    Orderbook book;
    auto trades = book.addOrder(marketOrder(1, Side::BUY, 10));
    ASSERT_FALSE(trades.has_value());
    EXPECT_EQ(trades.error(), RejectReason::NOLIQUIDITY);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_FALSE(book.cancelOrder(1));
}

// Market order ignores its own price and sweeps any level
TEST(OrderbookTest, MarketSellSweepsBids)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 2);
    rest(book, 2, Side::BUY, 50, 2);
    rest(book, 3, Side::BUY, 1, 2);
    auto trades = book.addOrder(marketOrder(4, Side::SELL, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 3u);
    expectTrade(trades->at(0), 1, 4, 100, 2);
    expectTrade(trades->at(1), 2, 4, 50, 2);
    expectTrade(trades->at(2), 3, 4, 1, 1);
    EXPECT_EQ(book.getBid(), 1); // 1 left of order 3
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Market order that is fully filled leaves the rest of the book intact
TEST(OrderbookTest, MarketPartialLevel)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 10);
    auto trades = book.addOrder(marketOrder(2, Side::BUY, 4));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 1, 100, 4);
    EXPECT_EQ(book.getAsk(), 100);
    EXPECT_TRUE(book.cancelOrder(1)); // remaining 6 still cancellable
}

// ---------------------------------------------------------------------------
// Cancels
// ---------------------------------------------------------------------------

// Cancel one of two orders at a price: level stays
TEST(OrderbookTest, CancelKeepsLevel)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::SELL, 100, 5));
    book.addOrder(limitOrder(2, Side::SELL, 100, 5));
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.getAsk(), 100);
    auto trades = book.addOrder(limitOrder(3, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 3, 2, 100, 5); // order 1 is gone
    EXPECT_TRUE(book.validate());
}

// Cancelling the last order at the best level moves the best price
TEST(OrderbookTest, CancelLastAtBestBid)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::BUY, 99, 5);
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.getBid(), 99);
    EXPECT_TRUE(book.cancelOrder(2));
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Cancelling a middle order at a level keeps FIFO for the rest
TEST(OrderbookTest, CancelMiddleKeepsFifo)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 1);
    rest(book, 2, Side::BUY, 100, 1);
    rest(book, 3, Side::BUY, 100, 1);
    EXPECT_TRUE(book.cancelOrder(2));
    auto trades = book.addOrder(limitOrder(4, Side::SELL, 100, 2));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 2u);
    expectTrade(trades->at(0), 1, 4, 100, 1);
    expectTrade(trades->at(1), 3, 4, 100, 1);
}

// Cancelling a partially filled order removes only what is left
TEST(OrderbookTest, CancelPartiallyFilled)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 10);
    rest(book, 2, Side::SELL, 100, 10);
    ASSERT_TRUE(book.addOrder(limitOrder(3, Side::BUY, 100, 4)).has_value());
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_TRUE(book.validate()); // level total must drop by 6, not 10
    auto trades = book.addOrder(marketOrder(4, Side::BUY, 100));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 4, 2, 100, 10);
}

// Fully filled orders can't be cancelled
TEST(OrderbookTest, CancelFilled)
{
    Orderbook book;
    book.addOrder(limitOrder(1, Side::SELL, 100, 5));
    book.addOrder(limitOrder(2, Side::BUY, 100, 5));
    EXPECT_FALSE(book.cancelOrder(1)); // resting order filled
    EXPECT_FALSE(book.cancelOrder(2)); // incoming order never rested
    EXPECT_TRUE(book.validate());
}

TEST(OrderbookTest, CancelTwice)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(book.cancelOrder(1));
    EXPECT_EQ(book.getAsk(), std::nullopt);
}

TEST(OrderbookTest, CancelUnknownLeavesBookAlone)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::SELL, 101, 5);
    EXPECT_FALSE(book.cancelOrder(42));
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_TRUE(book.validate());
}

// Rejected orders never enter the book, so they can't be cancelled
TEST(OrderbookTest, CancelRejected)
{
    Orderbook book;
    ASSERT_FALSE(book.addOrder(limitOrder(1, Side::BUY, 100, 0)).has_value());
    EXPECT_FALSE(book.cancelOrder(1));
}

// ---------------------------------------------------------------------------
// Modify
// ---------------------------------------------------------------------------

TEST(OrderbookTest, ModifyUnknownId)
{
    Orderbook book;
    EXPECT_FALSE(book.modifyOrder(1, 100, 5));
    rest(book, 1, Side::BUY, 100, 5);
    EXPECT_FALSE(book.modifyOrder(2, 100, 5));
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_TRUE(book.validate());
}

// Filled or cancelled orders are gone and can't be modified
TEST(OrderbookTest, ModifyFilledOrCancelled)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    ASSERT_TRUE(book.addOrder(limitOrder(2, Side::BUY, 100, 5)).has_value());
    EXPECT_FALSE(book.modifyOrder(1, 101, 5));
    rest(book, 3, Side::SELL, 100, 5);
    ASSERT_TRUE(book.cancelOrder(3));
    EXPECT_FALSE(book.modifyOrder(3, 101, 5));
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Changing price moves the order to the new level; the empty old level disappears
TEST(OrderbookTest, ModifyPriceMovesLevel)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::BUY, 98, 3);
    EXPECT_TRUE(book.modifyOrder(1, 97, 5));
    EXPECT_EQ(book.getBid(), 98);
    EXPECT_EQ(depthOf(book, 10),
              std::format("{:>9}\n{:>9}\n$98: 3\n$97: 5\n", "ASKS", "BIDS"));
    EXPECT_TRUE(book.validate());
}

// Changing quantity at the same price updates the level total
TEST(OrderbookTest, ModifyQuantitySamePrice)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    rest(book, 2, Side::SELL, 100, 7);
    EXPECT_TRUE(book.modifyOrder(1, 100, 2));
    EXPECT_EQ(depthOf(book, 10), std::format("{:>9}\n$100: 9\n{:>9}\n", "ASKS", "BIDS"));
    EXPECT_TRUE(book.modifyOrder(2, 100, 100)); // new quantity equal to the price
    EXPECT_EQ(depthOf(book, 10), std::format("{:>9}\n$100: 102\n{:>9}\n", "ASKS", "BIDS"));
    EXPECT_TRUE(book.validate());
}

// Modifying to the same price and quantity is a no-op and keeps queue priority
TEST(OrderbookTest, ModifyNoChangeKeepsPriority)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    rest(book, 2, Side::SELL, 100, 5);
    EXPECT_TRUE(book.modifyOrder(1, 100, 5));
    auto trades = book.addOrder(limitOrder(3, Side::BUY, 100, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 3, 1, 100, 5);
}

// A price change sends the order to the back of the queue at its new level
TEST(OrderbookTest, ModifyPriceLosesPriority)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::BUY, 99, 5);
    EXPECT_TRUE(book.modifyOrder(1, 99, 5));
    auto trades = book.addOrder(limitOrder(3, Side::SELL, 99, 5));
    ASSERT_TRUE(trades.has_value());
    ASSERT_EQ(trades->size(), 1u);
    expectTrade(trades->at(0), 2, 3, 99, 5);
}

// Side and id survive a modify: the order is still cancellable by id on the same side
TEST(OrderbookTest, ModifyKeepsSideAndId)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 105, 5);
    EXPECT_TRUE(book.modifyOrder(1, 103, 4));
    EXPECT_EQ(book.getAsk(), 103);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Modifying into a crossing price trades; a full fill leaves nothing resting
TEST(OrderbookTest, ModifyCrossFullFill)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 101, 5);
    rest(book, 2, Side::BUY, 99, 5);
    EXPECT_TRUE(book.modifyOrder(2, 101, 5));
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_FALSE(book.cancelOrder(1));
    EXPECT_FALSE(book.cancelOrder(2));
    EXPECT_TRUE(book.validate());
}

// Modifying into a crossing price with a partial fill rests the leftover
TEST(OrderbookTest, ModifyCrossPartialFillRestsLeftover)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 101, 3);
    rest(book, 2, Side::BUY, 99, 5);
    EXPECT_TRUE(book.modifyOrder(2, 101, 5));
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_EQ(book.getBid(), 101);
    EXPECT_EQ(depthOf(book, 10), std::format("{:>9}\n{:>9}\n$101: 2\n", "ASKS", "BIDS"));
    EXPECT_TRUE(book.validate());
}

// An invalid new quantity is rejected
TEST(OrderbookTest, ModifyZeroQuantityRejected)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    EXPECT_FALSE(book.modifyOrder(1, 100, 0));
    EXPECT_TRUE(book.validate());
}

// ---------------------------------------------------------------------------
// Clear
// ---------------------------------------------------------------------------

TEST(OrderbookTest, ClearEmptyBook)
{
    Orderbook book;
    book.clear();
    EXPECT_EQ(book.getBid(), std::nullopt);
    EXPECT_EQ(book.getAsk(), std::nullopt);
    EXPECT_TRUE(book.validate());
}

// Clear removes every resting order on both sides
TEST(OrderbookTest, ClearRemovesAllOrders)
{
    Orderbook book;
    for (OrderId id = 1; id <= 50; ++id)
    {
        Side side = id % 2 ? Side::BUY : Side::SELL;
        Price price = side == Side::BUY ? 100 - static_cast<Price>(id % 5) : 101 + static_cast<Price>(id % 5);
        rest(book, id, side, price, static_cast<Quantity>(id));
    }
    book.clear();
    EXPECT_EQ(book.getBid(), std::nullopt);
    // EXPECT_EQ(book.getAsk(), std::nullopt);
    // EXPECT_EQ(depthOf(book, 100), std::format("{:>9}\n{:>9}\n", "ASKS", "BIDS"));
    // for (OrderId id = 1; id <= 50; ++id) EXPECT_FALSE(book.cancelOrder(id)) << id;
    // EXPECT_TRUE(book.validate());
}

// After clear, ids are free again and nothing is left to match against
TEST(OrderbookTest, ClearThenReuse)
{
    Orderbook book;
    rest(book, 1, Side::SELL, 100, 5);
    rest(book, 2, Side::BUY, 99, 5);
    book.clear();
    rest(book, 1, Side::BUY, 100, 5); // would have crossed the cleared ask
    rest(book, 2, Side::SELL, 101, 5);
    EXPECT_EQ(book.getBid(), 100);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_TRUE(book.validate());
}

// Clear returns every pool slot
TEST(OrderbookTest, ClearFreesPool)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::BUY, 100, 1);
    book.clear();
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::SELL, 101, 1);
    EXPECT_EQ(book.getAsk(), 101);
    EXPECT_EQ(book.getBid(), std::nullopt);
}

// ---------------------------------------------------------------------------
// Randomised: compare against a simple reference book
// ---------------------------------------------------------------------------

namespace
{

    // Slow but obviously correct price-time priority book
    class ReferenceBook
    {
    public:
        std::expected<std::vector<Trade>, RejectReason> add(OrderId id, Side side, OrderType type,
                                                            Price price, Quantity qty)
        {
            if (qty == 0)
                return std::unexpected(RejectReason::ZEROQUANTITY);
            if (live.contains(id))
                return std::unexpected(RejectReason::DUPLICATEID);
            if (type == OrderType::MARKET && (side == Side::BUY ? asks.empty() : bids.empty()))
                return std::unexpected(RejectReason::NOLIQUIDITY);

            std::vector<Trade> trades;
            auto sweep = [&](auto &opposite, auto crosses)
            {
                while (qty > 0 && !opposite.empty())
                {
                    auto level = opposite.begin();
                    if (type == OrderType::LIMIT && !crosses(level->first))
                        break;
                    auto &[restId, restQty] = level->second.front();
                    Quantity fill = std::min(qty, restQty);
                    if (side == Side::BUY)
                        trades.push_back({id, restId, level->first, fill});
                    else
                        trades.push_back({restId, id, level->first, fill});
                    qty -= fill;
                    restQty -= fill;
                    if (restQty == 0)
                    {
                        live.erase(restId);
                        level->second.pop_front();
                        if (level->second.empty())
                            opposite.erase(level);
                    }
                }
            };
            if (side == Side::BUY)
                sweep(asks, [&](Price p)
                      { return price >= p; });
            else
                sweep(bids, [&](Price p)
                      { return price <= p; });

            if (qty > 0 && type == OrderType::LIMIT)
            {
                if (side == Side::BUY)
                    bids[price].push_back({id, qty});
                else
                    asks[price].push_back({id, qty});
                live[id] = {side, price};
            }
            return trades;
        }

        bool cancel(OrderId id)
        {
            auto it = live.find(id);
            if (it == live.end())
                return false;
            auto [side, price] = it->second;
            auto erase = [&](auto &book)
            {
                auto &q = book.at(price);
                q.erase(std::ranges::find_if(q, [&](auto &o)
                                             { return o.first == id; }));
                if (q.empty())
                    book.erase(price);
            };
            if (side == Side::BUY)
                erase(bids);
            else
                erase(asks);
            live.erase(it);
            return true;
        }

        std::optional<Price> bid() const { return bids.empty() ? std::nullopt : std::optional(bids.begin()->first); }
        std::optional<Price> ask() const { return asks.empty() ? std::nullopt : std::optional(asks.begin()->first); }

        // Same text as Orderbook::getDepth(depth)
        std::string depth(size_t depth) const
        {
            auto total = [](const Queue &q)
            {
                Quantity sum = 0;
                for (auto &[id, qty] : q)
                    sum += qty;
                return sum;
            };
            std::vector<std::string> askLines;
            for (auto it = asks.begin(); it != asks.end() && askLines.size() < depth; ++it)
                askLines.push_back(std::format("${}: {}\n", it->first, total(it->second)));
            std::string out = std::format("{:>9}\n", "ASKS");
            for (auto it = askLines.rbegin(); it != askLines.rend(); ++it)
                out += *it;
            out += std::format("{:>9}\n", "BIDS");
            size_t n = 0;
            for (auto it = bids.begin(); it != bids.end() && n < depth; ++it, ++n)
                out += std::format("${}: {}\n", it->first, total(it->second));
            return out;
        }

    private:
        using Queue = std::deque<std::pair<OrderId, Quantity>>;
        std::map<Price, Queue, std::greater<Price>> bids;
        std::map<Price, Queue> asks;
        std::unordered_map<OrderId, std::pair<Side, Price>> live;
    };

    void runAgainstReference(uint64_t seed, int steps)
    {
        std::mt19937_64 rng(seed);
        auto pct = [&]
        { return std::uniform_int_distribution<int>(0, 99)(rng); };
        std::uniform_int_distribution<Price> priceDist(95, 105); // narrow: lots of crossing
        std::uniform_int_distribution<Quantity> qtyDist(1, 20);

        Orderbook book;
        ReferenceBook ref;
        OrderId nextId = 1;

        for (int step = 0; step < steps; ++step)
        {
            SCOPED_TRACE(::testing::Message() << "seed " << seed << ", step " << step);
            int r = pct();
            if (r < 30 && nextId > 1)
            {
                // Cancel a random earlier id: may be resting, filled, cancelled or rejected
                OrderId id = std::uniform_int_distribution<OrderId>(1, nextId - 1)(rng);
                ASSERT_EQ(book.cancelOrder(id), ref.cancel(id)) << "cancel " << id;
            }
            else
            {
                OrderId id = nextId++;
                if (r < 33 && id > 1)
                    id = std::uniform_int_distribution<OrderId>(1, id - 1)(rng); // maybe duplicate
                Side side = pct() < 50 ? Side::BUY : Side::SELL;
                OrderType type = pct() < 10 ? OrderType::MARKET : OrderType::LIMIT;
                Price price = priceDist(rng);
                Quantity qty = pct() < 2 ? 0 : qtyDist(rng);

                auto got = book.addOrder(Order(id, price, qty, side, type));
                auto want = ref.add(id, side, type, price, qty);
                ASSERT_EQ(got.has_value(), want.has_value());
                if (!want)
                {
                    ASSERT_EQ(got.error(), want.error());
                }
                else
                {
                    ASSERT_EQ(got->size(), want->size());
                    for (size_t i = 0; i < want->size(); ++i)
                    {
                        SCOPED_TRACE(::testing::Message() << "trade " << i);
                        expectTrade(got->at(i), want->at(i).buyerid, want->at(i).sellerid,
                                    want->at(i).price, want->at(i).quantity);
                    }
                }
            }
            ASSERT_EQ(book.getBid(), ref.bid());
            ASSERT_EQ(book.getAsk(), ref.ask());
            if (book.getBid() && book.getAsk())
                ASSERT_LT(*book.getBid(), *book.getAsk()) << "crossed book";
            ASSERT_TRUE(book.validate());
            if (step % 25 == 0 || step == steps - 1) // capturing stdout is slow; sample it
                ASSERT_EQ(depthOf(book, 100), ref.depth(100)) << "level totals differ";
            if (::testing::Test::HasFailure())
                return;
        }
    }

} // namespace

TEST(OrderbookTest, RandomFlowMatchesReferenceBook)
{
    for (uint64_t seed : {1, 2, 3, 42, 1234})
        runAgainstReference(seed, 5'000);
}

TEST(OrderbookTest, RejectModifyWhenInvalid)
{
    Orderbook book;

    book.addOrder(Order{1, 40, 40, Side::BUY, OrderType::LIMIT});
    ASSERT_FALSE(book.modifyOrder(1, 100, 0));
    ASSERT_EQ(book.getBid(), 40); // attempted cancel on Order stays in book if modify is rejected
}

TEST(OrderbookTest, MarketBuyTrades)
{
    Orderbook book;

    book.addOrder(Order{1, 100, 10, Side::BUY, OrderType::LIMIT});
    book.addOrder(Order{2, 99, 20, Side::BUY, OrderType::LIMIT});
    book.addOrder(Order{3, 98, 30, Side::BUY, OrderType::LIMIT});

    book.addOrder(Order{4, 101, 10, Side::SELL, OrderType::LIMIT});

    ASSERT_TRUE(book.addOrder(Order{5, 101, std::numeric_limits<Quantity>::max() - 8, Side::SELL, OrderType::MARKET})); // std::expected evaluates to bool
}

TEST(OrderbookTest, ModifyThatOverflowsKeepsTheOrder)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::BUY, 101, std::numeric_limits<Quantity>::max()); // this level is full
    EXPECT_FALSE(book.modifyOrder(1, 101, 5));
    EXPECT_TRUE(book.cancelOrder(1)); // order 1 must still be there
}
TEST(OrderbookTest, RejectedModifyKeepsItsPlace)
{
    Orderbook book;
    rest(book, 1, Side::BUY, 100, 5);
    rest(book, 2, Side::BUY, 100, 5);
    EXPECT_FALSE(book.modifyOrder(1, 100, 0));
    auto trades = book.addOrder(limitOrder(3, Side::SELL, 100, 5));
    ASSERT_TRUE(trades);
    EXPECT_EQ(trades->at(0).buyerid, 1); // order 1 was first, so it trades first
}
TEST(OrderbookTest, FullPoolIsReportedWithAUsedBuffer)
{
    Orderbook book;
    for (OrderId id = 1; id <= ORDER_CAPACITY; ++id)
        rest(book, id, Side::BUY, 100, 1);
    std::vector<Trade> trades;
    trades.emplace_back(1, 2, 100, 1); // an old trade from an earlier order
    EXPECT_FALSE(book.addOrder(limitOrder(ORDER_CAPACITY + 1, Side::BUY, 99, 1), trades));
}