# SPDX-License-Identifier: MIT
#
# Standalone POSIX build (Linux, QNX, ...). Zephyr builds use zephyr/CMakeLists.txt.
#
#   cmake -B build && cmake --build build
#   ./build/orchard_demo examples/posix/tree.json
#   ./build/orchard_demo --code          # same tree, built in C
#   ./build/orchard_cpp_demo             # C++ example, if a C++ compiler is found
#   ctest --test-dir build               # runs the C++ example
#
# Tests (needs GoogleTest, e.g. libgtest-dev; docker/tests runs them with Ztest):
#   cmake -B build -DORCHARD_BUILD_TESTS=ON && cmake --build build
#   ctest --test-dir build --output-on-failure
#
# Clock width: -DORCHARD_TIME_64BIT=ON/OFF (default: ON on 64-bit targets).
# Optional features, all ON by default: -DORCHARD_BLACKBOARD=OFF,
# -DORCHARD_DEMAND=OFF, -DORCHARD_JSON_SUBTREES=OFF, -DORCHARD_MATH=OFF, -DORCHARD_PVEC=OFF,
# -DORCHARD_TRACE=OFF, -DORCHARD_STATS=OFF (see orchard.h).
#
# QNX: configure with the SDP toolchain, e.g.
#   cmake -B build-qnx -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_C_COMPILER=qcc \
#         -DCMAKE_C_COMPILER_TARGET=gcc_ntoaarch64le
#
# WASI (preview 1, one thread, see src/port_wasi.c): with wasi-sdk,
#   cmake -B build-wasi -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK/share/cmake/wasi-sdk.cmake
#   wasmtime --dir examples/posix build-wasi/orchard_demo.wasm examples/posix/tree.json

cmake_minimum_required(VERSION 3.16)
project(liborchard C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(orchard STATIC
  src/orchard.c
  src/orchard_build.c
  src/orchard_cbor.c
  src/orchard_json.c
  src/orchard_report.c
  src/orchard_trace.c
  src/orchard_worker.c
  src/node_types.c
  src/port_common.c
  src/port_posix_io.c
)
target_include_directories(orchard PUBLIC include)
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
  # One thread: no-op locks, threaded leaves refused
  target_sources(orchard PRIVATE src/port_wasi.c)
else()
  # Threaded leaves (orchard_worker.h) use pthreads
  target_sources(orchard PRIVATE src/port_posix.c)
  find_package(Threads REQUIRED)
  target_link_libraries(orchard PUBLIC Threads::Threads)
endif()
target_compile_options(orchard PRIVATE -Wall -Wextra -Wpedantic)

# Width of orchard_time_t, as CONFIG_ORCHARD_TIME_64BIT on Zephyr: 64-bit by
# default on 64-bit targets. PUBLIC, as it changes the layout of the nodes.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(ORCHARD_TIME_64BIT_DEFAULT ON)
else()
  set(ORCHARD_TIME_64BIT_DEFAULT OFF)
endif()
option(ORCHARD_TIME_64BIT "64-bit clock (orchard_time_t), else 32-bit and wrapping every 49.7 days"
       ${ORCHARD_TIME_64BIT_DEFAULT})
if(ORCHARD_TIME_64BIT)
  target_compile_definitions(orchard PUBLIC ORCHARD_TIME_64BIT=1)
else()
  target_compile_definitions(orchard PUBLIC ORCHARD_TIME_64BIT=0)
endif()

# Optional features, as CONFIG_ORCHARD_BLACKBOARD and the others on Zephyr.
# PUBLIC, as they change what the headers declare.
option(ORCHARD_BLACKBOARD "Blackboard: set, check and switch nodes, \"{name}\" values, leaf \"out\"" ON)
option(ORCHARD_DEMAND "Demands: scope and renew nodes (needs ORCHARD_BLACKBOARD)" ON)
option(ORCHARD_JSON_SUBTREES "Subtrees in JSON tree files" ON)
option(ORCHARD_MATH "math and math_condition nodes (needs ORCHARD_BLACKBOARD; links libm)" ON)
option(ORCHARD_MATH_FUNCTIONS "math ops of the float functions: pow, atan2, trigonometry, exp, ln..." ON)
option(ORCHARD_PVEC "Parameter vector: \"$pN\" values tuned apart from the tree" ON)
option(ORCHARD_TRACE "Trace ring of node status changes, stable node IDs" ON)
option(ORCHARD_STATS "Per-node counters: ticks, results, halts, time RUNNING" ON)
if(ORCHARD_DEMAND AND NOT ORCHARD_BLACKBOARD)
  message(FATAL_ERROR "ORCHARD_DEMAND needs ORCHARD_BLACKBOARD")
endif()
# Math lives in the blackboard: without it, math goes too (Kconfig: depends on)
if(ORCHARD_MATH AND NOT ORCHARD_BLACKBOARD)
  message(STATUS "ORCHARD_MATH is off: it needs ORCHARD_BLACKBOARD")
  set(ORCHARD_MATH OFF)
endif()
if(NOT ORCHARD_MATH)
  set(ORCHARD_MATH_FUNCTIONS OFF)
endif()
foreach(feature ORCHARD_BLACKBOARD ORCHARD_DEMAND ORCHARD_JSON_SUBTREES ORCHARD_MATH
        ORCHARD_MATH_FUNCTIONS ORCHARD_PVEC ORCHARD_TRACE ORCHARD_STATS)
  if(${feature})
    target_compile_definitions(orchard PUBLIC ${feature}=1)
  else()
    target_compile_definitions(orchard PUBLIC ${feature}=0)
  endif()
endforeach()
if(ORCHARD_BLACKBOARD)
  target_sources(orchard PRIVATE src/orchard_blackboard.c)
endif()
if(ORCHARD_DEMAND)
  target_sources(orchard PRIVATE src/orchard_demand.c)
endif()
if(ORCHARD_MATH)
  target_sources(orchard PRIVATE src/orchard_math.c)
  # powf() and the others: in libc on some systems, else in libm. Found by linking a
  # real call with the build's own flags (-m32, -Werror: check_library_exists() declares
  # `char powf();`, which Clang refuses there), and libm linked by name so the linker
  # picks the target's (-m32: not the 64-bit one a find_library() would return).
  include(CheckCSourceCompiles)
  set(ORCHARD_LIBM_TEST "#include <math.h>
int main(int argc, char **argv) { (void)argv; return (int)powf((float)argc, 2.5f); }")
  check_c_source_compiles("${ORCHARD_LIBM_TEST}" ORCHARD_MATH_IN_LIBC)
  if(NOT ORCHARD_MATH_IN_LIBC)
    set(CMAKE_REQUIRED_LIBRARIES m)
    check_c_source_compiles("${ORCHARD_LIBM_TEST}" ORCHARD_MATH_IN_LIBM)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(NOT ORCHARD_MATH_IN_LIBM)
      message(FATAL_ERROR "ORCHARD_MATH: powf() is in neither libc nor libm; "
                          "-DORCHARD_MATH=OFF leaves the math nodes out")
    endif()
    target_link_libraries(orchard PUBLIC m)
  endif()
endif()

option(ORCHARD_BUILD_EXAMPLES "Build the POSIX demo" ON)
if(ORCHARD_BUILD_EXAMPLES)
  add_executable(orchard_demo examples/posix/main.c examples/common/example_tree.c)
  target_include_directories(orchard_demo PRIVATE examples/common)
  target_link_libraries(orchard_demo PRIVATE orchard)
  target_compile_options(orchard_demo PRIVATE -Wall -Wextra -Wpedantic)

  # The library stays C: the C++ example is skipped where there is no C++ compiler
  include(CheckLanguage)
  check_language(CXX)
  if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    add_executable(orchard_cpp_demo examples/cpp/main.cpp)
    target_compile_features(orchard_cpp_demo PRIVATE cxx_std_14)
    set_target_properties(orchard_cpp_demo PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(orchard_cpp_demo PRIVATE orchard)
    target_compile_options(orchard_cpp_demo PRIVATE -Wall -Wextra -Wpedantic)

    enable_testing()
    add_test(NAME orchard_cpp_demo
             COMMAND orchard_cpp_demo ${CMAKE_CURRENT_SOURCE_DIR}/examples/posix/tree.json)
    add_test(NAME orchard_cpp_demo_code COMMAND orchard_cpp_demo --code)
  else()
    message(STATUS "No C++ compiler, orchard_cpp_demo is not built")
  endif()
endif()

# libFuzzer target for the JSON loader. The library is instrumented too, so the
# fuzzer sees coverage inside it and the sanitizers check it.
option(ORCHARD_BUILD_FUZZ "Build the JSON loader fuzzer (needs Clang)" OFF)
if(ORCHARD_BUILD_FUZZ)
  set(ORCHARD_FUZZ_FLAGS -fsanitize=fuzzer-no-link,address,undefined
      -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
  target_compile_options(orchard PRIVATE ${ORCHARD_FUZZ_FLAGS})
  add_subdirectory(tests/fuzz)
endif()

option(ORCHARD_BUILD_TESTS "Build the GoogleTest suite (needs a C++ compiler and GoogleTest)" OFF)
if(ORCHARD_BUILD_TESTS)
  enable_language(CXX)
  enable_testing()
  add_subdirectory(tests/gtest)
  add_subdirectory(tests/compile_fail)
endif()
