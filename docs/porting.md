# Platforms

The core (`src/orchard.c`, `src/orchard_json.c`) is C99 and uses only `<string.h>`,
`<stdint.h>`, `<stdbool.h>` and `<stddef.h>`. The rest is in two small port files that
provide the functions in `orchard_port.h`:

| function                   | used by                   |
|----------------------------|---------------------------|
| `orchard_port_now_ms()`    | `wait` nodes, through the `now_ms` pointer in `orchard_init()` |
| `orchard_port_read_file()` | `orchard_load_json_file()` (in `src/port_common.c`) |

Both are optional: pass your own clock to `orchard_init()` and load with
`orchard_load_json()`, and you need no port at all.

## Zephyr

`src/port_zephyr.c` uses `k_uptime_get_32()` and the native file system API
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

```
CONFIG_ORCHARD=y
CONFIG_FILE_SYSTEM=y   # only for orchard_load_json_file()
```

Without `CONFIG_FILE_SYSTEM`, `orchard_port_read_file()` returns `-ENOTSUP`, and you
load trees from memory (see [examples/zephyr](../examples/zephyr)).

## POSIX (Linux, QNX)

`src/port_posix.c` uses `clock_gettime(CLOCK_MONOTONIC)` and `open()`/`read()`/`close()`.
It is POSIX.1-2008 with no extensions, so it builds with glibc (Ubuntu 24.04), musl and
QNX Neutrino.

```sh
cmake -B build && cmake --build build
```

This builds `liborchard.a` and the `orchard_demo` example. Set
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

Use `gcc_ntox86_64` for an x86-64 target. The QNX build has not been tested yet.

Zephyr's own POSIX layer (`CONFIG_POSIX_API`) is not a supported target for
`port_posix.c`. Use `port_zephyr.c` on Zephyr.

## Adding a port

Create `src/port_<os>.c` with:

```c
#include <orchard/orchard_port.h>

uint32_t orchard_port_now_ms(void)
{
	/* monotonic milliseconds, may wrap */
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
