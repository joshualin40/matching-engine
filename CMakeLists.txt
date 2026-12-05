cmake_minimum_required(VERSION 3.28)

project(MatchingEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(benchmark REQUIRED)

# GoogleTest (vendored in external/googletest)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
add_subdirectory(external/googletest EXCLUDE_FROM_ALL)

enable_testing()
include(GoogleTest)

add_executable(tests 
    src/test_orderbook.cpp
    src/test_pricelevel.cpp
    src/test_memorypool.cpp
)
target_include_directories(tests PRIVATE include)
target_link_libraries(tests PRIVATE GTest::gtest_main)
gtest_discover_tests(tests)

add_executable(bench src/benchmark.cpp)
target_include_directories(bench PRIVATE include)
target_link_libraries(bench PRIVATE benchmark::benchmark)
