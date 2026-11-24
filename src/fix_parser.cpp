#include "fastlob/fix_parser.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace fastlob {

namespace {

constexpr char kSoh = '\x01';
constexpr std::string_view kExpectedBeginString = "8=FIX.4.2\x01";
constexpr size_t kBeginStringTagPrefixLen = 2; // "8="
constexpr size_t kBeginStringValueLen = 7;     // "FIX.4.2"

constexpr std::string_view kBodyLengthPrefix = "9=";
constexpr size_t kBodyLengthPrefixLen = 2;     // "9="

constexpr std::string_view kChecksumPrefix = "10=";
constexpr size_t kChecksumPrefixLen = 3;       // "10="
constexpr size_t kChecksumDigitsLen = 3;       // "XXX"
constexpr size_t kTrailerSohOffset = 6;        // if "10=XXX\x01" index of '\x01' 
constexpr size_t kTrailerSize = 7;             // "10=XXX\x01" total byte size

constexpr uint32_t kTagBeginString = 8U;
constexpr uint32_t kTagBodyLength = 9U;
constexpr uint32_t kTagChecksum = 10U;
constexpr uint32_t kTagClOrdID = 11U;
constexpr uint32_t kTagMsgSeqNum = 34U;
constexpr uint32_t kTagMsgType = 35U;
constexpr uint32_t kTagOrderQty = 38U;
constexpr uint32_t kTagOrdType = 40U;
constexpr uint32_t kTagOrigClOrdID = 41U;
constexpr uint32_t kTagPrice = 44U;
constexpr uint32_t kTagSenderCompID = 49U;
constexpr uint32_t kTagSendingTime = 52U;
constexpr uint32_t kTagSide = 54U;
constexpr uint32_t kTagSymbol = 55U;
constexpr uint32_t kTagTargetCompID = 56U;
constexpr uint32_t kTagTimeInForce = 59U;

[[nodiscard]] std::optional<uint32_t> parse_positive_uint32(std::string_view raw) noexcept {
    if (raw.empty()) {
        return std::nullopt;
    }
    uint32_t value = 0;
    for (char c : raw) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const auto digit = static_cast<uint32_t>(c - '0');
        if (value > (std::numeric_limits<uint32_t>::max() - digit) / 10U) {
            return std::nullopt;
        }
        value = value * 10U + digit;
    }
    return (value > 0U) ? std::optional<uint32_t>{value} : std::nullopt;
}

[[nodiscard]] std::optional<uint64_t> parse_positive_uint64(std::string_view raw) noexcept {
    if (raw.empty()) {
        return std::nullopt;
    }
    uint64_t value = 0;
    for (char c : raw) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const auto digit = static_cast<uint64_t>(c - '0');
        if (value > (std::numeric_limits<uint64_t>::max() - digit) / 10ULL) {
            return std::nullopt;
        }
        value = value * 10ULL + digit;
    }
    return (value > 0ULL) ? std::optional<uint64_t>{value} : std::nullopt;
}

[[nodiscard]] std::optional<int64_t> parse_positive_int64(std::string_view raw) noexcept {
    if (raw.empty()) {
        return std::nullopt;
    }
    int64_t value = 0;
    for (char c : raw) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const int64_t digit = c - '0';
        if (value > (std::numeric_limits<int64_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return (value > 0) ? std::optional<int64_t>{value} : std::nullopt;
}

[[nodiscard]] std::optional<uint8_t> parse_checksum_value(std::string_view raw) noexcept {
    if (raw.size() != kChecksumDigitsLen) {
        return std::nullopt;
    }
    uint32_t value = 0;
    for (char c : raw) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10U + static_cast<uint32_t>(c - '0');
    }
    if (value > 255U) {
        return std::nullopt;
    }
    return static_cast<uint8_t>(value);
}

struct BodyParseOutcome {
    ParseError error{ParseError::None};
    uint32_t error_tag{0};
};

[[nodiscard]] BodyParseOutcome parse_body_fields(std::string_view body_view, ParsedMessage& msg) noexcept {
    char msg_type_char = '\0';

    bool seen_seq_num = false;
    bool seen_sender = false;
    bool seen_target = false;
    bool seen_sending_time = false;
    bool seen_cl_ord_id = false;
    bool seen_orig_cl_ord_id = false;
    bool seen_symbol = false;
    bool seen_tif = false;

    std::string_view cl_ord_id{};
    std::string_view orig_cl_ord_id{};
    std::string_view symbol{};
    std::optional<Side> side{};
    std::optional<int64_t> order_qty{};
    std::optional<OrdType> ord_type{};
    std::optional<int64_t> price{};
    TimeInForce tif{TimeInForce::Day};

    size_t cursor = 0;
    size_t field_index = 0;

    while (cursor < body_view.size()) {
        const size_t soh_pos = body_view.find(kSoh, cursor);
        if (soh_pos == std::string_view::npos) {
            return {ParseError::MalformedField, 0U};
        }

        const std::string_view field = body_view.substr(cursor, soh_pos - cursor);
        cursor = soh_pos + 1;

        const size_t eq_pos = field.find('=');
        if (eq_pos == std::string_view::npos || eq_pos == 0) {
            return {ParseError::MalformedField, 0U};
        }

        const std::string_view tag_str = field.substr(0, eq_pos);
        const std::string_view val_str = field.substr(eq_pos + 1);

        const auto tag_opt = parse_positive_uint32(tag_str);
        if (!tag_opt.has_value()) {
            return {ParseError::InvalidNumberFormat, 0U};
        }

        const uint32_t tag = *tag_opt;

        if (val_str.empty()) {
            return {ParseError::MalformedField, tag};
        }

        // in FIX standards order of 8 9 35 is constant 35 must be the first field of body
        if (field_index == 0) {
            if (tag != kTagMsgType) {
                return {ParseError::InvalidHeader, tag};
            }
            if (val_str.size() != 1) {
                return {ParseError::UnknownMsgType, kTagMsgType};
            }
            msg_type_char = val_str[0];
            if (msg_type_char != 'D' && msg_type_char != 'F' && msg_type_char != 'G') {
                return {ParseError::UnknownMsgType, kTagMsgType};
            }
            ++field_index;
            continue;
        }

        ++field_index;

        switch (tag) {
            case kTagMsgType: // Duplicate Tag 35
                return {ParseError::InvalidFieldValue, kTagMsgType};

            case kTagMsgSeqNum: {
                if (seen_seq_num) return {ParseError::InvalidFieldValue, kTagMsgSeqNum};
                const auto seq = parse_positive_uint64(val_str);
                if (!seq.has_value()) return {ParseError::InvalidNumberFormat, kTagMsgSeqNum};
                msg.header.msg_seq_num = *seq;
                seen_seq_num = true;
                break;
            }
            case kTagSenderCompID:
                if (seen_sender) return {ParseError::InvalidFieldValue, kTagSenderCompID};
                msg.header.sender_comp_id = val_str;
                seen_sender = true;
                break;

            case kTagTargetCompID:
                if (seen_target) return {ParseError::InvalidFieldValue, kTagTargetCompID};
                msg.header.target_comp_id = val_str;
                seen_target = true;
                break;

            case kTagSendingTime:
                if (seen_sending_time) return {ParseError::InvalidFieldValue, kTagSendingTime};
                msg.header.sending_time = val_str;
                seen_sending_time = true;
                break;

            case kTagClOrdID:
                if (seen_cl_ord_id) return {ParseError::InvalidFieldValue, kTagClOrdID};
                cl_ord_id = val_str;
                seen_cl_ord_id = true;
                break;

            case kTagOrigClOrdID:
                if (seen_orig_cl_ord_id) return {ParseError::InvalidFieldValue, kTagOrigClOrdID};
                orig_cl_ord_id = val_str;
                seen_orig_cl_ord_id = true;
                break;

            case kTagSymbol:
                if (seen_symbol) return {ParseError::InvalidFieldValue, kTagSymbol};
                symbol = val_str;
                seen_symbol = true;
                break;

            case kTagSide: {
                if (side.has_value()) return {ParseError::InvalidFieldValue, kTagSide};
                if (val_str.size() != 1 || (val_str[0] != '1' && val_str[0] != '2')) {
                    return {ParseError::InvalidFieldValue, kTagSide};
                }
                side = static_cast<Side>(val_str[0]);
                break;
            }
            case kTagOrderQty: {
                if (order_qty.has_value()) return {ParseError::InvalidFieldValue, kTagOrderQty};
                const auto qty = parse_positive_int64(val_str);
                if (!qty.has_value()) return {ParseError::InvalidNumberFormat, kTagOrderQty};
                order_qty = *qty;
                break;
            }
            case kTagOrdType: {
                if (ord_type.has_value()) return {ParseError::InvalidFieldValue, kTagOrdType};
                if (val_str.size() != 1 || (val_str[0] != '1' && val_str[0] != '2')) {
                    return {ParseError::InvalidFieldValue, kTagOrdType};
                }
                ord_type = static_cast<OrdType>(val_str[0]);
                break;
            }
            case kTagPrice: {
                if (price.has_value()) return {ParseError::InvalidFieldValue, kTagPrice};
                const auto px = parse_price(val_str);
                if (!px.has_value()) return {ParseError::InvalidNumberFormat, kTagPrice};
                price = *px;
                break;
            }
            case kTagTimeInForce: {
                if (seen_tif) return {ParseError::InvalidFieldValue, kTagTimeInForce};
                if (val_str.size() != 1 ||
                    (val_str[0] != '0' && val_str[0] != '1' && val_str[0] != '3' && val_str[0] != '4')) {
                    return {ParseError::InvalidFieldValue, kTagTimeInForce};
                }
                tif = static_cast<TimeInForce>(val_str[0]);
                seen_tif = true;
                break;
            }
            default:
                // unknown fix tags being skipped
                break;
        }
    }

    if (msg_type_char == '\0') {
        return {ParseError::InvalidHeader, kTagMsgType};
    }

    if (msg_type_char == 'D') {
        if (!seen_cl_ord_id) return {ParseError::MissingRequiredTag, kTagClOrdID};
        if (!seen_symbol) return {ParseError::MissingRequiredTag, kTagSymbol};
        if (!side.has_value()) return {ParseError::MissingRequiredTag, kTagSide};
        if (!order_qty.has_value()) return {ParseError::MissingRequiredTag, kTagOrderQty};
        if (!ord_type.has_value()) return {ParseError::MissingRequiredTag, kTagOrdType};

        if (*ord_type == OrdType::Limit && !price.has_value()) {
            return {ParseError::MissingRequiredTag, kTagPrice};
        }
        if (*ord_type == OrdType::Market && price.has_value()) {
            return {ParseError::InvalidFieldValue, kTagPrice};
        }

        NewOrderSingle order{};
        order.cl_ord_id = cl_ord_id;
        order.symbol = symbol;
        order.side = *side;
        order.order_qty = *order_qty;
        order.ord_type = *ord_type;
        order.price = (*ord_type == OrdType::Limit) ? *price : 0;
        order.tif = tif;
        msg.body = order;
    } else if (msg_type_char == 'F') {
        if (!seen_orig_cl_ord_id) return {ParseError::MissingRequiredTag, kTagOrigClOrdID};
        if (!seen_cl_ord_id) return {ParseError::MissingRequiredTag, kTagClOrdID};
        if (!seen_symbol) return {ParseError::MissingRequiredTag, kTagSymbol};
        if (!side.has_value()) return {ParseError::MissingRequiredTag, kTagSide};

        OrderCancelRequest cancel{};
        cancel.orig_cl_ord_id = orig_cl_ord_id;
        cancel.cl_ord_id = cl_ord_id;
        cancel.symbol = symbol;
        cancel.side = *side;
        msg.body = cancel;
    } else if (msg_type_char == 'G') {
        if (!seen_orig_cl_ord_id) return {ParseError::MissingRequiredTag, kTagOrigClOrdID};
        if (!seen_cl_ord_id) return {ParseError::MissingRequiredTag, kTagClOrdID};
        if (!seen_symbol) return {ParseError::MissingRequiredTag, kTagSymbol};
        if (!side.has_value()) return {ParseError::MissingRequiredTag, kTagSide};
        if (!order_qty.has_value()) return {ParseError::MissingRequiredTag, kTagOrderQty};
        if (!ord_type.has_value()) return {ParseError::MissingRequiredTag, kTagOrdType};

        if (*ord_type == OrdType::Limit && !price.has_value()) {
            return {ParseError::MissingRequiredTag, kTagPrice};
        }
        if (*ord_type == OrdType::Market && price.has_value()) {
            return {ParseError::InvalidFieldValue, kTagPrice};
        }

        OrderCancelReplaceRequest replace{};
        replace.orig_cl_ord_id = orig_cl_ord_id;
        replace.cl_ord_id = cl_ord_id;
        replace.symbol = symbol;
        replace.side = *side;
        replace.order_qty = *order_qty;
        replace.ord_type = *ord_type;
        replace.price = (*ord_type == OrdType::Limit) ? *price : 0;
        msg.body = replace;
    }

    return {ParseError::None, 0U};
}

} // namespace

std::optional<int64_t> parse_price(std::string_view raw) noexcept {
    if (raw.empty()) {
        return std::nullopt;
    }

    int64_t integer_part = 0;
    size_t i = 0;
    const size_t n = raw.size();

    while (i < n && raw[i] != '.') {
        const char c = raw[i];
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const int digit = c - '0';
        if (integer_part > (std::numeric_limits<int64_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        integer_part = integer_part * 10 + digit;
        ++i;
    }

    if (i == 0) {
        return std::nullopt;
    }

    if (integer_part > std::numeric_limits<int64_t>::max() / kPriceScale) {
        return std::nullopt;
    }
    int64_t scaled_price = integer_part * kPriceScale;

    if (i < n) {
        ++i; // '.' atla
        if (i == n) {
            return std::nullopt;
        }

        int64_t multiplier = kPriceScale / 10;
        int decimal_digits = 0;

        while (i < n) {
            const char c = raw[i];
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            if (decimal_digits >= 4) {
                return std::nullopt;
            }
            const int64_t digit = c - '0';
            const int64_t term = digit * multiplier;

            if (scaled_price > std::numeric_limits<int64_t>::max() - term) {
                return std::nullopt;
            }
            scaled_price += term;
            multiplier /= 10;
            ++decimal_digits;
            ++i;
        }
    }

    if (scaled_price <= 0) {
        return std::nullopt;
    }

    return scaled_price;
}

ParseResult parse_fix_message(std::string_view raw_msg) noexcept {
    if (raw_msg.empty()) {
        return ParseResult{.error = ParseError::TruncatedBuffer};
    }

    if (raw_msg.size() < kExpectedBeginString.size()) {
        if (kExpectedBeginString.starts_with(raw_msg)) {
            return ParseResult{.error = ParseError::TruncatedBuffer};
        }
        return ParseResult{.error = ParseError::InvalidHeader, .error_tag = kTagBeginString};
    }

    if (!raw_msg.starts_with(kExpectedBeginString)) {
        return ParseResult{.error = ParseError::InvalidHeader, .error_tag = kTagBeginString};
    }

    const size_t pos = kExpectedBeginString.size();

    if (pos + kBodyLengthPrefixLen > raw_msg.size()) {
        return ParseResult{.error = ParseError::TruncatedBuffer};
    }
    if (raw_msg.substr(pos, kBodyLengthPrefixLen) != kBodyLengthPrefix) {
        return ParseResult{.error = ParseError::InvalidHeader, .error_tag = kTagBodyLength};
    }

    const size_t body_len_val_start = pos + kBodyLengthPrefixLen;
    const size_t body_len_soh = raw_msg.find(kSoh, body_len_val_start);
    if (body_len_soh == std::string_view::npos) {
        const std::string_view partial = raw_msg.substr(body_len_val_start);
        for (char c : partial) {
            if (c < '0' || c > '9') {
                return ParseResult{.error = ParseError::InvalidHeader, .error_tag = kTagBodyLength};
            }
        }
        return ParseResult{.error = ParseError::TruncatedBuffer};
    }

    const std::string_view body_len_str = raw_msg.substr(body_len_val_start, body_len_soh - body_len_val_start);
    const auto body_length_opt = parse_positive_uint32(body_len_str);
    if (!body_length_opt.has_value()) {
        return ParseResult{.error = ParseError::InvalidHeader, .error_tag = kTagBodyLength};
    }

    const uint32_t body_length = *body_length_opt;
    const size_t body_start = body_len_soh + 1;
    const size_t expected_trailer_start = body_start + static_cast<size_t>(body_length);
    const size_t expected_total_size = expected_trailer_start + kTrailerSize;

    if (raw_msg.size() < expected_total_size) {
        return ParseResult{.error = ParseError::TruncatedBuffer};
    }

    const std::string_view trailer_view = raw_msg.substr(expected_trailer_start, kTrailerSize);
    if (trailer_view.substr(0, kChecksumPrefixLen) != kChecksumPrefix || trailer_view[kTrailerSohOffset] != kSoh) {
        return ParseResult{.error = ParseError::BodyLengthMismatch, .error_tag = kTagBodyLength};
    }

    const auto expected_checksum_opt = parse_checksum_value(trailer_view.substr(kChecksumPrefixLen, kChecksumDigitsLen));
    if (!expected_checksum_opt.has_value()) {
        return ParseResult{.error = ParseError::ChecksumMismatch, .error_tag = kTagChecksum};
    }

    const std::string_view checksummed_region = raw_msg.substr(0, expected_trailer_start);
    uint32_t byte_sum = 0;
    for (unsigned char c : checksummed_region) {
        byte_sum += c;
    }
    const auto calculated_checksum = static_cast<uint8_t>(byte_sum % 256U);

    if (calculated_checksum != *expected_checksum_opt) {
        return ParseResult{.error = ParseError::ChecksumMismatch, .error_tag = kTagChecksum};
    }

    ParsedMessage msg{};
    msg.header.begin_string = raw_msg.substr(kBeginStringTagPrefixLen, kBeginStringValueLen);
    msg.header.body_length = body_length;
    msg.trailer.checksum = calculated_checksum;

    const std::string_view body_view = raw_msg.substr(body_start, static_cast<size_t>(body_length));
    const auto [body_err, err_tag] = parse_body_fields(body_view, msg);
    if (body_err != ParseError::None) {
        return ParseResult{.error = body_err, .consumed = 0, .error_tag = err_tag};
    }

    return ParseResult{
        .message = msg,
        .error = ParseError::None,
        .consumed = expected_total_size,
        .error_tag = 0
    };
}

} // namespace fastlob