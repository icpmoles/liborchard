# C++ example

The example tree driving a simulated board from C++11. Orchard is a C library, and its
headers declare everything inside `extern "C"`, so a C++ program includes them and links
against it directly, without a wrapper. This example shows the few things to get right
on the C++ side.

## Build and run

From the repository root, with a C++ compiler installed:

```sh
cmake -B build && cmake --build build
./build/orchard_cpp_demo examples/posix/tree.json
ctest --test-dir build
```

CMake builds this example only when it finds a C++ compiler, so a C-only toolchain still
builds the library and the C examples. `ctest` runs it as a test.

The program does not read the keyboard. It plays a fixed timeline of button presses on a
simulated clock, so a run takes no time and always prints the same output:

```
  1200 ms  button 0 pressed
  1200 ms  leds **...
  1300 ms  leds *....
  ...
  2200 ms  button 1 pressed
  2200 ms  leds *.**.
  2600 ms  button 2 pressed
  2600 ms  leds *....
```

Each branch of [the tree](../posix/tree.json) gets its turn: button 0 blinks LED 1,
button 1 turns on LEDs 2 and 3 until button 2 blocks it, and LED 0 blinks as a heartbeat
the rest of the time. At the end it prints the tree with the status of the last tick.

## How it works

[main.cpp](main.cpp) is about 170 lines.

**Leaves are member functions.** `Board` holds the simulated buttons and LEDs, and
its methods `button()`, `led_on()`, `led_off()` and `led_toggle()` are the leaves.
Orchard calls plain functions, `orchard_status fn(void *user, int32_t arg, uint32_t *state)`,
so a small template adapts each method:

```cpp
template <orchard_status (Board::*Fn)(int32_t, uint32_t *)>
orchard_status leaf(void *user, int32_t arg, uint32_t *state) noexcept
{
	try {
		return (static_cast<Board *>(user)->*Fn)(arg, state);
	} catch (const std::exception &e) {
		return ORCHARD_FAILURE;
	}
}

const orchard_leaf_def leaves[] = {
	{"button", leaf<&Board::button>},
	{"led_on", leaf<&Board::led_on>},
};
```

The `Board` is the `user` pointer given to `orchard_init()`, so each leaf finds its object
without globals. Captureless lambdas work too: the example passes one to `orchard_print()`.

**Exceptions stop at the leaf.** `orchard_tick()` is C code. An exception thrown through
it would skip updating the node statuses and leave the tree inconsistent, so the adapter
catches everything and the leaf fails instead. The leaves use `std::array::at()`, which
throws for an index out of range: a tree file with `"arg": 9` for an LED makes that leaf
fail, and the rest of the tree goes on.

**A custom clock.** `orchard_init()` takes any `uint32_t (*)(void)` as the clock for
`wait` nodes. The example passes a function that reads the simulated time, so a 500 ms
wait takes 50 iterations of the loop and no real time. On a real target pass
`orchard_port_now_ms`.

**No heap.** The node pool and the file buffer are `std::array`s with static storage,
passed to orchard with `.data()` and `.size()`.

See [Using from C++](../../docs/api.md#using-from-c) for the rules in general.
