cmake_minimum_required(VERSION 3.15)
project(options_pricer CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(BUILD_TESTS "Build unit tests" ON)

add_compile_options(-Wall -Wextra)

find_package(Threads REQUIRED)

add_library(options_pricer STATIC
    src/normal_dist.cpp
    src/black_scholes.cpp
    src/monte_carlo.cpp
    src/binomial_tree.cpp
    src/fd_pricer.cpp
)
target_include_directories(options_pricer PUBLIC include)
target_link_libraries(options_pricer PUBLIC Threads::Threads)

add_executable(validation_harness app/main.cpp)
target_link_libraries(validation_harness PRIVATE options_pricer)

add_executable(benchmark_mc app/benchmark_mc.cpp)
target_link_libraries(benchmark_mc PRIVATE options_pricer)

if(BUILD_TESTS)
    enable_testing()

    add_executable(test_black_scholes tests/test_black_scholes.cpp)
    target_link_libraries(test_black_scholes PRIVATE options_pricer)
    add_test(NAME test_black_scholes COMMAND test_black_scholes)

    add_executable(test_binomial_tree tests/test_binomial_tree.cpp)
    target_link_libraries(test_binomial_tree PRIVATE options_pricer)
    add_test(NAME test_binomial_tree COMMAND test_binomial_tree)

    add_executable(test_monte_carlo tests/test_monte_carlo.cpp)
    target_link_libraries(test_monte_carlo PRIVATE options_pricer)
    add_test(NAME test_monte_carlo COMMAND test_monte_carlo)

    add_executable(test_parity tests/test_parity.cpp)
    target_link_libraries(test_parity PRIVATE options_pricer)
    add_test(NAME test_parity COMMAND test_parity)

    add_executable(test_fd_pricer tests/test_fd_pricer.cpp)
    target_link_libraries(test_fd_pricer PRIVATE options_pricer)
    add_test(NAME test_fd_pricer COMMAND test_fd_pricer)
endif()

# mm: event-driven market-making backtester. Independent of options_pricer
# (a different domain -- market microstructure, not derivatives pricing),
# but built and tested the same way: one static library, one executable
# per test registered with ctest.
add_library(mm_lib STATIC
    mm/src/replay.cpp
    mm/src/fill_model.cpp
    mm/src/quoter.cpp
    mm/src/metrics.cpp
)
target_include_directories(mm_lib PUBLIC mm/include)

add_executable(mm_backtester mm/src/main.cpp)
target_link_libraries(mm_backtester PRIVATE mm_lib)

if(BUILD_TESTS)
    add_executable(mm_test_replay mm/tests/test_replay.cpp)
    target_include_directories(mm_test_replay PRIVATE tests)
    target_link_libraries(mm_test_replay PRIVATE mm_lib)
    add_test(NAME mm_test_replay COMMAND mm_test_replay)

    add_executable(mm_test_fills mm/tests/test_fills.cpp)
    target_include_directories(mm_test_fills PRIVATE tests)
    target_link_libraries(mm_test_fills PRIVATE mm_lib)
    add_test(NAME mm_test_fills COMMAND mm_test_fills)

    add_executable(mm_test_quoter mm/tests/test_quoter.cpp)
    target_include_directories(mm_test_quoter PRIVATE tests)
    target_link_libraries(mm_test_quoter PRIVATE mm_lib)
    add_test(NAME mm_test_quoter COMMAND mm_test_quoter)

    add_executable(mm_test_invariants mm/tests/test_invariants.cpp)
    target_include_directories(mm_test_invariants PRIVATE tests)
    target_link_libraries(mm_test_invariants PRIVATE mm_lib)
    add_test(NAME mm_test_invariants COMMAND mm_test_invariants
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()
