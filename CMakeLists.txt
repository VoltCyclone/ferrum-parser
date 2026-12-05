cmake_minimum_required(VERSION 3.13)
project(ferrum_parser C)

# Static library usable from host apps (hurra-app) and pico-sdk builds alike:
#   add_subdirectory(third_party/ferrum-parser)
#   target_link_libraries(my_target PRIVATE ferrum_parser)
add_library(ferrum_parser STATIC ferrum_parse.c)
target_include_directories(ferrum_parser PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(ferrum_parser PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)

if(CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
    enable_testing()
    add_executable(ferrum_parse_test test/ferrum_parse_test.c)
    target_link_libraries(ferrum_parse_test PRIVATE ferrum_parser)
    add_test(NAME ferrum_parse_test COMMAND ferrum_parse_test)
endif()
