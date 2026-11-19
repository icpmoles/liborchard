# Platforms

## What the port is for

The core (`src/orchard.c`, `src/orchard_json.c`) is C99 and uses only `<string.h>`,
`<stdint.h>`, `<stdbool.h>` and `<stddef.h>`. It never calls the operating system. The
two things it needs from one, a clock and a way to read the tree file, are behind
`orchard_port.h`, the OS abstraction layer. Each OS has one small file that implements
it, and a build compiles exactly one of them.

\dotfile layers.dot "Only the port calls the OS. Only the application touches the hardware."

The port does **not** cover inputs and outputs. Buttons, LEDs and motors are reached by
the leaf callbacks, which belong to the application and call whatever driver it uses
(Zephyr GPIO, a Linux character device, stdin in the POSIX example). That is why the same
tree file runs unchanged on a board and in a terminal: only the leaf table differs.

| function                   | used by                   |
|----------------------------|---------------------------|
| `orchard_port_now_ms()`    | `wait` nodes, through the `now_ms` pointer in `orchard_init()` |
| `orchard_port_read_file()` | `orchard_load_json_file()` (in `src/port_common.c`) |

These are the only two places where orchard reaches the OS:

\dotfile port-calls.dot "Calls that go through the port while loading and while ticking."

- While **loading**, `orchard_load_json_file()` reads the file through the port into the
  application's buffer, then hands the buffer to the parser. After that the tree lives
  in the node pool and the file is no longer needed.
- While **ticking**, the core calls the port only for `wait` nodes, and only through the
  `now_ms` pointer that the application passed to `orchard_init()`. Leaves are called
  directly, without the port in between.

Both are optional: pass your own clock to `orchard_init()` and load with
`orchard_load_json()`, and you need no port at all.

## Zephyr

`src/port_zephyr.c` uses `k_uptime_get()` with the 64-bit clock or `k_uptime_get_32()`
with the 32-bit one ([Clock width](10_api.md#clock-width)), and the native file system API
(`fs_open()`, `fs_read()`). It does not need Zephyr's POSIX layer.

Orchard is a Zephyr module: `zephyr/module.yml` points to `zephyr/CMakeLists.txt` and
`zephyr/Kconfig`. To use it, either:

- list it in your west manifest, so west finds it like any other module:

  ```yaml
  - name: orchard
    remote: bt_home
    repo-path: orchard
    path: external/orchard
    revision: main
  ```

- or point the build at it without west: `-DZEPHYR_EXTRA_MODULES=/path/to/orchard`

Then enable it:

```ini
CONFIG_ORCHARD=y
CONFIG_FILE_SYSTEM=y   # only for orchard_load_json_file()
```

Without `CONFIG_FILE_SYSTEM`, `orchard_port_read_file()` returns `-ENOTSUP`, and you
load trees from memory (see [examples/zephyr](../examples/zephyr)).

## POSIX (Linux, QNX)

`src/port_posix_io.c` uses `clock_gettime(CLOCK_MONOTONIC)` and `open()`/`read()`/`close()`,
and `src/port_posix.c` uses pthreads for the threaded leaves.
It is POSIX.1-2008 with no extensions, so it builds with glibc (Ubuntu 24.04), musl and
QNX Neutrino.

```sh
cmake -B build && cmake --build build
```

This builds `liborchard.a`, the `orchard_demo` example and, if CMake finds a C++
compiler, the `orchard_cpp_demo` C++ example, which `ctest --test-dir build` runs. Set
`-DORCHARD_BUILD_EXAMPLES=OFF` to build only the library.

To use it from another CMake project:

```cmake
add_subdirectory(path/to/orchard)
target_link_libraries(my_app PRIVATE orchard)
```

### QNX

With the QNX SDP environment sourced (`source qnxsdp-env.sh`):

```sh
cmake -B build-qnx -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_C_COMPILER=qcc \
      -DCMAKE_C_COMPILER_TARGET=gcc_ntoaarch64le
cmake --build build-qnx
```

Use `gcc_ntox86_64` for an x86-64 target. Tested with QNX SDP 8.0.

Zephyr's own POSIX layer (`CONFIG_POSIX_API`) is not a supported target for
`port_posix.c`. Use `port_zephyr.c` on Zephyr.

## WASI

`src/port_wasi.c` is the port for WebAssembly with WASI preview 1 (wasi-libc, the
`wasm32-wasip1` target). It shares the clock and file reading with POSIX
(`src/port_posix_io.c`), which wasi-libc maps to WASI's `clock_time_get` and `fd_*` calls,
so any WASI runtime runs it: wasmtime, wasmer, WAMR, Node.js's `node:wasi`, or a small
shim in a browser.

WASI preview 1 has one thread. The locks of the blackboard and of demands are no-ops, and
threaded leaves are not available: `orchard_init_leaves()` returns `-ENOTSUP` and their
nodes fail when ticked. Plain leaves, the blackboard, demands, math, and both loaders work
as on POSIX. Files are those of the directories the runtime pre-opens.

With [wasi-sdk](https://github.com/WebAssembly/wasi-sdk), CMake picks the port from
`CMAKE_SYSTEM_NAME`:

```sh
cmake -B build-wasi -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK/share/cmake/wasi-sdk.cmake
cmake --build build-wasi
wasmtime --dir examples/posix build-wasi/orchard_demo.wasm examples/posix/tree.json
```

A program that the host calls into, rather than a command with a `main()`, is linked as a
WASI *reactor* (`-mexec-model=reactor`). The host calls `_initialize` once, then its
exports. The robot simulator of the parent project (`manager/sim`) runs orchard like
that in a browser worker, with the simulated time as the tree's clock.

## Leaving out features

Parts of the library can be left out at build time. Each is on by default:

| Feature | Zephyr | CMake | What goes |
|---|---|---|---|
| Blackboard | `CONFIG_ORCHARD_BLACKBOARD=n` | `-DORCHARD_BLACKBOARD=OFF` | `set`, `check` and `switch` nodes, `"{name}"` values, leaf `"out"`, `orchard_blackboard.h` |
| Demands | `CONFIG_ORCHARD_DEMAND=n` | `-DORCHARD_DEMAND=OFF` | `scope` and `renew` nodes, `orchard_demand.h` |
| Math | `CONFIG_ORCHARD_MATH=n` | `-DORCHARD_MATH=OFF` | `math` and `math_condition` nodes, and libm |
| Math functions | `CONFIG_ORCHARD_MATH_FUNCTIONS=n` | `-DORCHARD_MATH_FUNCTIONS=OFF` | the `math` ops pow, atan2, hypot, sin, cos, tan, asin, acos, atan, exp, ln, log10: about 15 KiB of flash on the RP2040 |
| Subtrees | `CONFIG_ORCHARD_JSON_SUBTREES=n` | `-DORCHARD_JSON_SUBTREES=OFF` | `"trees"`, `"main"`, `subtree` nodes and ports in tree files |

Demands and math live in the blackboard, so turning the blackboard off turns them off
too. The
functions of a feature that is left out, such as `orchard_new_set()` in
`orchard_build.h`, are not declared, and trees that use it fail to load:
`unknown node type` for its nodes, `no blackboard` for an `"out"` or a `"{name}"`
value, and `missing "root"` for a file that has only `"main"` and `"trees"`.

On a Cortex-M3 with `-Oz`, the [Zephyr example](../examples/zephyr/README.md) is about
4 KB smaller without the blackboard (no float arithmetic, and no kernel mutex for the
demands) and 3 KB smaller without subtrees. Its blue pill configuration leaves out both,
as its tree uses neither. [examples/blink_naive](../examples/blink_naive/README.md) is
built the same way.

The macros behind these options (`ORCHARD_BLACKBOARD`, `ORCHARD_DEMAND` and
`ORCHARD_JSON_SUBTREES`, 0 or 1) change what the headers declare. Like
`ORCHARD_TIME_64BIT`, they must be the same for the library and the application, which
Kconfig and the CMake options see to.

## Adding a port

Create `src/port_<os>.c` with:

```c
#include <orchard/orchard_port.h>

orchard_time_t orchard_port_now_ms(void)
{
	/* monotonic milliseconds; with a 32-bit clock, truncate to the low
	 * 32 bits so the value wraps at 2^32 ms */
}

long orchard_port_read_file(const char *path, char *buf, size_t cap)
{
	/* read the whole file into buf: return the length, or a negative errno.
	 * Return -EFBIG if the file is larger than cap, do not truncate. */
}
```

Then build it together with `src/orchard.c`, `src/orchard_json.c` and `src/port_common.c`.
For a bare-metal target without files, implement only `orchard_port_now_ms()`, or skip
the port entirely and pass your own clock function.
