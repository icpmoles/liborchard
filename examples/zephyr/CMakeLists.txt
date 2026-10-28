# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(orchard_zephyr_example)

target_sources(app PRIVATE src/main.c)

if(CONFIG_EXAMPLE_TREE_CODE)
  # The same tree, built in C
  target_sources(app PRIVATE ../common/example_tree.c)
  target_include_directories(app PRIVATE ../common)
else()
  # Bake tree.json into the image as a byte array, included by main.c
  set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
  generate_inc_file_for_target(app ${CMAKE_CURRENT_SOURCE_DIR}/tree.json ${gen_dir}/tree.json.inc)
endif()
