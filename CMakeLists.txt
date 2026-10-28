# SPDX-License-Identifier: MIT
#
# Standalone POSIX build (Linux, QNX, ...). Zephyr builds use zephyr/CMakeLists.txt.
#
#   cmake -B build && cmake --build build
#   ./build/orchard_demo examples/posix/tree.json
#   ./build/orchard_demo --code          # same tree, built in C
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
endif()
