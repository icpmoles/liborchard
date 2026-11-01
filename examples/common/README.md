# Example tree in C

[example_tree.c](example_tree.c) builds the example tree, the one in
`examples/posix/tree.json` and `examples/zephyr/tree.json`, with C calls instead of
loading the file. Both examples use it as an alternative to their JSON file, so they
share this one copy:

| example | how to use it |
|---------|---------------|
| [POSIX](../posix) | `./build/orchard_demo --code` |
| [Zephyr](../zephyr) | `west build -b rpi_pico external/orchard/examples/zephyr -- -DCONFIG_EXAMPLE_TREE_CODE=y` |

## Why build a tree in C

A tree loaded from a file can change without rebuilding the firmware. A tree built in C
cannot, but in exchange:

- the image needs no file system and no copy of the file
- nothing calls the JSON loader, so the linker drops it. The Zephyr example is about 3 KB
  smaller this way.
- the tree is in the same place as the leaves it uses, and reviewed with them

Mistakes are still reported when the tree is built, with the same messages as the
loader (`unknown leaf name`, `node pool exhausted`, ...), plus a few that only C can
cause, such as using the same node twice.

## Reading the code

The calls nest the same way as the JSON, so each branch of the file has one block:

```c
/* Hold button 0: LED 1 blinks fast */
orchard_new_reactive_sequence(b,
	orchard_new_condition(b, "button", 0),
	orchard_new_sequence(b,
		orchard_new_action(b, "led_on", 1),
		orchard_new_wait(b, 100),
		orchard_new_action(b, "led_off", 1),
		orchard_new_wait(b, 100))),
```

`example_tree_build()` returns 0, or -1 with the reason in `b->err`. It is the only
result to check: a call that fails makes the calls around it fail too.
[Building a tree in code](../../docs/10_api.md#building-a-tree-in-code) describes the API.

The leaf names (`button`, `led_on`, ...) must be registered by the application. Both
examples register the same four, so the same tree works on both.
