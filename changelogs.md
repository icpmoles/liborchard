# Changelog

All notable changes to orchard are listed here. Versions follow
[Semantic Versioning](https://semver.org/): until 1.0.0, a minor version may change the
API or the tree format.

## [Unreleased]

### Changed

- `struct orchard_param_def` has a third member, `frac_bits`: positional initializers
  `{"max", 100}` still work but warn with `-Wextra`; write `ORCHARD_PARAM("max", 100)`.
  `struct orchard_param`'s `bb` is now `src` (`ORCHARD_PARAM_LITERAL`, `_ENTRY`, `_PVEC`).
  `struct orchard_tree` has new members at its end.
- Wait, timeout and delay nodes use the time read once at the start of `orchard_tick()`,
  instead of reading the clock themselves.
- The SMP group's payloads are decoded and encoded by code that zcbor generates from the
  protocol's `orchard.cddl` (protocol §7.1.1), instead of hand-written zcbor calls:
  `scripts/orchard_smp_codegen.py` writes `src/smp/` (committed; `--check` in CI), and
  `orchard_mgmt.c` fills the generated structs. On the wire: response keys now come in the
  order of protocol §3 rule 3 (`{"gen", "off", "nodes", "total"}` for `tree`), and
  requests with keys out of that order, unknown keys or values out of range are refused
  with `invalid value` (rc 3). Hosts that read responses as maps see no difference. Each
  response list is an array bounded by its page option (`CONFIG_ORCHARD_MCUMGR_TREE_CHUNK`,
  `CONFIG_ORCHARD_MCUMGR_TREES_PAGE`, `CONFIG_ORCHARD_CBOR_MAX_BB`, the WebAssembly scan),
  which costs RAM: about 3 KiB more on the RP2040 with the defaults, most of it a 512-byte
  header buffer per entry of a `trees` page. `ORCHARD_WASM_MAX_FILES` is public.

### Added

- Parameter vector (`ORCHARD_PVEC`, `CONFIG_ORCHARD_PVEC`, on by default): `"$p3"` in a
  tree file, in place of an integer (`"arg"`, `"ms"`, `"n"`, `"value"`, leaf parameters,
  subtree input ports), reads entry 3 of a typed vector (int or float) the application
  owns: `orchard_set_pvec()`, `orchard_load_pvec_json()` (`[60, 0.35, 400]`),
  `orchard_pvec_set_int()` / `_float()`, and `orchard_bind_pvec()` /
  `orchard_bind_param_pvec()` in the builder. An optimiser tunes the vector while the tree
  file stays the same. Not in math operands. See `docs/15_learning.md`.
- Fixed-point leaf parameters: `orchard_param_def::frac_bits` (Q format, 1 to 30),
  `ORCHARD_PARAM_Q()`, `ORCHARD_Q()`, `orchard_leaf_param_float()`. Tree files write the
  real value (`"gain": 0.25`).
- Deterministic execution: `orchard_tick()` reads the clock once and every node uses that
  time (`orchard_now()` for leaves); `orchard_set_fixed_step()` ticks on a fixed step
  without reading the clock; `orchard_seed()`, `orchard_rand()`, `orchard_rand_below()`,
  `orchard_rand_float()` (xoshiro128\*\* seeded by splitmix32, documented for other
  implementations), restarted on every load; `orchard_restart()` starts a new episode with
  the loaded tree. WebAssembly leaves' `now_ms()` returns the tick's time.
- Stable node IDs, a trace ring and per-node stats (`orchard_trace.h`; `ORCHARD_TRACE`,
  `ORCHARD_STATS`, off by default on Zephyr): `"uid"` in tree files or IDs derived from
  the node's path (`orchard_node_id()`, `orchard_node_by_id()`, `orchard_with_uid()`);
  `orchard_set_trace()` records status changes or every tick, and halts, into a ring of
  8-byte records; `orchard_set_stats()` counts ticks, results, halts and time spent
  RUNNING per node. All in storage the application gives, so `struct orchard_node` keeps
  its size.
- `ORCHARD_PARAM()` for `orchard_param_def` entries.
- The same in the device protocol (protocol §4.2, §4.5, §5.4, §5.9 to §5.11, §7.13 to
  §7.15): vector references `[2, i]` and tree-needs key 7 in `orchard_load_cbor()`;
  fixed-point parameters as float ports with constraint 6, checked by
  `orchard_catalog_check()`; vector documents (type 3) with `orchard_load_pvec_doc()` and
  error 22 `pvec_mismatch`; catalog limits 15 to 17 from `limits.pvec`, `limits.trace`,
  `limits.stats`; SMP commands 10 `pvec` (set, seed, restart), 11 `trace`, 12 `stats`
  (`CONFIG_ORCHARD_MCUMGR_PVEC_MAX`, `_TRACE_CHUNK`, `_STATS_PAGE`), and `"i"`, the path
  id, in command 0. The SMP codegen guards types that requests and responses share.
- Stored vectors: the store loads `NAME.opv` with `NAME.obt` on every activation, after
  checking it against the tree's header (`orchard_check_pvec_doc()`), and command 10's
  `persist` writes it (`orchard_store_save_pvec()`, `orchard_encode_pvec_doc()`, floats in
  preferred serialization). `CONFIG_ORCHARD_STORE_PVEC_FILE`. The file system hook and
  `delete` protect the vector of a tree in use.
- `orchard_random()` for WebAssembly and LLEXT leaves (import `random`): 32 bits of the
  tree's seeded generator.
- WASI port (`src/port_wasi.c`, WASI preview 1, `wasm32-wasip1`): one thread, so the locks
  are no-ops and threaded leaves are refused (`orchard_init_leaves()` returns `-ENOTSUP`);
  everything else works as on POSIX. The clock and file reading moved to
  `src/port_posix_io.c`, shared by the POSIX and WASI ports. CMake picks the port when
  `CMAKE_SYSTEM_NAME` is `WASI` (wasi-sdk's toolchain file). `orchard_demo` runs under
  wasmtime and Node.js's `node:wasi`.
- `orchard_catalog.py` without a devicetree (`--edt-pickle` is optional; hardware groups
  then list no items), with `--os` (`zephyr`, `linux`, `qnx`, `posix`, `wasi`; WASI is OS
  code 4, protocol §4.1), and a generated `app_catalog.c` that builds outside
  Zephyr (`BUILD_ASSERT` falls back to `_Static_assert`). For POSIX and WASI applications.

- Leaves in machine code as Zephyr loadable extensions (`CONFIG_ORCHARD_LLEXT`): the same
  `orchard_leaf.h` source builds as an extension (`orchard_llext_leaf()` in CMake), which a
  leaf file carries in key 1 (protocol §4.9.1) or a bare `.llext` holds. The firmware exports
  the device functions to extensions, and on ARM the EABI helpers plain C calls (integer
  division on Cortex-M0+, 64-bit arithmetic, soft float). Not sandboxed: trusted leaves only.
  Run on the RP2040. Tested under QEMU
  (`tests/protocol/llext_run.py`, mps2/an385); `app/basic/llext.conf` for the RP2040.
  `tests/protocol` builds for mps2/an385 (flash simulator, SMP on the second UART).

- Leaf files (protocol §4.9.1): a leaf is stored and sent as `<leaf name>.leaf`, one
  CBOR file with the module, metadata and its compressed source. The device reads only
  the module (`orchard_wasm_leaf_file()` finds it in the first 16 bytes), and refuses a
  leaf file not named after its leaf. Bare `.wasm` and `.aot` files still load.
  `scripts/orchard_leaf.py` packs, shows and unpacks them. A leaf file can carry an AOT
  module (`wamrc`) for the device to run, with its bytecode beside it for hosts
  (`orchard_leaf.py pack --aot/--wamrc`, `AOT=... mage leaf`).
- Deleting leaves: `leaves` (9) with `{"delete": file}` removes a file of the leaves
  directory while no module is loaded, then scans (`orchard_wasm_request_delete()`).

- WebAssembly leaves compiled ahead of time (`CONFIG_ORCHARD_WASM_AOT`): the scan also
  loads `.aot` files made by WAMR's `wamrc` for the device's CPU, next to `.wasm` ones.
  They run as native code and are not instruction metered. Modules for another target and
  XIP modules are refused with a reason. `CONFIG_ORCHARD_WASM` now needs the interpreter
  or AOT, not the interpreter. On `native_sim` the code goes to executable host memory
  (`src/orchard_wasm_host.c`). `tests/protocol/aot_run.py` (with `aot.conf`) tests them.

- Tree documents of the orchard device protocol (`orchard_cbor.h`): a CBOR loader with a
  check pass that refuses a tree before the running one is touched, then a build pass in
  the expansion order of the JSON loader. Leaves and blackboard entries by stable id
  (through the catalog) or by name, blackboard initialization, error locations. Tested
  against the protocol's vectors and the JSON loader (`tests/gtest/test_cbor.cpp`), and
  fuzzed (`tests/fuzz/fuzz_cbor.c`).
- Catalog generation (`scripts/orchard_catalog.py`, `orchard_catalog()` in CMake): the
  application's leaves and entries from a YAML description, hardware and memory from the
  devicetree, limits from Kconfig, as a constant array with build assertions.
- Tree store (`orchard_store.h`, `CONFIG_ORCHARD_STORE`): tree files, `state.cbor`,
  activation between ticks, boot fallback (active, last good, fallback JSON) and write
  protection of the files in use.
- SMP commands 3 to 8: info, catalog, trees, activate, delete, bb, with group errors for
  SMP version 2 clients. `CONFIG_ORCHARD_MCUMGR` implies `CONFIG_ZCBOR_CANONICAL`.
  `tests/protocol` runs them end to end on `native_sim`.
- `orchard_port_read_file_at()` in the ports.
- Worker pools for threaded leaves: `ORCHARD_WORKERS_DEFINE()` and the new
  `num_workers` of `struct orchard_thread_def`. Nodes of one leaf under a parallel node
  run side by side, one per worker; with a single worker they take turns, as before.
  Tables without `num_workers` keep one worker (it is 0), but `-Wextra` warns about the
  missing field. Pooled threads are named `leaf.0`, `leaf.1`, ... on Zephyr.
- Leaf parameters: named integers a leaf declares (`struct orchard_param_def`,
  `ORCHARD_LEAF_PARAMS()`) and a tree sets per node, as keys in JSON (`"period": 500` or
  `"{entry}"`) or as the leaf's in ports after `arg` in tree documents. The values live
  in storage given with `orchard_set_params()`; leaves read them with
  `orchard_leaf_param()`, threaded leaves with `orchard_worker_param()` (as they were when
  the run started). The builder has `orchard_with_param()` and `orchard_bind_param()`,
  node labels show them, `orchard_catalog_check()` compares them with the catalog, and
  the catalog publishes the storage as limit 13 (`limits.params` in the description).
  `struct orchard_leaf_def` gains `params` and `num_params`: tables written with the
  `ORCHARD_LEAF*()` macros need no change, `-Wextra` warns about others.

- Tests: a GoogleTest suite (`tests/gtest`) for every node type, the JSON loader and its
  errors, the builder, reporting and the POSIX port, and a Ztest suite (`tests/ztest`)
  for the Zephyr port and the runtime on `native_sim`. `scripts/run-tests.sh` runs both,
  and `-DORCHARD_BUILD_TESTS=ON` adds the GoogleTest suite to the CMake build.
- `docker/tests/Dockerfile`: a container with GoogleTest and Zephyr to run the tests.
- CI on Buildkite (`.buildkite/pipeline.yml`, triggered from `.tangled/workflows/ci.yml`):
  the GoogleTest suite in the `gtest` stage of `docker/tests/Dockerfile`, with the ctest
  JUnit report (`build/tests/junit.xml`) kept as an artifact.
- Clock width: `orchard_time_t` is 32 or 64 bits, chosen with
  `CONFIG_ORCHARD_TIME_32BIT`/`CONFIG_ORCHARD_TIME_64BIT` on Zephyr and
  `-DORCHARD_TIME_64BIT` with CMake. The default follows the CPU: 64-bit on 64-bit CPUs.
  The 64-bit `orchard_port_now_ms()` does not wrap; on 32-bit CPUs it adds 4 bytes per
  node. The test suites run with both widths.
- `scripts/run-tests.sh sanitize|clang|m32`: the GoogleTest suite under ASan and UBSan,
  with Clang and `-Werror`, and on 32-bit x86 with both clock widths. CI runs each as its
  own step, next to the plain suite. A test checks the node and tree sizes given in the
  docs.
- A weekly CI build, from a Buildkite schedule, when the branch had commits in the last
  7 days: the Ztest suite, builds of the Zephyr example and the Ztest app for `rpi_pico`
  and for `stm32_min_dev@blue` with `-Oz` (`run-tests.sh boards`), and 10 minutes of fuzzing the JSON loader with libFuzzer
  (`tests/fuzz`, `run-tests.sh fuzz`, `-DORCHARD_BUILD_FUZZ=ON`). The test image has a
  stage for each.
- `scripts/README.md`, describing every script.
- `orchard/orchard.hpp`, a header-only C++14 interface:
  - trees written as nested calls (`sequence()`, `action()`, ...) that `compile()` checks
    and lays out at compile time: an unknown leaf name, a negative wait, a wrong number of
    children or a pool too small do not build, and loading the result cannot fail
  - `Tree<N>`, a tree that owns its pool, with a `constexpr` constructor so static trees
    need no code at startup
  - `member_leaf<T, &T::fn>` (and `leaf<&T::fn>` with C++17), member functions as leaves,
    with exceptions stopped at the C boundary

  It needs only `<cstddef>` and `<cstdint>`, so it works with Zephyr's minimal C++
  library, and builds without exceptions and RTTI.
- Optional features, on by default: `CONFIG_ORCHARD_BLACKBOARD`, `CONFIG_ORCHARD_DEMAND`
  and `CONFIG_ORCHARD_JSON_SUBTREES` on Zephyr, `-DORCHARD_BLACKBOARD`,
  `-DORCHARD_DEMAND` and `-DORCHARD_JSON_SUBTREES` with CMake. Left out, they take
  their nodes, keys and functions out of the build; trees that use them fail to load.
  The GoogleTest suite also runs without them (`build/tests-minimal`), and the Ztest
  suite as `orchard.ztest.minimal`.
- `examples/blink_naive`: the smallest Zephyr example, `led0` blinking from a
  four-node tree, with the optional features left out and no shell. The board builds
  include it on the Pico and the blue pill.

### Changed

- The HTML documentation is written by [m.css](https://mcss.mosra.cz/documentation/doxygen/)
  (submodule `external/m.css`, settings in `docs/mcss_conf.py`) from Doxygen's XML,
  instead of Doxygen's HTML with doxygen-awesome-css. The PDF is unchanged. The docs
  container adds Jinja2, Pygments and dvisvgm. `orchard_tree.py` gives SVG nodes CSS
  classes, so the tree figures keep their status colours.

- `examples/zephyr` runs on the STM32 blue pill (`stm32_min_dev@blue`): buttons on
  PB3-PB5, LEDs on PA0-PA4, built with `-Oz`. LEDs can be GPIOs (alias `ledN`) where a
  board has no PWM channel for them (alias `pwm-ledN`). On the blue pill it leaves out
  the blackboard, subtrees and the shell commands it does not use: 46 KB of flash (70%)
  instead of 62 KB (95%).

- `orchard_port_now_ms()` and the `now_ms` clock passed to `orchard_init()` and
  `orchard::Tree` return `orchard_time_t` instead of `uint32_t`. With the 32-bit clock
  nothing changes; with the 64-bit one, which is now the default on 64-bit targets
  (including POSIX builds on x86-64 and AArch64), a custom clock must return
  `orchard_time_t`.
- The documentation container moved from `docs/Dockerfile` to `docker/docs/Dockerfile`.
- `examples/common/example_tree.h` can be included from C++.
- `examples/cpp` uses `orchard.hpp` and needs C++14. `--code` runs it with the tree
  compiled into the program.

### Fixed

- `run-tests.sh ztest` failed in the `docker/tests` image: outside a west workspace Zephyr
  ignores `ZEPHYR_EXTRA_MODULES`, so orchard was not loaded. It passes the repository as
  `ZEPHYR_MODULES` instead.

- The JSON loader rejected `-2147483648`, the smallest int32, with "integer out of
  range". The whole int32 range is accepted now, as the tree format says.

## [0.1.0] - 2026-10-29

First release: a behavior tree runtime in C99 for Zephyr and POSIX systems, with trees
loaded from JSON or built in C.

### Runtime

- Node types `sequence`, `fallback`, `reactive_sequence`, `reactive_fallback`, `invert`,
  `wait`, `action` and `condition`. Reactive nodes halt the running child when an
  earlier child changes the result.
- `orchard_init()`, `orchard_tick()`, `orchard_halt()` and `orchard_clear()` in
  `orchard.h`. Nodes live in a pool the application provides, 28 bytes each on 32-bit
  targets. Nothing is allocated from the heap.
- Leaves are C callbacks registered by name, with an integer argument and 32 bits of
  per-node state for actions that take several ticks. Names are resolved when the tree is
  loaded, so a tick never compares strings.
- `wait` nodes take any monotonic millisecond clock, and handle its 32-bit wraparound.

### Loading and building trees

- JSON tree loader, `orchard_load_json()` in `orchard_json.h`. It builds nodes straight
  from the input, keeps no strings, and reports the first error with its line, column
  and a message. Nesting is limited to `ORCHARD_JSON_MAX_DEPTH` (24).
- `orchard_load_json_file()` in `orchard_port.h`, to load a tree file through the port.
- Builder API in `orchard_build.h`, to build a tree in C with nested calls
  (`orchard_new_sequence()`, `orchard_new_action()`, ...) and the same checks as the
  loader. A tree built this way needs no JSON parser in the image.

### Reporting

- Each node keeps the status of its last tick and whether it was ticked:
  `orchard_node_status()` and `orchard_node_ticked()`.
- `orchard_visit()`, `orchard_print()` and names for statuses, node types and leaves in
  `orchard_report.h`.

### Platforms

- Zephyr module (`zephyr/module.yml`), enabled with `CONFIG_ORCHARD`. The port uses the
  kernel uptime and the native file system API, and does not need Zephyr's POSIX layer.
- POSIX.1-2008 port for Linux and QNX, built with CMake as `liborchard.a`. Tested on
  Ubuntu and on QNX SDP 8.0.
- The headers can be used from C++ (C++11 and later) without a wrapper.

### Zephyr MCUmgr (SMP) group

- With `CONFIG_ORCHARD_MCUMGR`, a host can read the tree, read the status of the last
  tick, and ask the application to reload the tree, over any SMP transport. Attached with
  `orchard_mgmt_attach()`. Group ID 64 by default (`CONFIG_ORCHARD_MCUMGR_GROUP_ID`).

### Examples

- `examples/zephyr`: Raspberry Pi Pico with buttons on GPIO and LEDs on PWM, the tree
  compiled into the image, and a `bt` shell command to simulate buttons.
  `CONFIG_EXAMPLE_TREE_CODE` builds the same tree in C.
- `examples/posix`: the same tree in a terminal with simulated buttons and LEDs, loaded
  from a file and reloadable while it runs. `--code` builds it in C.
- `examples/cpp`: the same tree from C++, with member functions as leaves and a scripted
  run on a simulated clock. Also run as a CMake test.
- `examples/common`: the example tree built in C, shared by the examples.

### Tools

- `scripts/orchard_tree.py`: draws a tree file with Graphviz, checks it like the loader,
  and can draw a tree tick by tick from per-node statuses.
- `scripts/sphinx_orchard.py`: Sphinx extension with an `orchard-tree` directive.
- `scripts/doxygen_orchard.py`: Doxygen input filter that draws tree files in Markdown
  pages and fixes links between pages and to the examples.
- `scripts/publish-docs.sh`: commits the built documentation to the `docs` branch, in
  `latest/` and in a directory per release, with a sitemap made by `gophermap` when it
  is installed.

### Documentation

- Guide pages: introduction, tree format with a figure for each node type, C API,
  platforms and porting, and the SMP group.
- HTML and PDF built with Doxygen, including the API reference and the examples' source.
  The toolchain is a container in `docs/Dockerfile`.

### License

- MIT.

[Unreleased]: https://tangled.org/icpmol.es/orchard
[0.1.0]: https://tangled.org/icpmol.es/orchard/tree/v0.1.0
