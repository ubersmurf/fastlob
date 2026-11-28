#pragma once

#include "fastlob/types.hpp"
#include <vector>

namespace fastlob::engine {

enum class EventType : uint8_t { Accepted, Trade, Cancelled, Rejected };

enum class Reason : uint8_t {
    None,                   
    UserRequested,          // cancel order
    IocRemainder,           // unfilled part of IOC
    FokUnfillable,          // FOK is not fully filled
    MarketNoLiquidity,      // remainder from market order
    UnknownOrder,           // no cancel target
    BookFull,               // pool is full
    InvalidQty              // 0 or negative amount
};

struct EngineEvent {

    EventType type;
    Reason reason;
    Side side;
    OrderId order_id;       // active(comming) order
    OrderId counter_id;     // passive order in trade, in others 0
    Price price;            // price of passive order in trade
    Qty qty;                // trade: order qty, cancelled: remaining from cancel
};

using EventBuffer = std::vector<EngineEvent>;

} // namespace fastlob::engine