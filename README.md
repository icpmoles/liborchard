# Orchard

Small behavior tree runtime in C99 for Zephyr and POSIX systems (Linux,
QNX). Trees are loaded from JSON at runtime into a node pool you provide.
Orchard never allocates from the heap.

```
include/orchard/orchard.h         core: node types, tick, halt
include/orchard/orchard_json.h    JSON tree loader
include/orchard/orchard_port.h    clock + file loading (per OS)
include/orchard/orchard_report.h  walk the tree, print the last tick's status
include/orchard/orchard_mgmt.h    Zephyr: MCUmgr (SMP) group for the tree status
src/port_zephyr.c                 Zephyr kernel + fs API (no POSIX layer)
src/port_posix.c                  POSIX.1-2008: clock_gettime, open/read
examples/zephyr/                  Raspberry Pi Pico: buttons + PWM LEDs
examples/posix/                   terminal demo with simulated buttons/LEDs
docs/                             tree format, C API, platforms, formats, SMP
```

The core files (`orchard.c`, `orchard_json.c`) depend only on `<string.h>`.
`orchard_report.c` adds `snprintf()` for the text printout. The port files are
optional helpers.

Documentation: [docs/](docs/README.md). Start with the
[tree format](docs/tree-format.md). An HTML and PDF version with the API
reference is built with Doxygen in a container, see
[Building the documentation](docs/README.md#building-the-documentation).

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
running before: that child's subtree starts over the next time it runs.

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
can be reused once loading returns. On a Cortex-M a node is 28 bytes.

## Zephyr

Orchard is a Zephyr module (`zephyr/module.yml`). Because it is listed in the
west manifest, Zephyr picks it up automatically. Enable it with:

```
CONFIG_ORCHARD=y
CONFIG_FILE_SYSTEM=y     # only for orchard_load_json_file()
CONFIG_ORCHARD_MCUMGR=y  # optional: tree status over SMP, see docs/smp.md
```

See [examples/zephyr](examples/zephyr) for a GPIO/PWM-LED example:

```sh
west build -b rpi_pico external/orchard/examples/zephyr
```

## POSIX

```sh
cmake -B build && cmake --build build
./build/orchard_demo examples/posix/tree.json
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

The QNX build has not been tested yet.

## License

MIT, see [LICENSE](LICENSE).
