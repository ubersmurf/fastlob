#pragma once

#include <cstdint>

namespace fastlob::engine {

using OrderId = uint64_t; // engine inside id, gateway assigns
using Price = int64_t;    // fixed-point, with kPriceScale
using Qty = int64_t;

enum class Side : uint8_t { Buy, Sell };
enum class OrderType : uint8_t { Limit, Market };
enum class TimeInForce : uint8_t { Day, GTC, IOC, FOK };

} // namespace fastlob::engine