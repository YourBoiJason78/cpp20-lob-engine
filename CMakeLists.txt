cmake_minimum_required(VERSION 3.20)
project(cpp20_lob_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-O3 -march=native -Wall -Wextra -Werror)

include(FetchContent)

FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
)
FetchContent_Declare(
  googlebenchmark
  URL https://github.com/google/benchmark/archive/refs/tags/v1.9.1.zip
)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest googlebenchmark)

include_directories(include)

enable_testing()

add_executable(test_spsc tests/test_spsc.cpp)
target_link_libraries(test_spsc PRIVATE GTest::gtest_main pthread)
add_test(NAME SPSCQueueTests COMMAND test_spsc)

add_executable(bench_spsc benchmarks/bench_spsc.cpp)
target_link_libraries(bench_spsc PRIVATE benchmark::benchmark pthread)

add_executable(test_pool tests/test_pool.cpp)
target_link_libraries(test_pool PRIVATE GTest::gtest_main)
add_test(NAME ObjectPoolTests COMMAND test_pool)

add_executable(bench_pool benchmarks/bench_pool.cpp)
target_link_libraries(bench_pool PRIVATE benchmark::benchmark)

add_executable(test_lob tests/test_lob.cpp)
target_link_libraries(test_lob PRIVATE GTest::gtest_main)
add_test(NAME LimitOrderBookTests COMMAND test_lob)

add_executable(bench_lob benchmarks/bench_lob.cpp)
target_link_libraries(bench_lob PRIVATE benchmark::benchmark)

add_executable(test_pipeline tests/test_pipeline.cpp)
target_link_libraries(test_pipeline PRIVATE GTest::gtest_main pthread)
add_test(NAME EndToEndPipelineTests COMMAND test_pipeline)

add_executable(lob_engine src/main.cpp)
target_link_libraries(lob_engine PRIVATE pthread)

add_executable(test_udp_network tests/test_udp_network.cpp)
target_link_libraries(test_udp_network PRIVATE GTest::gtest_main pthread)
add_test(NAME UdpNetworkPipelineTests COMMAND test_udp_network)

add_executable(test_risk_gateway tests/test_risk_gateway.cpp)
target_link_libraries(test_risk_gateway PRIVATE GTest::gtest_main)
add_test(NAME RiskGatewayTests COMMAND test_risk_gateway)

add_executable(feed_publisher src/feed_publisher.cpp)

add_executable(live_gateway src/live_gateway.cpp)
target_link_libraries(live_gateway PRIVATE pthread)
