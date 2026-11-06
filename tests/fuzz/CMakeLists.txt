# SPDX-License-Identifier: MIT
#
# libFuzzer target for the JSON loader, with AddressSanitizer and UBSan.
# Enabled with -DORCHARD_BUILD_FUZZ=ON from the top-level build; needs Clang.

add_executable(orchard_fuzz_json fuzz_json.c)
target_link_libraries(orchard_fuzz_json PRIVATE orchard)
target_compile_options(orchard_fuzz_json PRIVATE -Wall -Wextra -Wpedantic ${ORCHARD_FUZZ_FLAGS})
target_link_options(orchard_fuzz_json PRIVATE -fsanitize=fuzzer,address,undefined)

# The same for tree bodies (orchard_load_cbor())
add_executable(orchard_fuzz_cbor fuzz_cbor.c)
target_link_libraries(orchard_fuzz_cbor PRIVATE orchard)
target_compile_definitions(orchard_fuzz_cbor PRIVATE ORCHARD_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_options(orchard_fuzz_cbor PRIVATE -Wall -Wextra ${ORCHARD_FUZZ_FLAGS})
target_link_options(orchard_fuzz_cbor PRIVATE -fsanitize=fuzzer,address,undefined)
