# POSIX example

The example tree in a terminal, with three simulated buttons and five simulated LEDs.
It runs on Linux and QNX, and shows the file-based workflow: the tree is read from
[tree.json](tree.json) when the program starts, and can be reloaded while it runs, so
you can edit the tree and see the effect without rebuilding.

## Build and run

From the repository root:

```sh
cmake -B build && cmake --build build
./build/orchard_demo examples/posix/tree.json
```

For QNX, configure with the SDP toolchain instead (see
[docs/60_porting.md](../../docs/60_porting.md#qnx)).

## Commands

Type a command and Enter:

| input       | effect                                                     |
|-------------|------------------------------------------------------------|
| `0` `1` `2` | toggle that button between pressed and released            |
| `t`         | print every node with the status of its last tick          |
| `r`         | reload `tree.json` (the running tree is halted first)      |
| `q`         | quit                                                       |

The LEDs are printed whenever they change, `*` for on:

```txt
buttons #..  leds .*...
```

## What it does

- Hold button 0: LED 1 blinks fast.
- Hold button 1 (but not button 2): LEDs 2 and 3 are on.
- Otherwise: LED 0 blinks slowly.

[docs/50_tree_format.md](../../docs/50_tree_format.md#worked-example) walks through the tree.
After `0`, the `t` printout shows the blinking branch running and the idle branch halted:

```txt
* RUNNING reactive_fallback
* RUNNING   reactive_sequence
* SUCCESS     condition button 0
* RUNNING     sequence
  SUCCESS       action led_on 1
* RUNNING       wait 100ms
```

`*` marks the nodes ticked during the last tick.

## How it works

[main.c](main.c) is about 200 lines:

- The leaves `button`, `led_on`, `led_off` and `led_toggle` read and write a `struct io`
  that stands in for the hardware. It is passed to every leaf as the `user` pointer.
- `orchard_load_json_file()` reads the file through the POSIX port, into a 4 KiB buffer.
  An invalid file is reported with its line and column, and the program exits.
- `poll()` on stdin with a 10 ms timeout is both the input handling and the tick
  period: `orchard_tick()` runs after every call.

## Building the tree in C instead

```sh
./build/orchard_demo --code
```

builds the same tree with `orchard_build.h`, from
[examples/common](../common), and needs no file. `r` builds it again.
