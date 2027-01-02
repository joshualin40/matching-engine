cmake_minimum_required(VERSION 3.28)

project(MatchingEngine LANGUAGES CXX)

# SETTINGS
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# BUILD FLAGS
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)
if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g)
    add_link_options(-fsanitize=thread)
endif()

# DEPENDENCIES 
include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.16.0
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

FetchContent_Declare(
    googlebenchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.9.5
    EXCLUDE_FROM_ALL
)

set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googlebenchmark)

# TEST BUILD
add_executable(tests 
    tests/test_orderbook.cpp
    tests/test_pricelevel.cpp
    tests/test_memorypool.cpp
    tests/test_queue.cpp
)
target_include_directories(tests PRIVATE include)
target_link_libraries(tests PRIVATE GTest::gtest_main)
gtest_discover_tests(tests)

# ORDERBOOK BENCHMARK BUILD
add_executable(bench 
    src/benchmark.cpp
)
target_include_directories(bench PRIVATE include)
target_link_libraries(bench PRIVATE benchmark::benchmark)

# QUEUE BENCHMARK BUILD
add_executable(bench_queue
    src/benchmark_queue.cpp
)
target_include_directories(bench_queue PRIVATE include)
target_link_libraries(bench_queue PRIVATE benchmark::benchmark)

# PIPELINE BUILD
add_executable(pipeline 
    src/pipeline.cpp
)
target_include_directories(pipeline PRIVATE include)
