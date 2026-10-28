# Orchard documentation

- [Tree format](tree-format.md): the JSON file, every node type, and how ticks flow
- [C API](api.md): setting up a tree, writing leaves, ticking, reporting status
- [Platforms](porting.md): Zephyr, POSIX (Linux, QNX), and adding a new port
- [Serialization formats](serialization.md): why JSON, and what to use instead on small targets
- [SMP group](smp.md): read the tree and its live status from a host over MCUmgr

Examples:

- [examples/zephyr](../examples/zephyr): Raspberry Pi Pico, 3 buttons and 5 PWM LEDs,
  tree compiled into the image
- [examples/posix](../examples/posix): the same tree in a terminal, buttons simulated from stdin
