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
# QNX: configure with the SDP toolchain, e.g.
#   cmake -B build-qnx -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_C_COMPILER=qcc \
#         -DCMAKE_C_COMPILER_TARGET=gcc_ntoaarch64le

cmake_minimum_required(VERSION 3.16)
project(orchard C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(orchard STATIC
  src/orchard.c
  src/orchard_build.c
  src/orchard_json.c
  src/orchard_report.c
  src/port_common.c
  src/port_posix.c
)
target_include_directories(orchard PUBLIC include)
target_compile_options(orchard PRIVATE -Wall -Wextra -Wpedantic)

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

option(ORCHARD_BUILD_TESTS "Build the GoogleTest suite (needs a C++ compiler and GoogleTest)" OFF)
if(ORCHARD_BUILD_TESTS)
  enable_language(CXX)
  enable_testing()
  add_subdirectory(tests/gtest)
  add_subdirectory(tests/compile_fail)
endif()
