# SPDX-License-Identifier: MIT
#
# GoogleTest suite for the core, the loader, the builder, reporting, the
# POSIX port and the C++ interface (orchard.hpp). Enabled with -DORCHARD_BUILD_TESTS=ON from the top-level build.

find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(orchard_gtest
  fixture.cpp
  test_build.cpp
  test_cpp_api.cpp
  test_json.cpp
  test_nodes.cpp
  test_port_posix.cpp
  test_report.cpp
  ${PROJECT_SOURCE_DIR}/examples/common/example_tree.c
)
# C++17 for orchard::leaf<&T::fn>; the C++ example checks orchard.hpp with C++14
target_compile_features(orchard_gtest PRIVATE cxx_std_17)
target_include_directories(orchard_gtest PRIVATE ${PROJECT_SOURCE_DIR}/examples/common)
target_compile_definitions(orchard_gtest PRIVATE ORCHARD_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_options(orchard_gtest PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(orchard_gtest PRIVATE orchard GTest::gtest_main)

gtest_discover_tests(orchard_gtest)
