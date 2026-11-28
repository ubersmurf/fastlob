#include <gtest/gtest.h>

#include "fastlob/events.hpp"
#include "fastlob/order_book.hpp"
#include "fastlob/types.hpp"

namespace {

using namespace fastlob::engine;

// PART 1: Basic Book Insertion & Best Bid/Ask Tracking

TEST(OrderBookBasicsTest, EmptyBookInitialState) {
    OrderBook book(100);

    // Brand new book must have no best bid/ask quotes and zero resting orders
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.resting_orders(), 0U);
}

TEST(OrderBookBasicsTest, AddSingleBidAndAsk) {
    OrderBook book(100);
    EventBuffer out;

    // 1. Submit non-crossing Buy order (100.0000 -> 1'000'000) -> rests on Bid side
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 50}, out);

    // Must emit a single Accepted event and update best_bid to 1'000'000
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[0].order_id, 1U);
    EXPECT_EQ(book.best_bid(), 1'000'000);
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.resting_orders(), 1U);
    out.clear();

    // 2. Submit non-crossing Sell order (101.0000 -> 1'010'000) -> rests on Ask side
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'010'000, 40}, out);

    // Must emit Accepted, keep best_bid at 1'000'000, and set best_ask to 1'010'000
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[0].order_id, 2U);
    EXPECT_EQ(book.best_bid(), 1'000'000);
    EXPECT_EQ(book.best_ask(), 1'010'000);
    EXPECT_EQ(book.resting_orders(), 2U);
}

TEST(OrderBookBasicsTest, BestPriceUpdatesOnBetterQuotes) {
    OrderBook book(100);
    EventBuffer out;

    // Seed initial top-of-book: Bid 100.0000 (1'000'000), Ask 101.0000 (1'010'000)
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 10}, out);
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'010'000, 10}, out);
    out.clear();

    // Submit worse quotes (Bid 99.0000 -> 990'000, Ask 102.0000 -> 1'020'000)
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::Day, 990'000, 10}, out);
    book.submit(NewOrderCmd{4, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'020'000, 10}, out);
    out.clear();

    // Worse quotes must rest deeper in the book without changing best_bid or best_ask
    EXPECT_EQ(book.best_bid(), 1'000'000);
    EXPECT_EQ(book.best_ask(), 1'010'000);
    EXPECT_EQ(book.resting_orders(), 4U);

    // Submit tighter quotes inside the spread (Bid 100.5000 -> 1'005'000, Ask 100.7500 -> 1'007'500)
    book.submit(NewOrderCmd{5, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'005'000, 10}, out);
    book.submit(NewOrderCmd{6, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'007'500, 10}, out);
    out.clear();

    // Top-of-book must immediately reflect the tighter prices
    EXPECT_EQ(book.best_bid(), 1'005'000);
    EXPECT_EQ(book.best_ask(), 1'007'500);
    EXPECT_EQ(book.resting_orders(), 6U);
}

// Matching Engine Core & Price-Time Priority (FIFO)

TEST(OrderBookMatchingTest, ExactFullMatch) {
    OrderBook book(100);
    EventBuffer out;

    // 1. Place a passive Buy order: 50 qty @ 100.0000
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 50}, out);
    out.clear();

    // 2. Submit an opposing Sell order with exact same price and qty
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 50}, out);

    // Must emit Accepted first, followed by a single Trade event
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[0].order_id, 2U);

    // Trade event must link aggressive order (2) with passive resting order (1)
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].order_id, 2U);
    EXPECT_EQ(out[1].counter_id, 1U);
    EXPECT_EQ(out[1].price, 1'000'000);
    EXPECT_EQ(out[1].qty, 50);

    // Both orders are completely filled -> book must be empty and pool slots recycled
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.resting_orders(), 0U);
}

TEST(OrderBookMatchingTest, PassivePriceDeterminesTradePrice) {
    OrderBook book(100);
    EventBuffer out;

    // 1. Resting Sell order sits at 100.0000 (1'000'000)
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    out.clear();

    // 2. Aggressive Buy crosses the spread willing to pay up to 102.0000 (1'020'000)
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'020'000, 20}, out);

    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[1].type, EventType::Trade);
    // Execution price MUST be the passive (maker) price (1'000'000), giving price improvement to buyer
    EXPECT_EQ(out[1].price, 1'000'000);
}

TEST(OrderBookMatchingTest, PartialMatchAndRemainderRests) {
    OrderBook book(100);
    EventBuffer out;

    // 1. Resting Sell: 30 qty @ 100.0000
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 30}, out);
    out.clear();

    // 2. Larger Buy: 80 qty @ 100.0000 -> matches 30, remaining 50 must rest on Bid side
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 80}, out);

    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].qty, 30);

    // Ask side is depleted; Buy order #2 now sits at 1'000'000 as best_bid
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.best_bid(), 1'000'000);
    EXPECT_EQ(book.resting_orders(), 1U);
}

TEST(OrderBookMatchingTest, MultiLevelSweepStopsAtLimitPrice) {
    OrderBook book(100);
    EventBuffer out;

    // Populate 3 Ask levels: 100.0000 (20), 101.0000 (30), 102.0000 (40)
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'010'000, 30}, out);
    book.submit(NewOrderCmd{3, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'020'000, 40}, out);
    out.clear();

    // Buy 60 @ 101.5000 (1'015'000) -> sweeps 100.0000 and 101.0000 (50 total), stops before 102.0000, rests 10
    book.submit(NewOrderCmd{4, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'015'000, 60}, out);

    // 1 Accepted + 2 Trades (must NOT touch level 1'020'000)
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0].type, EventType::Accepted);

    // First trade must hit the best (lowest) ask price first
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].counter_id, 1U);
    EXPECT_EQ(out[1].price, 1'000'000);
    EXPECT_EQ(out[1].qty, 20);

    // Second trade moves up to the next ask level
    EXPECT_EQ(out[2].type, EventType::Trade);
    EXPECT_EQ(out[2].counter_id, 2U);
    EXPECT_EQ(out[2].price, 1'010'000);
    EXPECT_EQ(out[2].qty, 30);

    // Unfilled 10 qty rests at 1'015'000; 1'020'000 remains untouched as best_ask
    EXPECT_EQ(book.best_bid(), 1'015'000);
    EXPECT_EQ(book.best_ask(), 1'020'000);
    EXPECT_EQ(book.resting_orders(), 2U);
}

TEST(OrderBookMatchingTest, FifoPriorityWithinSamePriceLevel) {
    OrderBook book(100);
    EventBuffer out;

    // Insert 3 Buy orders at the exact same price (1'000'000) in time order: #1 -> #2 -> #3
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    out.clear();

    // Aggressive Sell for 35 qty -> must fill #1 completely (20) and #2 partially (15)
    book.submit(NewOrderCmd{4, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 35}, out);

    ASSERT_EQ(out.size(), 3U);
    // Oldest order (#1) is matched first
    EXPECT_EQ(out[1].counter_id, 1U);
    EXPECT_EQ(out[1].qty, 20);
    // Second oldest order (#2) is matched next for the remaining 15
    EXPECT_EQ(out[2].counter_id, 2U);
    EXPECT_EQ(out[2].qty, 15);

    // Order #2 (5 remaining) and Order #3 (20 remaining) stay resting in the book
    EXPECT_EQ(book.resting_orders(), 2U);
}

// Order Types & Time-In-Force (Market, IOC, FOK)

TEST(OrderBookTifTest, MarketOrderSweepsAndCancelsRemainder) {
    OrderBook book(100);
    EventBuffer out;

    // Total available Ask liquidity = 40 qty across two levels (100.0000 and 105.0000)
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 15}, out);
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'050'000, 25}, out);
    out.clear();

    // Market Buy for 100 qty (price is 0 / ignored)
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Market, TimeInForce::IOC, 0, 100}, out);

    // Must emit Accepted -> 2 Trades -> Cancelled for the unfilled 60 qty
    ASSERT_EQ(out.size(), 4U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].qty, 15);
    EXPECT_EQ(out[2].type, EventType::Trade);
    EXPECT_EQ(out[2].qty, 25);

    // Unfilled remainder of Market order must NEVER rest in the book
    EXPECT_EQ(out[3].type, EventType::Cancelled);
    EXPECT_EQ(out[3].reason, Reason::MarketNoLiquidity);
    EXPECT_EQ(out[3].order_id, 3U);
    EXPECT_EQ(out[3].qty, 60);
    EXPECT_EQ(book.resting_orders(), 0U);
}

TEST(OrderBookTifTest, IocMatchesAvailableAndCancelsRemainder) {
    OrderBook book(100);
    EventBuffer out;

    // Resting Sell: 30 qty @ 100.0000
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 30}, out);
    out.clear();

    // IOC Buy: 70 qty @ 100.0000 -> fills 30, immediately cancels remaining 40
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::IOC, 1'000'000, 70}, out);

    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].qty, 30);

    // Remainder must be cancelled with IocRemainder reason and not rest on Bid side
    EXPECT_EQ(out[2].type, EventType::Cancelled);
    EXPECT_EQ(out[2].reason, Reason::IocRemainder);
    EXPECT_EQ(out[2].qty, 40);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.resting_orders(), 0U);
}

TEST(OrderBookTifTest, FokRejectsWithoutTouchingBookWhenInsufficient) {
    OrderBook book(100);
    EventBuffer out;

    // 30 qty @ 100.0000 (eligible) and 20 qty @ 101.0000 (above limit price)
    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 30}, out);
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'010'000, 20}, out);
    out.clear();

    // FOK Buy for 40 qty @ 100.0000 -> only 30 available at <= 1'000'000 -> must reject cleanly
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::FOK, 1'000'000, 40}, out);

    // Single Rejected event, zero trades, and resting book state completely intact
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Rejected);
    EXPECT_EQ(out[0].reason, Reason::FokUnfillable);
    EXPECT_EQ(out[0].order_id, 3U);
    EXPECT_EQ(book.best_ask(), 1'000'000);
    EXPECT_EQ(book.resting_orders(), 2U);
}

TEST(OrderBookTifTest, FokFillsCompletelyWhenSufficient) {
    OrderBook book(100);
    EventBuffer out;

    book.submit(NewOrderCmd{1, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, 30}, out);
    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'010'000, 20}, out);
    out.clear();

    // FOK Buy for 50 qty @ 101.0000 -> total liquidity across 1'000'000 and 1'010'000 is 50 -> full fill
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::FOK, 1'010'000, 50}, out);

    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(out[1].type, EventType::Trade);
    EXPECT_EQ(out[1].qty, 30);
    EXPECT_EQ(out[2].type, EventType::Trade);
    EXPECT_EQ(out[2].qty, 20);
    EXPECT_EQ(book.resting_orders(), 0U);
}

// Cancellation & Doubly-Linked List Integrity (unlink)

TEST(OrderBookCancelTest, CancelMiddleHeadAndTailOrders) {
    OrderBook book(100);
    EventBuffer out;

    // Create a 3-node FIFO chain at 1'000'000: [1] <-> [2] <-> [3]
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 10}, out);
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 20}, out);
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 30}, out);
    out.clear();

    // 1. Cancel middle node (#2) -> verifies O(1) prev/next relinking: [1] <-> [3]
    book.cancel(2, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Cancelled);
    EXPECT_EQ(out[0].reason, Reason::UserRequested);
    EXPECT_EQ(out[0].order_id, 2U);
    EXPECT_EQ(out[0].qty, 20);
    EXPECT_EQ(book.resting_orders(), 2U);
    out.clear();

    // 2. Cancel head node (#1) -> verifies head pointer advances to #3
    book.cancel(1, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].order_id, 1U);
    EXPECT_EQ(book.resting_orders(), 1U);
    out.clear();

    // 3. Cancel last remaining node (#3) -> verifies empty price level is erased from map
    book.cancel(3, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].order_id, 3U);
    EXPECT_EQ(book.resting_orders(), 0U);
    EXPECT_FALSE(book.best_bid().has_value());
}

TEST(OrderBookCancelTest, CancelUnknownOrAlreadyFilledOrderRejects) {
    OrderBook book(100);
    EventBuffer out;

    // Canceling non-existent order ID must emit Rejected(UnknownOrder)
    book.cancel(999, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Rejected);
    EXPECT_EQ(out[0].reason, Reason::UnknownOrder);
    EXPECT_EQ(out[0].order_id, 999U);
}

// Validation Edge Cases & Object Pool Capacity

TEST(OrderBookEdgeCasesTest, RejectsZeroOrNegativeQuantity) {
    OrderBook book(100);
    EventBuffer out;

    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 0}, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Rejected);
    EXPECT_EQ(out[0].reason, Reason::InvalidQty);
    out.clear();

    book.submit(NewOrderCmd{2, Side::Sell, OrderType::Limit, TimeInForce::Day, 1'000'000, -5}, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Rejected);
    EXPECT_EQ(out[0].reason, Reason::InvalidQty);
}

TEST(OrderBookEdgeCasesTest, PoolExhaustionAndFreeListRecycling) {
    // Initialize book with capacity for only 2 resting orders
    OrderBook book(2);
    EventBuffer out;

    // Fill both pool slots
    book.submit(NewOrderCmd{1, Side::Buy, OrderType::Limit, TimeInForce::Day, 1'000'000, 10}, out);
    book.submit(NewOrderCmd{2, Side::Buy, OrderType::Limit, TimeInForce::Day, 990'000, 10}, out);
    ASSERT_EQ(book.resting_orders(), 2U);
    out.clear();

    // 3rd resting order cannot allocate a node -> must reject with BookFull
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::Day, 980'000, 10}, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Rejected);
    EXPECT_EQ(out[0].reason, Reason::BookFull);
    out.clear();

    // Cancel order #1 -> returns its pool slot back to free_head_
    book.cancel(1, out);
    ASSERT_EQ(book.resting_orders(), 1U);
    out.clear();

    // Resubmitting order #3 must now succeed by reusing the recycled pool slot
    book.submit(NewOrderCmd{3, Side::Buy, OrderType::Limit, TimeInForce::Day, 980'000, 10}, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].type, EventType::Accepted);
    EXPECT_EQ(book.resting_orders(), 2U);
}

} // namespace