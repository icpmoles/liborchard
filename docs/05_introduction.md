# Introduction

This page is a quick tour: what is in the repository, the node types, a minimal program,
and how to build for Zephyr and POSIX. The other pages go into detail
(see the [documentation index](99_index.md)).

## Repository layout

```txt
include/orchard/orchard.h         core: node types, tick, halt
include/orchard/orchard_json.h    JSON tree loader
include/orchard/orchard_build.h   build a tree in C instead of loading JSON
include/orchard/orchard.hpp       C++14: trees checked by the compiler, Tree<N>, member leaves
include/orchard/orchard_port.h    clock + file loading (per OS)
include/orchard/orchard_report.h  walk the tree, print the last tick's status
include/orchard/orchard_mgmt.h    Zephyr: MCUmgr (SMP) group for the tree status
src/port_zephyr.c                 Zephyr kernel + fs API (no POSIX layer)
src/port_posix_io.c               POSIX.1-2008 and WASI: clock_gettime, open/read
src/port_posix.c                  POSIX.1-2008: pthreads for threaded leaves
src/port_wasi.c                   WASI preview 1: one thread, no-op locks
examples/zephyr/                  Pico and blue pill: buttons + LEDs
examples/blink_naive/             Zephyr: one LED blinks, the smallest build
examples/posix/                   terminal demo with simulated buttons/LEDs
examples/cpp/                     C++ example with orchard.hpp, scripted run
examples/common/                  the example tree built in C, used by both examples
scripts/                          tests, tree drawing, docs publishing (see scripts/README.md)
tests/gtest/                      GoogleTest suite: core, loader, builder, report, POSIX port
tests/ztest/                      Ztest suite on native_sim: Zephyr port and kernel
docker/                           containers for the docs (docker/docs) and tests (docker/tests)
docs/                             tree format, C API, platforms, formats, SMP
```

The core files (`orchard.c`, `orchard_json.c`) depend only on `<string.h>`.
`orchard_report.c` adds `snprintf()` for the text printout. The port files are
optional helpers, see [Platforms](60_porting.md).

## Node types

| type                | children | ticks                                                        |
|---------------------|----------|--------------------------------------------------------------|
| `sequence`          | 1+       | in order until one fails; resumes the running child          |
| `fallback`          | 1+       | in order until one succeeds; resumes the running child       |
| `reactive_sequence` | 1+       | like `sequence`, but re-checks from the first child each tick |
| `reactive_fallback` | 1+       | like `fallback`, but re-checks from the first child each tick |
| `invert`            | 1        | swaps SUCCESS and FAILURE                                     |
| `wait`              | 0        | RUNNING for `"ms"` milliseconds, then SUCCESS                 |
| `action`, `condition` | 0      | user callback looked up by `"name"`, gets `"arg"`             |

When a reactive node moves to an earlier child, it halts the child that was
running before: that child's subtree starts over the next time it runs. The
[tree format](50_tree_format.md) describes every type in detail.

## Usage

```c
static enum orchard_status led_on(void *user, int32_t arg, uint32_t *state);

static const struct orchard_leaf_def leaves[] = {
	{"led_on", led_on},
};
static struct orchard_node pool[64];
static char buf[4096];
struct orchard_tree tree;
struct orchard_json_error err;

orchard_init(&tree, pool, 64, leaves, 1, user_ctx, orchard_port_now_ms);
if (orchard_load_json_file(&tree, "/lfs1/tree.json", buf, sizeof(buf), &err) != 0) {
	printf("%u:%u: %s\n", err.line, err.col, err.msg);
}
for (;;) {
	orchard_tick(&tree);
	sleep_ms(10);
}
```

Leaf names are resolved when the tree is loaded, so an unknown name is a load
error and not a runtime failure. The loader keeps no strings: the file buffer
can be reused once loading returns. On a Cortex-M a node is 28 bytes (32 with the
64-bit clock, see [Clock width](10_api.md#clock-width)). The
[C API](10_api.md) page covers leaves, halting, reporting and threads.

From C++, `orchard.hpp` writes the same tree as nested calls that the compiler checks:
a misspelled leaf name or a negative wait does not build, and loading cannot fail. See
[Using from C++](10_api.md#using-from-c).

```cpp
using namespace orchard;

constexpr auto plan = compile(leaves,
	reactive_fallback(reactive_sequence(condition("button", 0), action("led_on", 1)),
			  action("led_off", 1)));
Tree<16> tree(leaves, &board);

tree.load(plan);
```

A tree that never changes can also be built in C, with nested calls that mirror the
file, and without linking the JSON parser:

```c
orchard_build_begin(&b, &tree);
root = orchard_new_reactive_fallback(&b,
	orchard_new_reactive_sequence(&b,
		orchard_new_condition(&b, "button", 0),
		orchard_new_action(&b, "led_on", 1)),
	orchard_new_action(&b, "led_off", 1));
orchard_build_end(&b, root);
```

See [Building a tree in code](10_api.md#building-a-tree-in-code).

## Zephyr

Orchard is a Zephyr module (`zephyr/module.yml`). Because it is listed in the
west manifest, Zephyr picks it up automatically. Enable it with:

```ini
CONFIG_ORCHARD=y
CONFIG_FILE_SYSTEM=y     # only for orchard_load_json_file()
CONFIG_ORCHARD_MCUMGR=y  # optional: tree status over SMP, see 65_smp.md
```

See [examples/zephyr](../examples/zephyr) for a GPIO/PWM-LED example:

```sh
west build -b rpi_pico external/orchard/examples/zephyr
```

## POSIX

```sh
cmake -B build && cmake --build build
./build/orchard_demo examples/posix/tree.json
./build/orchard_demo --code       # the same tree, built in C
./build/orchard_cpp_demo          # the C++ example, if a C++ compiler is found
./build/orchard_cpp_demo --code   # with the tree compiled into the program
```

Type `0`/`1`/`2` and Enter to toggle a simulated button, `t` to print the
tree with the status of the last tick, `r` to reload the tree, `q` to quit.

The POSIX port uses only `clock_gettime(CLOCK_MONOTONIC)`, `open`, `read`,
`close` and (in the demo) `poll`, which are all part of QNX Neutrino's
libc. With the QNX SDP environment sourced:

```sh
cmake -B build-qnx -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_C_COMPILER=qcc \
      -DCMAKE_C_COMPILER_TARGET=gcc_ntoaarch64le
```

Tested with QNX SDP 8.0.
