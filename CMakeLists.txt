cmake_minimum_required(VERSION 3.28)

project(hft-execution-engine
    VERSION 2.0.0
    DESCRIPTION "Ultra-low latency high-frequency trading execution engine"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_DPDK "Enable DPDK for kernel bypass networking" ON)
option(ENABLE_AVX512 "Enable AVX-512 SIMD optimizations" ON)
option(ENABLE_HUGE_PAGES "Enable huge pages for memory allocation" ON)
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(BUILD_TESTS "Build unit tests" ON)
option(BUILD_BENCHMARKS "Build performance benchmarks" ON)
option(BUILD_PYTHON_BINDINGS "Build Python bindings" ON)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wpedantic -Werror")
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG -march=native -mtune=native -flto")
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0 -fno-omit-frame-pointer")

if(ENABLE_AVX512)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mavx512f -mavx512dq -mavx512bw -mavx512vl")
endif()

if(ENABLE_ASAN)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address")
endif()

if(ENABLE_TSAN)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=thread")
endif()

if(ENABLE_UBSAN)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=undefined")
endif()

find_package(Threads REQUIRED)

if(ENABLE_DPDK)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DPDK REQUIRED libdpdk)
    add_definitions(-DHFT_DPDK_ENABLED)
endif()

include_directories(${CMAKE_SOURCE_DIR}/include)

set(CORE_SOURCES
    src/core/engine.cpp
    src/core/order_book.cpp
    src/core/event_loop.cpp
    src/core/memory_pool.cpp
)

set(NETWORK_SOURCES
    src/network/itch_handler.cpp
    src/network/fix_handler.cpp
    src/network/tcp_client.cpp
)

set(STRATEGY_SOURCES
    src/strategy/strategy_base.cpp
    src/strategy/market_making.cpp
    src/strategy/momentum.cpp
    src/strategy/stat_arb.cpp
)

set(RISK_SOURCES
    src/risk/risk_manager.cpp
    src/risk/var_calculator.cpp
    src/risk/greeks.cpp
)

set(UTILS_SOURCES
    src/utils/config_parser.cpp
    src/utils/logger.cpp
    src/utils/metrics.cpp
)

if(ENABLE_DPDK)
    list(APPEND NETWORK_SOURCES src/network/dpdk_handler.cpp)
endif()

add_library(hft_core STATIC
    ${CORE_SOURCES}
    ${NETWORK_SOURCES}
    ${STRATEGY_SOURCES}
    ${RISK_SOURCES}
    ${UTILS_SOURCES}
)

target_link_libraries(hft_core PUBLIC
    Threads::Threads
    ${CMAKE_DL_LIBS}
)

if(ENABLE_DPDK)
    target_include_directories(hft_core PUBLIC ${DPDK_INCLUDE_DIRS})
    target_link_libraries(hft_core PUBLIC ${DPDK_LIBRARIES})
endif()

add_executable(hft_engine src/main.cpp)
target_link_libraries(hft_engine PRIVATE hft_core)

if(BUILD_TESTS)
    enable_testing()
    find_package(GTest REQUIRED)

    add_executable(test_order_book tests/test_order_book.cpp)
    target_link_libraries(test_order_book PRIVATE hft_core GTest::gtest GTest::gtest_main)
    add_test(NAME test_order_book COMMAND test_order_book)

    add_executable(test_spsc_queue tests/test_spsc_queue.cpp)
    target_link_libraries(test_spsc_queue PRIVATE hft_core GTest::gtest GTest::gtest_main)
    add_test(NAME test_spsc_queue COMMAND test_spsc_queue)

    add_executable(test_risk_manager tests/test_risk_manager.cpp)
    target_link_libraries(test_risk_manager PRIVATE hft_core GTest::gtest GTest::gtest_main)
    add_test(NAME test_risk_manager COMMAND test_risk_manager)
endif()

if(BUILD_BENCHMARKS)
    find_package(benchmark REQUIRED)

    add_executable(latency_benchmark benchmarks/latency_benchmark.cpp)
    target_link_libraries(latency_benchmark PRIVATE hft_core benchmark::benchmark)

    add_executable(throughput_benchmark benchmarks/throughput_benchmark.cpp)
    target_link_libraries(throughput_benchmark PRIVATE hft_core benchmark::benchmark)

    add_executable(order_book_benchmark benchmarks/order_book_benchmark.cpp)
    target_link_libraries(order_book_benchmark PRIVATE hft_core benchmark::benchmark)
endif()

if(BUILD_PYTHON_BINDINGS)
    find_package(Python3 COMPONENTS Interpreter Development REQUIRED)
    find_package(pybind11 CONFIG REQUIRED)

    pybind11_add_module(hft_engine_py python/bindings.cpp)
    target_link_libraries(hft_engine_py PRIVATE hft_core)

    install(TARGETS hft_engine_py DESTINATION ${Python3_SITELIB}/hft_engine)
endif()

install(TARGETS hft_engine hft_core
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY config/ DESTINATION etc/hft)
