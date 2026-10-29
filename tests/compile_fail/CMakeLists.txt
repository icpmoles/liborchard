# SPDX-License-Identifier: MIT
#
# Trees that must not compile: each file holds one mistake that orchard.hpp
# turns into a compile error, and its "// expect:" line the text the error
# must contain. Each file is a ctest test that passes if the compiler output
# matches.

file(GLOB cases ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
foreach(case ${cases})
  get_filename_component(name ${case} NAME_WE)
  file(STRINGS ${case} expect REGEX "^// expect: ")
  string(REPLACE "// expect: " "" expect "${expect}")

  add_test(NAME compile_fail.${name}
           COMMAND ${CMAKE_CXX_COMPILER} -std=c++14 -fsyntax-only
                   -I${PROJECT_SOURCE_DIR}/include ${case})
  set_tests_properties(compile_fail.${name} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
endforeach()
