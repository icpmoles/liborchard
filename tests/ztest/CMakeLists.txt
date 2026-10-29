# SPDX-License-Identifier: MIT
#
# Ztest suite: the Zephyr port and the runtime on the Zephyr kernel. Run with
# twister on native_sim, see docker/tests/run-tests.sh.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(orchard_ztest)

set(ORCHARD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)

target_sources(app PRIVATE src/main.c src/cpp_api.cpp ${ORCHARD_DIR}/examples/common/example_tree.c)
target_include_directories(app PRIVATE ${ORCHARD_DIR}/examples/common)

# The example tree, compiled into the image as in examples/zephyr
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
generate_inc_file_for_target(app ${ORCHARD_DIR}/examples/zephyr/tree.json ${gen_dir}/tree.json.inc)
