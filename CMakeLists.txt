cmake_minimum_required(VERSION 3.16)
project(order_matching_pipeline LANGUAGES CXX)

# -Wformat=2 catches CSV format-string/argument mismatches at compile time.
add_compile_options(-Wall -Wextra -Wformat=2)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Sanitizer build options
# Usage:
#   cmake -S . -B build-asan -DENABLE_SANITIZERS=ON
#   cmake -S . -B build-tsan -DENABLE_TSAN=ON
# ASan/UBSan and TSan cannot coexist; build them in separate directories.
# ---------------------------------------------------------------------------
option(ENABLE_SANITIZERS "Build with ASan/UBSan" OFF)
option(ENABLE_TSAN "Build with ThreadSanitizer" OFF)

if(ENABLE_SANITIZERS AND ENABLE_TSAN)
    message(FATAL_ERROR "ASan/UBSan and ThreadSanitizer must be built separately.")
endif()

if(ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -g -O0)
    add_link_options(-fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g -O1)
    add_link_options(-fsanitize=thread)
endif()

# Benchmarks are meaningless unoptimized: default to Release unless a sanitizer
# build was requested.
if(NOT CMAKE_BUILD_TYPE AND NOT ENABLE_SANITIZERS AND NOT ENABLE_TSAN)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)
enable_testing()

# Executables, tests, and benchmarks are added as their source files land.

add_executable(wire_test tests/test_wire.cpp)
target_include_directories(wire_test PRIVATE include)
add_test(NAME wire_test COMMAND wire_test)

add_executable(order_book_test
    tests/test_order_book.cpp
    src/order_book.cpp
)
target_include_directories(order_book_test PRIVATE include)
add_test(NAME order_book_test COMMAND order_book_test)

add_executable(matching_engine_test
    tests/test_matching_engine.cpp
    src/order_book.cpp
)
target_include_directories(matching_engine_test PRIVATE include)
add_test(NAME matching_engine_test COMMAND matching_engine_test)

add_executable(ring_buffer_test
    tests/test_ring_buffer.cpp
    src/ring_buffer.cpp
)
target_include_directories(ring_buffer_test PRIVATE include)
target_link_libraries(ring_buffer_test PRIVATE Threads::Threads)
add_test(NAME ring_buffer_test COMMAND ring_buffer_test)

add_executable(matching_engine
    src/main.cpp
    src/order_book.cpp
    src/ring_buffer.cpp
    src/network_epoll.cpp
)
target_include_directories(matching_engine PRIVATE include)
target_link_libraries(matching_engine PRIVATE Threads::Threads)

add_executable(load_client tools/load_client.cpp)
target_include_directories(load_client PRIVATE include)
target_link_libraries(load_client PRIVATE Threads::Threads)

add_executable(workload_client tools/workload_client.cpp)
target_include_directories(workload_client PRIVATE include)
target_link_libraries(workload_client PRIVATE Threads::Threads)

add_executable(bench_order_book
    bench/bench_order_book.cpp
    src/order_book.cpp
)
target_include_directories(bench_order_book PRIVATE include)

add_executable(bench_pipeline
    bench/bench_pipeline.cpp
    src/order_book.cpp
    src/ring_buffer.cpp
)
target_include_directories(bench_pipeline PRIVATE include)
target_link_libraries(bench_pipeline PRIVATE Threads::Threads)

add_executable(bench_allocator bench/bench_allocator.cpp)
target_include_directories(bench_allocator PRIVATE include)
target_link_libraries(bench_allocator PRIVATE Threads::Threads)

add_executable(bench_false_sharing bench/bench_false_sharing.cpp)
target_include_directories(bench_false_sharing PRIVATE include)
target_link_libraries(bench_false_sharing PRIVATE Threads::Threads)

add_executable(slab_allocator_test tests/test_slab_allocator.cpp)
target_include_directories(slab_allocator_test PRIVATE include)
add_test(NAME slab_allocator_test COMMAND slab_allocator_test)

add_executable(order_book_fast_test
    tests/test_order_book_fast.cpp
    src/order_book.cpp
)
target_include_directories(order_book_fast_test PRIVATE include)
add_test(NAME order_book_fast_test COMMAND order_book_fast_test)

add_executable(spsc_ring_buffer_test tests/test_spsc_ring_buffer.cpp)
target_include_directories(spsc_ring_buffer_test PRIVATE include)
target_link_libraries(spsc_ring_buffer_test PRIVATE Threads::Threads)
add_test(NAME spsc_ring_buffer_test COMMAND spsc_ring_buffer_test)
