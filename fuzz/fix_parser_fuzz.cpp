#include "fastlob/fix_parser.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <variant>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);

    // force price parser directly
    (void)fastlob::parse_price(input);

    // force fix message parser
    const auto res = fastlob::parse_fix_message(input);

    // if message is valid, to validate that all sting_view's are pointing to a valid memory
    // touch every field
    if (res.ok()) {
        volatile size_t sink = 0;
        sink += res.message.header.begin_string.size();
        sink += res.message.header.sender_comp_id.size();
        sink += res.message.header.target_comp_id.size();
        sink += res.message.header.sending_time.size();

        std::visit([&sink](const auto& body) {
            sink += body.cl_ord_id.size();
            sink += body.symbol.size();
        }, res.message.body);
    }

    return 0;
}