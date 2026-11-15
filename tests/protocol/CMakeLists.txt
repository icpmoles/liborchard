# SPDX-License-Identifier: MIT
#
# The orchard SMP group end to end on native_sim: tree store, activation, the
# file system hook and commands 0 to 8, driven over a pseudo terminal by run.py.

cmake_minimum_required(VERSION 3.20.0)
# With wasm.conf: limit the instructions of a WebAssembly leaf's tick (CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT)
set(WAMR_BUILD_INSTRUCTION_METERING 1)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(orchard_protocol)

# native_sim/native/64 builds WAMR against the host's C library, which hides
# strtok_r and friends in strict C mode
if(TARGET wamr AND CONFIG_EXTERNAL_LIBC)
  target_compile_definitions(wamr PRIVATE _GNU_SOURCE)
endif()

target_sources(app PRIVATE src/main.c)
orchard_catalog(catalog.yaml)

# With llext.conf: the test leaves as machine code for this firmware, in leaf files with
# their source and bytecode (build/.../leaves/*.leaf, for llext_run.py)
if(CONFIG_ORCHARD_LLEXT)
  set(data ${CMAKE_CURRENT_SOURCE_DIR}/../data/wasm)
  orchard_llext_leaf(probe SOURCE ${data}/probe.c WASM ${data}/probe.wasm ID 1100)
  orchard_llext_leaf(probe_cpp SOURCE ${data}/probe_cpp.cpp WASM ${data}/probe_cpp.wasm ID 1103)
endif()
