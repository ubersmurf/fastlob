#include "fastlob/order_book.hpp"

#include <algorithm>

namespace fastlob::engine {
    OrderBook::OrderBook(std::size_t max_orders) : free_head_(kNull) {
        // constructors only job is allocate the whole memory at one time to ensure no more allocation
        if (max_orders == 0) {
            return;
        }

        pool.resize(max_orders);
        index_.reserve(max_orders);

        for (std::size_t i = 0; i + 1 < max_orders; ++i) {
            pool[i].next = static_cast<uint32_t>(i+1);
        }
        pool.back().next = kNull;
        free_head_ = 0;
    }

    void OrderBook::submit(const NewOrderCmd& cmd, EventBuffer& out) {
        // validate order quantity before touching book state
        if (cmd.qty <= 0) {
            out.push_back(EngineEvent{
                .type = EventType::Rejected,
                .reason = Reason::InvalidQty,
                .side = cmd.side,
                .order_id = cmd.id,
                .counter_id = 0,
                .price = cmd.price,
                .qty = cmd.qty
            });
            return;
        }

        // all-or-nothing pre-check for fill-or-kill(FOK) orders
        if (cmd.tif == TimeInForce::FOK && !can_fill_fully(cmd)) {
            out.push_back(EngineEvent{
                .type = EventType::Rejected,
                .reason = Reason::FokUnfillable,
                .side = cmd.side,
                .order_id = cmd.id,
                .counter_id = 0,
                .price = cmd.price,
                .qty = cmd.qty
            });
            return;
        }

        // record accepted event index so we can overwrite it if rest() fails with BookFull
        const std::size_t accepted_idx = out.size();
        out.push_back(EngineEvent{
            .type = EventType::Accepted,
            .reason = Reason::None,
            .side = cmd.side,
            .order_id = cmd.id,
            .counter_id = 0,
            .price = cmd.price,
            .qty = cmd.qty
        });

        // match aggressively against the opposing side in price-time FIFO order
        const Qty remaining = match(cmd, out);
        if (remaining == 0) return;

        // handle unfilled remainder according to OrderType and TimeInForce
        if (cmd.type == OrderType::Market) {
            out.push_back(EngineEvent{
                .type = EventType::Cancelled,
                .reason = Reason::MarketNoLiquidity,
                .side = cmd.side,
                .order_id = cmd.id,
                .counter_id = 0,
                .price = cmd.price,
                .qty = remaining
            });
            return;
        }

        if (cmd.tif == TimeInForce::IOC) {
            out.push_back(EngineEvent{
                .type = EventType::Cancelled,
                .reason = Reason::IocRemainder,
                .side = cmd.side,
                .order_id = cmd.id,
                .counter_id = 0,
                .price = cmd.price,
                .qty = remaining
            });
            return;
        }

        // day and gtc limit orders rest any unfiled remainder in the book
        if (!rest(cmd, remaining, out)) {
            // rest() pushed Rejected(BookFull) at the back, move it over Accepted and pop the duplicate
            out[accepted_idx] = out.back();
            out.pop_back();
        }
    }

    void OrderBook::cancel(OrderId id, EventBuffer& out) {
        const auto idx_it = index_.find(id);
        if (idx_it == index_.end()) {
            out.push_back(EngineEvent{
                .type = EventType::Rejected,
                .reason = Reason::UnknownOrder,
                .side = Side::Buy,
                .order_id = id,
                .counter_id = 0,
                .price = 0,
                .qty = 0
            });
            return;
        }

        // copy order metadata before relasing the pool node
        const uint32_t idx = idx_it->second;
        const Node& node = pool[idx];
        const Qty cancelled_qty = node.remaining;
        const Price price = node.price;
        const Side side = node.side;

        // unlink from the price level's FIFO list and prune the level if now empty
        if (side == Side::Buy) {
            const auto lvl_it = bids_.find(price);
            unlink(lvl_it->second, idx);
            if (lvl_it->second.head == kNull) {
                bids_.erase(lvl_it);
            }
        } else {
            const auto lvl_it = asks_.find(price);
            unlink(lvl_it->second, idx);
            if (lvl_it->second.head == kNull) {
                asks_.erase(lvl_it);
            }
        }

        // remove from lookup index, return slot to free-list, emit cancelled event
        index_.erase(idx_it);
        free_node(idx);

        out.push_back(EngineEvent{
            .type = EventType::Cancelled,
            .reason = Reason::UserRequested,
            .side = side,
            .order_id = id,
            .counter_id = 0,
            .price = price,
            .qty = cancelled_qty
        });
    }

    std::optional<Price> OrderBook::best_bid() const noexcept {
        return bids_.empty() ? std::nullopt : std::optional{bids_.begin()->first};
    }

    std::optional<Price> OrderBook::best_ask() const noexcept {
        return asks_.empty() ? std::nullopt : std::optional{asks_.begin()->first};
    }

    std::size_t OrderBook::resting_orders() const noexcept {
        return index_.size();
    }

    uint32_t OrderBook::alloc_node() noexcept {
        if (free_head_ == kNull) {
            return kNull;
        }

        const uint32_t idx = free_head_;
        free_head_ = pool[idx].next;

        pool[idx].prev = kNull;
        pool[idx].next = kNull;

        return idx;
    }

    void OrderBook::free_node(uint32_t node_idx) noexcept {
        pool[node_idx].prev = kNull;
        pool[node_idx].next = free_head_;
        free_head_ = node_idx;
    }

    void OrderBook::append_to_level(Level& level, uint32_t node_idx) noexcept {

        Node& node = pool[node_idx];

        // new node always enters at the back of the FIFO queue, so nothing comes after it
        node.next = kNull;

        if (level.head == kNull) {
            // case 1: level is currently empty node becomes both head and tail
            node.prev = kNull;
            level.head = node_idx;
            level.tail = node_idx;
        } else {
            // case 2: level already has resting orders link after current tail
            pool[level.tail].next = node_idx;
            node.prev = level.tail;
            level.tail = node_idx;
        }

        level.total_qty += node.remaining;
    }

    void OrderBook::unlink(Level& level, uint32_t node_idx) noexcept {
        Node& node = pool[node_idx];

        // rewire the left neighbor based on its destination(head or not)
        if (node.prev != kNull) {
            pool[node.prev].next = node.next;
        } else {
            level.head = node.next;
        }

        // rewire the right neight based on its destination(tail or not)
        if (node.next != kNull) {
            pool[node.next].prev = node.prev;
        } else {
            level.tail = node.prev;
        }

        // clear the node's links
        node.prev = kNull;
        node.next = kNull;

        level.total_qty -= node.remaining;
    }

    bool OrderBook::can_fill_fully(const NewOrderCmd& cmd) const noexcept {
        Qty accumulated = 0;

        if (cmd.side == Side::Buy) {
            // scan lowest-priced ask levels first
            for (const auto& [price, level] : asks_) {
                // for limit orders stop as soon as ask price exceeds our max willing buy price
                if (cmd.type == OrderType::Limit && price > cmd.price) break;
                accumulated += level.total_qty;
                // early exit once target quantity is guaranteed
                if (accumulated >= cmd.qty) return true;
            }
        } else {
            // scan highest-priced bid levels first
            for (const auto& [price, level] : bids_) {
                // for limit orders stop as soon as bid price drops below our min willing sell price
                if (cmd.type == OrderType::Limit && price < cmd.price) break;
                accumulated += level.total_qty;
                // early exit once target quantity is guaranteed
                if (accumulated >= cmd.qty) return true;
            }
        }

        return false;
    }

    Qty OrderBook::match(const NewOrderCmd& cmd, EventBuffer& out) noexcept {
        Qty remaining = cmd.qty;

        if (cmd.side == Side::Buy) {
            // match incoming buy against resting asks from lowest price upwards
            while (remaining > 0 && !asks_.empty()) {
                const auto lvl_it = asks_.begin();
                const Price best_ask_price = lvl_it->first;

                // stop if limit buy cannot cross the current best ask
                if (cmd.type == OrderType::Limit && best_ask_price > cmd.price) break;

                Level& level = lvl_it->second;

                // sweep resting orders inside this level strictly in FIFO order (head->tail)
                while (remaining > 0 && level.head != kNull) {
                    const uint32_t passive_idx = level.head;
                    Node& passive_node = pool[passive_idx];

                    const Qty trade_qty = std::min(remaining, passive_node.remaining);

                    // deduct matched quantity from aggressive order, passive node, and level aggregate
                    remaining -= trade_qty;
                    passive_node.remaining -= trade_qty;
                    level.total_qty -= trade_qty;

                    out.push_back(EngineEvent{
                        .type = EventType::Trade,
                        .reason = Reason::None,
                        .side = cmd.side,
                        .order_id = cmd.id,
                        .counter_id = passive_node.id,
                        .price = passive_node.price,
                        .qty = trade_qty
                    });

                    // if passive order is completely filled, unlink and recycle its pool slot
                    if (passive_node.remaining == 0) {
                        const OrderId filled_id = passive_node.id;
                        unlink(level, passive_idx);
                        index_.erase(filled_id);
                        free_node(passive_idx);
                    }
                }

                // prune empty price level so asks_.begin() always points to active liquidity
                if (level.head == kNull) {
                    asks_.erase(lvl_it);
                }
            }
        } else {
            // match incoming sell against resting bids from highest price downwards
            while (remaining > 0 && !bids_.empty()) {
                const auto lvl_it = bids_.begin();
                const Price best_bid_price = lvl_it->first;

                // stop if limit sell cannot cross the current best bid
                if (cmd.type == OrderType::Limit && best_bid_price < cmd.price) break;

                Level& level = lvl_it->second;

                // sweep resting orders inside this level strictly in FIFO order (head->tail)
                while (remaining > 0 && level.head != kNull) {
                    const uint32_t passive_idx = level.head;
                    Node& passive_node = pool[passive_idx];

                    const Qty trade_qty = std::min(remaining, passive_node.remaining);

                    remaining -= trade_qty;
                    passive_node.remaining -= trade_qty;
                    level.total_qty -= trade_qty;

                    out.push_back(EngineEvent{
                        .type = EventType::Trade,
                        .reason = Reason::None,
                        .side = cmd.side,
                        .order_id = cmd.id,
                        .counter_id = passive_node.id,
                        .price = passive_node.price,
                        .qty = trade_qty
                    });

                    // if passive order is completely filled, unlink and recycle its pool slot
                    if (passive_node.remaining == 0) {
                        const OrderId filled_id = passive_node.id;
                        unlink(level, passive_idx);
                        index_.erase(filled_id);
                        free_node(passive_idx);
                    }
                }

                // prune empty price level so bids_.begin() always points to active liquidity
                if (level.head == kNull) {
                    bids_.erase(lvl_it);
                }
            }
        }

        return remaining;
    }

    bool OrderBook::rest(const NewOrderCmd& cmd, Qty remaining, EventBuffer& out) noexcept {
        // acquire preallocated slot from the object pool O(1)
        uint32_t idx = alloc_node();

        if (idx == kNull) {
            out.push_back(EngineEvent{
                .type = EventType::Rejected,
                .reason = Reason::BookFull,
                .side = cmd.side,
                .order_id = cmd.id,
                .counter_id = 0,
                .price = cmd.price,
                .qty = remaining
            });
            return false;
        }

        Node& node = pool[idx];
        node.id = cmd.id;
        node.price = cmd.price;
        node.remaining = remaining;
        node.side = cmd.side;

        if (cmd.side == Side::Buy) {
            append_to_level(bids_[cmd.price], idx);
        } else {
            append_to_level(asks_[cmd.price], idx);
        }

        index_.emplace(cmd.id, idx);
        return true;
    }

} // namespace fastlob::engine