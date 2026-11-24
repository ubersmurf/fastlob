#pragma once
#include <cstdio>
#include <string>
#include <string_view>

inline std::string make_fix(std::string_view body) {
    std::string msg = "8=FIX.4.2\x01" "9=" + std::to_string(body.size()) + "\x01";
    msg += body;
    unsigned sum = 0;
    for (unsigned char c : msg) sum += c;
    char buf[16];
    std::snprintf(buf, sizeof buf, "10=%03u\x01", sum % 256);
    msg += buf;
    return msg;
}