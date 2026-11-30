# SPDX-License-Identifier: MIT
#
# GoogleTest suite for the core, the loader, the builder, reporting, the
# POSIX port and the C++ interface (orchard.hpp). Enabled with -DORCHARD_BUILD_TESTS=ON from the top-level build.

# A GoogleTest source tree instead of the installed libraries, for builds they
# do not fit, such as -m32 (/usr/src/googletest on Debian and Ubuntu)
set(ORCHARD_GTEST_SOURCE_DIR "" CACHE PATH "Build GoogleTest from this source tree")
if(ORCHARD_GTEST_SOURCE_DIR)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  add_subdirectory(${ORCHARD_GTEST_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
else()
  find_package(GTest REQUIRED)
endif()
include(GoogleTest)

add_executable(orchard_gtest
  fixture.cpp
  test_build.cpp
  test_cbor.cpp
  test_cpp_api.cpp
  test_math.cpp
  test_json.cpp
  test_learning.cpp
  test_nodes.cpp
  test_params.cpp
  test_port_posix.cpp
  test_worker.cpp
  test_report.cpp
  test_wasm_leaf.cpp
  # platform-neutral part of the WebAssembly leaves (the rest needs WAMR and Zephyr)
  ${PROJECT_SOURCE_DIR}/src/orchard_wasm_catalog.c
  ${PROJECT_SOURCE_DIR}/examples/common/example_tree.c
)
# C++17 for orchard::leaf<&T::fn>; the C++ example checks orchard.hpp with C++14
target_compile_features(orchard_gtest PRIVATE cxx_std_17)
target_include_directories(orchard_gtest PRIVATE ${PROJECT_SOURCE_DIR}/examples/common)
target_compile_definitions(orchard_gtest PRIVATE ORCHARD_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_options(orchard_gtest PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(orchard_gtest PRIVATE orchard GTest::gtest_main)

gtest_discover_tests(orchard_gtest)
