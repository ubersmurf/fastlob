#pragma once

#include <cstdint>
#include <string_view>
#include <variant>

namespace fastlob {

inline constexpr int64_t kPriceScale = 10'000;

enum class ParseError : uint8_t {
    None = 0,
    TruncatedBuffer,    // message comes incomplete
    InvalidHeader,      // 8=FIX.4.2 or 9=BodyLength order is wrong
    BodyLengthMismatch, // 9= value is not equal to actual bodylength
    ChecksumMismatch,   // 10= checksum validation is wrong
    UnknownMsgType,     // 35= unsupported type
    MissingRequiredTag, // missing a required fix tag
    MalformedField,     // tag=value\x01 syntax is wrong(no '=')
    InvalidNumberFormat,// price, amount or tag id cannot be converted to a number
    InvalidFieldValue   // invalid enum character, duplicate tag
};

enum class Side : uint8_t {
    Buy = '1',
    Sell = '2'
};

enum class OrdType : uint8_t {
    Market = '1',
    Limit = '2'
};

enum class TimeInForce : uint8_t {
    Day = '0',
    GoodTillCancel = '1',
    ImmediateOrCancel = '3',
    FillOrKill = '4'
};

struct Header {
    std::string_view begin_string;     // tag 8
    uint32_t body_length{0};           // tag 9
    uint64_t msg_seq_num{0};           // tag 34
    std::string_view sender_comp_id;   // tag 49
    std::string_view target_comp_id;   // tag 56
    std::string_view sending_time;     // tag 52
};

struct NewOrderSingle {
    std::string_view cl_ord_id;        // tag 11
    std::string_view symbol;           // tag 55
    Side side{Side::Buy};              // tag 54
    int64_t order_qty{0};              // tag 38
    OrdType ord_type{OrdType::Limit};  // tag 40
    int64_t price{0};                  // tag 44
    TimeInForce tif{TimeInForce::Day}; // tag 59
};

struct OrderCancelRequest {
    std::string_view orig_cl_ord_id;   // tag 41
    std::string_view cl_ord_id;        // tag 11    
    std::string_view symbol;           // tag 55 
    Side side{Side::Buy};              // tag 54
};

struct OrderCancelReplaceRequest {
    std::string_view orig_cl_ord_id;   // tag 41
    std::string_view cl_ord_id;        // tag 11        
    std::string_view symbol;           // tag 55        
    Side side{Side::Buy};              // tag 54    
    int64_t order_qty{0};              // tag 38    
    OrdType ord_type{OrdType::Limit};  // tag 40        
    int64_t price{0};                  // tag 44    
};

using MessageBody = std::variant<
    NewOrderSingle,
    OrderCancelRequest,
    OrderCancelReplaceRequest
>;

struct Trailer {
    uint8_t checksum{0};               // tag 10
};

/**
 * @brief Zero-copy parsed FIX 4.2 message.
 *
 * @warning LIFETIME CONTRACT: All std::string_view fields in this struct point directly
 * into the source network buffer. Accessing these fields after the source buffer is
 * destroyed or overwritten results in Undefined Behavior (UB).
 */
struct ParsedMessage {
    Header header{};
    MessageBody body{};
    Trailer trailer{};
};

struct ParseResult {
    ParsedMessage message{};
    ParseError error{ParseError::None};
    size_t consumed{0};
    uint32_t error_tag{0};

    constexpr bool ok() const noexcept {
        return error == ParseError::None;
    }
};

} // namespace fastlob