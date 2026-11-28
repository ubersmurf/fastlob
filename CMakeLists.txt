cmake_minimum_required(VERSION 3.20)
if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
project(fastlob LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(FASTLOB_SANITIZE "Enable ASan + UBSan" OFF)
option(FASTLOB_BUILD_TESTS "Build tests" ON)

add_library(fastlob_flags INTERFACE)
target_compile_options(fastlob_flags INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
if (FASTLOB_SANITIZE)
    target_compile_options(fastlob_flags INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(fastlob_flags INTERFACE -fsanitize=address,undefined)
endif()

add_library(fastlob src/fix_parser.cpp src/order_book.cpp)
target_include_directories(fastlob PUBLIC include)
target_link_libraries(fastlob PUBLIC fastlob_flags)

if (FASTLOB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

option(FASTLOB_BUILD_FUZZER "Build libFuzzer target (requires Clang)" OFF)

if (FASTLOB_BUILD_FUZZER)
    target_compile_options(fastlob PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
    target_link_options(fastlob PUBLIC -fsanitize=address,undefined)

    add_executable(fix_parser_fuzz fuzz/fix_parser_fuzz.cpp)
    target_compile_options(fix_parser_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(fix_parser_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_libraries(fix_parser_fuzz PRIVATE fastlob)
endif()