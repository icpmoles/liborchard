# Leaves in WebAssembly

With `CONFIG_ORCHARD_WASM` a Zephyr application loads leaf types at run time: each leaf
file (`<leaf name>.leaf`, see [Leaf files](#leaf-files)) in a directory of its file
system is one leaf, written in C, C++ or AssemblyScript, compiled to WebAssembly, and run
by [WAMR](https://github.com/bytecodealliance/wasm-micro-runtime)'s interpreter. A bare
`.wasm` loads too, and an `.aot` file precompiled for the device's CPU runs as native
code (see [Precompiling with wamrc](#precompiling-with-wamrc-aot)). The device adds the
leaves to its catalog, so a host sees them with the
firmware's own, and trees use them like any other leaf. No firmware update is needed.

## Writing a leaf

A leaf is one C file that includes [`wasm/orchard_leaf.h`](../wasm/orchard_leaf.h). It
has no C library and no OS: it gets what it needs from the device through the functions
the header declares.

```c
#include "orchard_leaf.h"

/* RUNNING for "ticks" ticks, then SUCCESS; writes the ticks so far to "out" */
static enum orchard_status count(int32_t arg, uint32_t *state)
{
	*state += 1;
	orchard_out_int((int32_t)*state);
	return *state >= (uint32_t)orchard_param(0) ? ORCHARD_SUCCESS : ORCHARD_RUNNING;
}

ORCHARD_LEAF_DEFINE(1000, "count", ORCHARD_ACTION, "RUNNING for a number of ticks, then SUCCESS.",
		    count,
		    ORCHARD_ARG(ORCHARD_DEFAULT(0)),
		    ORCHARD_PARAM("ticks", ORCHARD_DEFAULT(10), ORCHARD_RANGE(1, 100000)),
		    ORCHARD_OUT(ORCHARD_DOC("ticks so far")))
```

- The callback is a C leaf's (`orchard_leaf_fn` without `user`): `arg` is the node's
  argument, `state` 32 bits of per-node scratch, zeroed when the node starts.
- `ORCHARD_LEAF_DEFINE` gives the leaf's model as the catalog has it (protocol §4.5): a
  stable id, a name, the kind (`ORCHARD_ACTION` or `ORCHARD_CONDITION`), a doc, and the
  ports: the argument first, up to 6 parameters (`ORCHARD_PARAM`, `ORCHARD_PARAM_BOOL`,
  read with `orchard_param(i)` in declaration order) and at most one `ORCHARD_OUT`.
- Device functions: `orchard_param()`, `orchard_now_ms()` (the tick's time),
  `orchard_random()` (the tree's seeded generator), `orchard_log()`,
  `orchard_out_int()` / `_bool()` / `_float()`, and `orchard_hw_get()` /
  `orchard_hw_set()`, which address an item of a hardware group of the catalog (the LEDs,
  the buttons). The application decides what the values mean (app/basic: an LED is 0
  off, 1 on, 2 to 1000 a brightness in per mille).
- Global variables are shared by every node of the leaf. A tick must not wait: return
  `ORCHARD_RUNNING` and look again on the next tick. A tick that runs more than
  `CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT` instructions fails.

Examples: [`wasm/examples/count.c`](../wasm/examples/count.c),
[`wasm/examples/chase.c`](../wasm/examples/chase.c) (an LED chase for app/basic).

## Compiling

Any clang with the WebAssembly target, without a C library:

```sh
clang --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -nostdlib -I wasm -c -o count.o count.c
wasm-ld --no-entry --strip-all --export=__heap_base --export=__data_end -z stack-size=1024 \
        -o count.wasm count.o
```

`wasm-ld` comes with lld, and with the Zephyr SDK (`llvm/bin`). The tree editor
compiles leaves in the browser the same way (clang 22 from `@yowasp/clang`), and
`mage leaf <file.c>` does it from the workspace. A leaf is about 1 KiB.

## Writing a leaf in C++

The same header and macros work in C++20. The C macros rely on compound literals and
designated initializers in any order, which C++ does not have, so in C++ the header builds
the same `struct orchard_leaf_info` with `constexpr` functions, at compile time. A string
too long for its field, or more than 8 ports, fails the build. The C examples compile
unchanged as C++.

```sh
clang++ --target=wasm32 -mcpu=mvp -mbulk-memory -msign-ext -O2 -nostdlib -std=c++20 \
        -fno-exceptions -fno-rtti -fno-threadsafe-statics -I wasm -c -o breathe.o breathe.cpp
wasm-ld ...   # as for C
```

There is no C++ library at run time: no `new` (the link fails on `operator new`),
exceptions or RTTI. Classes, templates, `constexpr`, lambdas and namespaces work.
Constructors of global objects run when the device first calls `orchard_leaf_info`: a
module without an entry point has no one else to call them. The callback can live in an
anonymous namespace. Example: [`wasm/examples/breathe.cpp`](../wasm/examples/breathe.cpp)
(an LED fading in and out, with its brightness curve computed by the compiler). The
editor compiles C++ with the same toolchain as C (`clang++`), so it downloads nothing more,
and `mage leaf <file.cpp>` uses `$CXX` (default `clang++`).

## Writing a leaf in AssemblyScript

[AssemblyScript](https://www.assemblyscript.org) is a TypeScript-like language compiled
to WebAssembly. [`wasm/orchard.ts`](../wasm/orchard.ts) is the counterpart of
`orchard_leaf.h`: the compiler takes it as a library (`--lib`), so what it exports is
global in the leaf and the leaf imports nothing. The leaf exports the two functions the
device calls:

```ts
export function orchard_leaf_info(): Leaf {
  return defineLeaf(1002, "count_as", Kind.Action, "RUNNING for a number of ticks, then SUCCESS.")
    .arg().default(0).doc("unused")
    .param("ticks").default(10).range(1, 100000).doc("ticks to run")
    .out().doc("ticks so far");
}

export function orchard_tick(arg: i32, state: u32): i64 {
  state += 1;
  orchard_out_int(state);
  return result(state >= <u32>orchard_param(0) ? Status.Success : Status.Running, state);
}
```

- `defineLeaf()` writes the same `struct orchard_leaf_info` the C macro does, in a static
  buffer; the port methods (`arg`, `param`, `paramBool`, `out`) and the constraints
  (`default`, `range`, `min`, `max`, `hw`, `unit`, `doc`) apply as in C, to the port
  declared last. `result(status, state)` packs what `orchard_tick` returns.
- The device's functions have their C names (`orchard_param`, `orchard_log`...).
  `orchard_log` takes a string and converts it to UTF-8; `orchard_log_int(msg, v)` adds a
  number.
- **A leaf must not allocate**: no `new`, arrays, or strings built with `+` or templates.
  The allocator grows the memory, and WAMR then keeps a whole 64 KiB page for the module,
  more than app/basic has for all its leaves. The build fails if the leaf allocates.
  Keep data in globals, `memory.data()` buffers or the node's `state`; string literals
  are static and fine.
- Characters outside the BMP (emoji) in names and docs become `?`.

Compile with asc 0.28 and the transform
[`wasm/orchard-asc.mjs`](../wasm/orchard-asc.mjs), which exports `__heap_base` and
`__data_end` (wasm-ld does this for C; without them WAMR keeps the 64 KiB page) and
refuses allocating leaves:

```sh
asc count_as.ts --lib wasm/orchard.ts --transform $PWD/wasm/orchard-asc.mjs \
    --runtime stub --noAssert --use abort= -O3 --memoryBase 8 --disable nontrapping-f2i \
    -o count_as.wasm
```

`--runtime stub --use abort=` keep the allocator and the `env.abort` import out,
`--memoryBase 8` puts the static data at the bottom of the memory (1024 by default),
and `-O3` inlines enough that the leaf fits the 1 KiB interpreter stack. The tree editor
compiles AssemblyScript in the browser the same way, and `mage leaf <file.ts>` does it
from the workspace. A leaf is about 1.5 to 2.5 KiB and costs the device about as much
RAM as a C one. Examples: [`wasm/examples/count_as.ts`](../wasm/examples/count_as.ts),
[`wasm/examples/chase_as.ts`](../wasm/examples/chase_as.ts).

## Leaf files

A leaf goes to the device as one file named after it, `chase.leaf`: the module, metadata
for hosts (name, id, build time, tool) and the source it was compiled from, compressed
(protocol specification §4.9.1):

```
55799({0: 1, 1: h'<the .wasm>', 2: {0: "chase", 1: 1001, 2: built, 3: tool}, 3: <source>})
```

- **One copy of the source, next to its module.** One upload and one CRC, so the source
  cannot drift from the module it built. Trees on the device no longer carry sources: a
  host retrieving a tree reads them from the leaf files of the leaves it uses. Trees
  saved to a host's disk still carry them (§5.6.1), so they move as projects.
- **Only the module takes RAM.** The keys are in order with definite lengths, so the
  module's byte string starts at most 12 bytes into the file. The device reads the first
  16 bytes ([`orchard_wasm_leaf_file()`](../include/orchard/orchard_wasm.h)), then only
  the module; metadata and source stay in flash.
- **One flash block.** `chase` (1194 bytes of module, 873 of deflated source) makes a
  2.1 KB file, one 4 KiB block of the RP2040's littlefs. A directory per leaf with two
  files would take four blocks, and the file system group cannot create directories.
- **Named after the leaf**, so a new version replaces the old file. The device refuses
  a leaf file whose name is not its module's leaf name.

The tree editor sends leaf files, and opens them again (its own, `mage leaf`'s, the
device's). From the workspace:

```sh
mage leaf external/orchard/wasm/examples/chase.c      # chase.wasm and chase.leaf
python3 external/orchard/scripts/orchard_leaf.py pack chase.wasm --source chase.c \
    --name chase --id 1001                              # chase.leaf
python3 external/orchard/scripts/orchard_leaf.py show chase.leaf
python3 external/orchard/scripts/orchard_leaf.py source chase.leaf > chase.c
```

`mage leaf` and `orchard_leaf.py` name the file after the source file and leave the
metadata's name and id out unless told: they do not run the module to read its model.

**Precompiled leaf files.** Key 1 can hold an AOT module made by `wamrc` (see
[Precompiling with wamrc](#precompiling-with-wamrc-aot)) instead of the bytecode; the
device tells them apart by their first bytes and runs the AOT module as native code. Key 4
then keeps the bytecode it was compiled from, and metadata key 4 the `wamrc` options:
hosts read the leaf's model from the bytecode (they cannot run AOT code) and can compile it
again for another CPU. The device never reads key 4, so it costs flash, not RAM: a
precompiled `probe` is 4.7 KB (2548 bytes of Cortex-M0+ code, 1352 of bytecode, the
source), two blocks.

```sh
WAMRC=build/wamrc/wamrc AOT="--target=thumbv6m --target-abi=eabi --cpu=cortex-m0plus" \
    mage leaf external/orchard/wasm/examples/chase.c    # chase.aot, chase.leaf with both
python3 external/orchard/scripts/orchard_leaf.py pack chase.wasm --source chase.c \
    --wamrc="--target=thumbv6m --target-abi=eabi --cpu=cortex-m0plus"   # or --aot chase.aot
python3 external/orchard/scripts/orchard_leaf.py wasm chase.leaf > chase.wasm
```

A firmware without `CONFIG_ORCHARD_WASM_AOT` refuses a precompiled leaf file ("AOT
module: this firmware runs bytecode only"), and one for another CPU refuses it with
WAMR's reason. The tree editor cannot run `wamrc`: it opens precompiled leaf files and
sends them as they are, and **Open…** of an `.aot` attaches it to the current build.
Compiling again drops the AOT module, which no longer matches.

## Precompiling with wamrc (AOT)

WAMR's ahead-of-time compiler `wamrc` turns a leaf's `.wasm` file into an `.aot` file:
native code for one CPU, which the device runs without the interpreter. With
`CONFIG_ORCHARD_WASM_AOT` the scan loads `*.aot` files next to `*.wasm` ones; the leaf,
its model and the catalog are the same, whatever language the leaf was written in.

```sh
# RP2040 (app/basic)
wamrc --target=thumbv6m --target-abi=eabi --cpu=cortex-m0plus --size-level=3 \
      -o chase.aot chase.wasm
# native_sim/native/64
wamrc --target=x86_64 -o chase.aot chase.wasm
```

Other CPUs: `wamrc --target=list` and `--cpu=list` give the choices; match the
firmware's ABI (`--target-abi=eabihf` with a hard-float Cortex-M build).

- **One file per target**: an `.aot` file runs only on the CPU it was compiled for, and
  only with a runtime of the same AOT version: `wamrc` must come from the WAMR the
  firmware is built with. A mismatch is refused at load time, with WAMR's reason in the
  scan result. Keep the `.wasm` as the portable form; the tree editor sends `.wasm`.
- **No tick limit**: AOT code is not instruction metered, so
  `CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT` does not apply. A leaf that loops forever stops
  the tree. Precompile leaves you trust.
- **No XIP**: the device reads the file into RAM, so a module made with
  `--enable-indirect-mode` would gain nothing; it is refused.
- **Memory**: the file stays in the runtime heap while the module is loaded (WAMR's
  `wasm_binary_freeable` would copy the data segments, but it applies the flag to an AOT
  module only after loading, so they still point into the file), and the code is copied
  to executable memory, also from the heap. An `.aot` file is about twice its `.wasm`
  (probe: 1352 B to 2548 B on Cortex-M0+), and a loaded module takes about as much heap
  as an interpreted one. The runtime's AOT loader adds about 38 KiB of flash on the
  RP2040.
- **Executable RAM**: the WAMR platform for Zephyr clears the MPU's XN bits on Cortex-M
  boards with `CONFIG_ARM_MPU`; the RP2040 has the MPU off and runs from SRAM. On
  `native_sim` orchard maps executable host memory for the code
  ([`src/orchard_wasm_host.c`](../src/orchard_wasm_host.c)).
- **Speed**: an AOT tick is native code, without the interpreter's dispatch. It pays off
  for leaves that compute (filters, curves, math); for leaves that read a pin and return,
  the interpreter is fast enough and the `.wasm` stays portable.

`wamrc` needs LLVM. The WAMR module builds it against an installed LLVM (tested with
LLVM 21's `llvm-config --cmakedir`) in a few minutes:

```sh
cmake -S modules/wasm-micro-runtime/wamr-compiler -B build/wamrc \
      -DWAMR_BUILD_WITH_CUSTOM_LLVM=1 -DLLVM_DIR=$(llvm-config --cmakedir) \
      -DCMAKE_BUILD_TYPE=Release
cmake --build build/wamrc
```

or against its own LLVM with `wamr-compiler/build_llvm.sh` (an hour). There is no
`wamrc` in the browser, so the tree editor does not precompile.

## Leaves in machine code (LLEXT)

With `CONFIG_ORCHARD_LLEXT` the same leaf source also builds as machine code for the
firmware, a Zephyr [loadable extension](https://docs.zephyrproject.org/latest/services/llext/index.html):
`orchard_leaf.h` compiles without the WebAssembly attributes, the leaf calls the device
functions by their C names (the firmware exports `orchard_param`, `orchard_hw_set`... with
`EXPORT_SYMBOL`), and exports `orchard_leaf_info` and `orchard_tick` with
`LL_EXTENSION_SYMBOL`. The device links it when it loads it (`llext_load()`, from a buffer
it frees), runs its constructors (`llext_bringup()`), reads its model as for bytecode and
calls `orchard_tick` directly: a tick costs what a C leaf of the firmware costs.

```
CONFIG_LLEXT=y
CONFIG_LLEXT_HEAP_SIZE=16      # KiB: the extensions' code and data
CONFIG_ORCHARD_LLEXT=y
```

and, in the application's `CMakeLists.txt`, one line per leaf:

```cmake
orchard_llext_leaf(chase SOURCE path/to/chase.c ID 1001 [WASM chase.wasm])
```

builds `build/.../leaves/chase.llext` with the firmware's compiler and flags
(`add_llext_target()`, `-mlong-calls` on ARM so the code in RAM reaches the firmware in
flash), and packs `chase.leaf` (§4.9.1): the extension in key 1, its source, the target
(`"llext rpi_pico/rp2040/mcuboot"`) and, with `WASM`, the bytecode of the same leaf in key 4
for hosts. Upload it like any leaf file; a bare `.llext` loads too.
`app/basic/llext.conf` does this for `chase` on the RP2040.

- **Trusted code only.** An extension runs in the tree's thread with the firmware's
  privileges: no sandbox, no instruction budget. A leaf that loops stops the tree, one
  that writes through a bad pointer can crash the device. Use the bytecode for leaves
  from elsewhere.
- **Tied to the firmware's CPU and ABI**, not to one build: symbols are linked by name at
  load time. Firmware without `CONFIG_ORCHARD_LLEXT` refuses it ("machine code: this
  firmware has no LLEXT leaves"), and a file that is not an extension for this firmware is
  refused with LLEXT's error.
- **Compiler helpers.** An extension calls only what the firmware exports. Plain C needs
  more than the device functions: the Cortex-M0+ has no divide instruction (`chase.c`'s
  `%` is a call to `__aeabi_uidivmod`), 64-bit arithmetic and floating point without an
  FPU are calls too. With `CONFIG_ORCHARD_LLEXT` on ARM the firmware exports these ARM EABI
  helpers ([`src/orchard_llext_aeabi.c`](../src/orchard_llext_aeabi.c), under 1 KiB of
  flash on the RP2040); Zephyr exports `memcpy`, `memset` and their `__aeabi_` forms. An
  extension needing anything else is refused at load time (LLEXT error -61, `ENODATA`);
  `nm -u leaf.llext` lists what it needs.
- **Executable RAM.** The LLEXT heap must be executable. On Cortex-M with the MPU and XIP,
  Zephyr maps RAM execute-never, so `CONFIG_ORCHARD_LLEXT` needs `CONFIG_ARM_MPU=n`; the
  RP2040 runs with the MPU off.
- **Cost on the RP2040** (app/basic): about 24 KiB of flash for LLEXT and 18 KiB of RAM
  with a 16 KiB heap. `chase` is a 2.3 KB extension.
- **Builds**: the editor cannot build extensions (its clang only targets WebAssembly). It
  opens leaf files that carry one, marks them **LLEXT**, and sends them as they are; an
  `.llext` opened with **Open…** is attached to the current build.

Tested on the RP2040 (app/basic with `llext.conf`: `chase` as an extension runs for
`count × laps × step` ms, 2322 ms for 2250, 426 for 400) and under QEMU (mps2/an385,
Cortex-M3, `tests/protocol/llext_run.py`): a C and a C++
leaf load next to a bytecode leaf with the same model, run and call every device function,
C++ constructors run, twelve rescans do not exhaust the LLEXT heap, a broken extension is
refused, and a bare `.llext` loads.

```sh
west build -b mps2/an385 tests/protocol -d build/protocol-llext \
    -- -DEXTRA_CONF_FILE="wasm.conf;llext.conf"
python3 tests/protocol/llext_run.py build/protocol-llext
```

## Loading

Upload the file into the leaves directory with the MCUmgr file system group, then ask
for a scan with the SMP command `leaves` (9): the device loads every module of the
directory, rebuilds its catalog and reloads the running tree. It also scans at boot.
Files are `*.leaf`, bare `*.wasm`, `*.aot` with `CONFIG_ORCHARD_WASM_AOT` and `*.llext`
with `CONFIG_ORCHARD_LLEXT`, loaded in name order. A module is refused (and reported, with why) if it is not a valid leaf, if
its id or name is already used by the firmware or another module, if a leaf file is not
named after its leaf or has another version, or if the runtime is full.

`leaves` with `{"delete": "chase.leaf"}` deletes a file and scans again (the file system
group cannot delete): the device removes it while no module is loaded. A running tree
that used the leaf fails to reload, and the store falls back to the last good tree. From
C, `orchard_wasm_request_delete()`.

## Setting it up

```
CONFIG_WAMR=y
CONFIG_WAMR_AOT=n
CONFIG_WAMR_LIBC_BUILTIN=n
CONFIG_ORCHARD_WASM=y
```

For `.aot` files add `CONFIG_WAMR_AOT=y` (it sets `CONFIG_ORCHARD_WASM_AOT`); with
`CONFIG_WAMR_INTERP=n` the device runs only `.aot` files, and saves the interpreter's flash.

To bound the ticks of interpreted leaves, `set(WAMR_BUILD_INSTRUCTION_METERING 1)` in the application's
`CMakeLists.txt` before `find_package(Zephyr)`. Then, in the thread that ticks the tree:

```c
#include <orchard/orchard_wasm.h>

static const struct orchard_wasm_config wasm = {
	.tree = &tree,
	.leaves = leaves,                  /* the table given to orchard_init() */
	.num_leaves = ARRAY_SIZE(leaves),
	.base = &orchard_app_catalog,      /* the generated catalog */
	.dir = "/lfs1/leaves",
	.hw_get = hw_get,                  /* optional */
	.hw_set = hw_set,
};
/* the store serves the catalog with the WebAssembly leaves */
static const struct orchard_store_config store = {.catalog = &orchard_wasm_catalog, ...};

orchard_wasm_init(&wasm);              /* after orchard_init_leaves(), lock held */
orchard_store_init(&store);
for (;;) {
	orchard_wasm_poll();               /* scans asked for over SMP */
	orchard_store_poll();
	orchard_tick(&tree);
}
```

| Kconfig | default | |
|---|---|---|
| `CONFIG_ORCHARD_WASM_MAX_LEAVES` | 4 | modules loaded at once |
| `CONFIG_ORCHARD_WASM_HEAP_SIZE` | 32768 | the runtime's memory: about 10 KiB per module measured on 64-bit native_sim, less on a 32-bit CPU |
| `CONFIG_ORCHARD_WASM_STACK_SIZE` | 1024 | interpreter stack of each module |
| `CONFIG_ORCHARD_WASM_MAX_FILE` | 16384 | largest module |
| `CONFIG_ORCHARD_WASM_CATALOG_SIZE` | 4096 | the catalog with the modules' leaves |
| `CONFIG_ORCHARD_WASM_INSTRUCTION_LIMIT` | 100000 | per tick, with instruction metering (interpreter only) |
| `CONFIG_ORCHARD_WASM_AOT` | y with `CONFIG_WAMR_AOT` | also load `.aot` files |

On the RP2040 (app/basic) the runtime adds about 90 KiB of flash and, with a 40 KiB
heap, about 55 KiB of RAM.

## Tests

`tests/protocol/wasm_run.py` runs the native_sim build of `tests/protocol` with
`wasm.conf`: it uploads the modules of `tests/data/wasm`, scans, checks the results, the
catalog the device serves, trees using the leaves, the instruction limit, a leaf in
AssemblyScript (`probe_as.ts`, the same model as `probe.c`), a rescan and a reboot.
`tests/data/wasm/build.sh` rebuilds the modules (C with clang, C++ with clang++,
AssemblyScript with the editor's asc). `probe_cpp.cpp` is `probe.c` in C++; the editor's
unit tests check that its model is probe's and that its global constructors ran.

```sh
west build -b native_sim/native/64 tests/protocol -d build/protocol-wasm -- -DEXTRA_CONF_FILE=wasm.conf
python3 tests/protocol/wasm_run.py build/protocol-wasm
```

`tests/protocol/aot_run.py` runs the build with `aot.conf` as well (interpreter and AOT):
it compiles `probe.wasm` with `$WAMRC` for x86_64 and checks that `probe.aot` loads next
to a `.wasm` module, has probe's model, runs a tree, unloads without leaking on a rescan
and loads again after a reboot, and that modules for another CPU and XIP modules are
refused. `wasm_run.py` passes on that build too.

```sh
west build -b native_sim/native/64 tests/protocol -d build/protocol-aot \
    -- -DEXTRA_CONF_FILE="wasm.conf;aot.conf"
WAMRC=build/wamrc/wamrc python3 tests/protocol/aot_run.py build/protocol-aot
```
