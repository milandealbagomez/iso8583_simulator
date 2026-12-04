cmake_minimum_required(VERSION 3.16)
project(iso8583_day03_gateway LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
find_package(SQLite3 REQUIRED)


add_library(iso8583_parser STATIC src/iso8583_parser.cpp)
target_compile_features(iso8583_parser PUBLIC cxx_std_17)
target_compile_options(iso8583_parser PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
target_include_directories(iso8583_parser PUBLIC include)

add_executable(gateway
    src/main.cpp
    src/gateway.cpp
    src/session.cpp
    src/logger.cpp
    src/database.cpp
)

target_compile_features(gateway PRIVATE cxx_std_17)
target_compile_options(gateway PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
target_include_directories(gateway PRIVATE include)
target_link_libraries(gateway PRIVATE Threads::Threads Boost::system SQLite::SQLite3)

# The gateway remains the working Day 2 reference. The new parser is a
# separate component until the student completes Task 5 integration.
target_link_libraries(gateway PRIVATE iso8583_parser)

include(CTest)
if(BUILD_TESTING)
    add_executable(parser_tests tests/parser_tests.cpp)
    target_compile_features(parser_tests PRIVATE cxx_std_17)
    target_compile_options(parser_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    target_link_libraries(parser_tests PRIVATE iso8583_parser)
    foreach(name fixed llvar lllvar bitmap message)
        add_test(NAME parser_${name} COMMAND parser_tests ${name})
    endforeach()
endif()
