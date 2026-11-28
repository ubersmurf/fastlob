#pragma once 
#include "fastlob/events.hpp"
#include "fastlob/types.hpp"
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace fastlob::engine {

struct NewOrderCmd {
    OrderId id;
    Side side;
    OrderType type;
    TimeInForce tif;
    Price price; // not used in market order(0)
    Qty qty;
};

class OrderBook {

public:


    explicit OrderBook(std::size_t max_orders);

    // results inserted to out, caller clears the out before
    void submit(const NewOrderCmd& cmd, EventBuffer& out);
    void cancel(OrderId id, EventBuffer& out);

    std::optional<Price> best_bid() const noexcept;
    std::optional<Price> best_ask() const noexcept;
    std::size_t resting_orders() const noexcept;

private:

    static constexpr uint32_t kNull = 0xFFFFFFFF;

    struct Node {       // pool element, connects index
        OrderId id;
        Price price;
        Qty remaining;
        Side side;
        uint32_t prev;
        uint32_t next;
    };

    struct Level {      // FIFO
        uint32_t head = kNull;
        uint32_t tail = kNull;
        Qty total_qty = 0;
    };
    
    // object pool management, takes an empty node from free_head_ and goes to the next free_head_

    // if pool is fully filled return kNull
    [[nodiscard]] uint32_t alloc_node() noexcept;

    // cleans the free node and adds it to the head of free_node_ list
    void free_node(uint32_t node_idx) noexcept;

    // double linked intrusive list management

    // for given node_idx connects it to realted level's tail and increments total_qty
    void append_to_level(Level& level, uint32_t node_idx) noexcept;

    // unlinks the given node_idx from related level's head/tail chain in O(1) time
    // and decrements level.total_qty for node.remaining amount
    void unlink(Level& level, uint32_t node_idx) noexcept;

    // fok pre control (read-only)
    bool can_fill_fully(const NewOrderCmd& cmd) const noexcept;

    // matching cycle

    // matches the comming order with other side's(asks_ or bids_) best price as long as price intersects
    // with FIFO order; in each match adds Trade in out, cleans passive orders with unlink + free_node + index_.erase()
    // return the remaining amount
    Qty match(const NewOrderCmd& cmd, EventBuffer& out) noexcept;

    // writes the remaining amount to book
    // calls alloc_node() for the remaining part, fills the node,
    // appends to related level (if not created, creates in map) and saves to index_
    // if pool is fully filled returns false 
    bool rest(const NewOrderCmd& cmd, Qty remaining, EventBuffer& out) noexcept;

    std::vector<Node> pool;
    uint32_t free_head_;
    std::unordered_map<OrderId, uint32_t> index_;       // id = pool index
    std::map<Price, Level, std::greater<Price>> bids_;  // best = begin()
    std::map<Price, Level> asks_;                       // best = begin()

};

} // namespace fastlob::engine