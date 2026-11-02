# Zephyr blink example

The smallest Zephyr example: the board's `led0` blinks, on for 500 ms and off for 500 ms.
[tree.json](tree.json) is a sequence of four nodes:

\orchardtree tree.json "led_on, wait 500 ms, led_off, wait 500 ms. The sequence succeeds after the second wait, and the next tick starts it over."

The two leaves in [src/main.c](src/main.c) only switch the LED and the `wait` nodes do
the timing: no threaded leaves, no blackboard. The tree is compiled into the image, as in
the [Zephyr example](../zephyr/README.md).

[prj.conf](prj.conf) leaves out the parts of the library the tree does not use, the
blackboard and subtrees (see
[Leaving out features](../../docs/60_porting.md#leaving-out-features)), and has no shell.
On the STM32 blue pill the image is about 22 KB, a third of its flash; the library is about
4 KB of it.

## Build and flash

Any board with an `led0` devicetree alias:

```sh
west build -b rpi_pico external/orchard/examples/blink_naive
west build -b stm32_min_dev@blue external/orchard/examples/blink_naive   # PC13
west flash
```

To blink a different pattern, change the `ms` of the waits, or add more `led_on`,
`led_off` and `wait` nodes to the sequence, and build again.
