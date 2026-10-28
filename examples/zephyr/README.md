# Zephyr example

Three buttons and five PWM LEDs driven by [tree.json](tree.json). The tree is compiled
into the image (`generate_inc_file_for_target()` in [CMakeLists.txt](CMakeLists.txt)),
so the example needs no file system.

## Build and flash

From a west workspace that includes orchard (see [docs/porting.md](../../docs/porting.md)):

```sh
west build -b rpi_pico external/orchard/examples/zephyr
west flash
```

The console and shell are on UART0 (GP0 TX, GP1 RX, 115200 baud).

## Wiring (Raspberry Pi Pico)

Each button goes between its pin and GND. The pins use internal pull-ups and are
active low.

| input    | pin           | LED output | pin                |
|----------|---------------|------------|--------------------|
| button 0 | GP17 (pin 22) | LED 0      | GP25 (onboard)     |
| button 1 | GP20 (pin 26) | LED 1      | GP7 (pin 10)       |
| button 2 | GP21 (pin 27) | LED 2      | GP8 (pin 11)       |
|          |               | LED 3      | GP11 (pin 15)      |
|          |               | LED 4      | GP10 (pin 14)      |

The overlay disables spi0, because the board assigns GP16-GP19 to it.

Other boards work if their devicetree defines the aliases `sw0`..`sw2` and
`pwm-led0`..`pwm-led4`. Add `boards/<board>.overlay` for them.

## What it does

- Hold button 0: LED 1 blinks fast.
- Hold button 1 (but not button 2): LEDs 2 and 3 are on.
- Otherwise: LED 0 blinks slowly.

[docs/tree-format.md](../../docs/tree-format.md#worked-example) walks through the tree.

## Shell

Test without wiring by simulating buttons:

```
uart:~$ bt button 0 1      # button 0 pressed (0 = released, hw = read the pin)
uart:~$ bt status          # LED 1 is blinking, so it may show on or off
buttons #..  leds .*...
uart:~$ bt button 0 hw
```

## Building the tree in C instead

```sh
west build -b rpi_pico external/orchard/examples/zephyr -- -DCONFIG_EXAMPLE_TREE_CODE=y
```

builds the same tree with `orchard_build.h`, from
[examples/common/example_tree.c](../common/example_tree.c), shared with the POSIX
example. `tree.json` is then not compiled in, and since nothing calls the JSON loader the
linker drops it: the image is about 3 KB smaller. The behavior and the shell are the
same. See [Building a tree in code](../../docs/api.md#building-a-tree-in-code).

## Loading from a file instead

To edit trees without reflashing, enable a file system (for example LittleFS on the
storage partition) and replace `orchard_load_json()` with:

```c
static char buf[4096];

orchard_load_json_file(&tree, "/lfs1/tree.json", buf, sizeof(buf), &err);
```

The parent project's `app/basic` does this, adds a `bt reload` command, and uploads new
trees over MCUmgr (SMP).
