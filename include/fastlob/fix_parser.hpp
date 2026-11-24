#pragma once

#include "fastlob/fix_message.hpp"
#include <string_view>
#include <optional>
#include <cstdint>

namespace fastlob {

    [[nodiscard]] std::optional<int64_t> parse_price(std::string_view raw) noexcept;

    /**
     * @brief Parses a raw FIX 4.2 message with zero-copy semantics.
     *
     * @param raw_msg Raw byte slice read from a socket or ring buffer. If multiple
     *                coalesced messages exist in the buffer, only the first message is
     *                parsed and its total byte length is returned in ParseResult::consumed.
     * @return ParseResult Contains the parsed message, consumed byte count, and any error details.
     *
     * @warning OWNERSHIP & LIFETIME CONTRACT:
     * All std::string_view fields inside the returned ParsedMessage (both header and body)
     * point directly into the memory of @p raw_msg; the parser performs zero string copies
     * or heap allocations. The caller (gateway / network loop) owns the underlying buffer
     * and must guarantee its lifetime outlives ParsedMessage. Accessing ParsedMessage fields
     * after @p raw_msg is freed or overwritten results in Undefined Behavior (UB).
    */
    [[nodiscard]] ParseResult parse_fix_message(std::string_view raw_msg) noexcept;

} // namespace fastlob