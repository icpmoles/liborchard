# Zephyr example

Three buttons and five LEDs driven by [tree.json](tree.json). The tree is compiled
into the image (`generate_inc_file_for_target()` in [CMakeLists.txt](CMakeLists.txt)),
so the example needs no file system.

## Build and flash

From a west workspace that includes orchard (see [docs/60_porting.md](../../docs/60_porting.md)):

```sh
west build -b rpi_pico external/orchard/examples/zephyr
west build -b stm32_min_dev@blue external/orchard/examples/zephyr    # blue pill
west flash
```

The console and shell are on UART0 (GP0 TX, GP1 RX, 115200 baud) on the Pico, and on
USART1 (PA9 TX, PA10 RX, 115200 baud) on the blue pill.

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

## Wiring (STM32 blue pill)

`stm32_min_dev@blue`, an STM32F103C8 with 64 KB of flash and 20 KB of RAM. Buttons as on
the Pico, between the pin and GND. Each LED goes from its pin to GND through a resistor.

| input    | pin | LED output | pin |
|----------|-----|------------|-----|
| button 0 | PB3 | LED 0      | PA0 |
| button 1 | PB4 | LED 1      | PA1 |
| button 2 | PB5 | LED 2      | PA2 |
|          |     | LED 3      | PA3 |
|          |     | LED 4      | PA4 |

- The LEDs are plain GPIOs: PA4 has no timer channel, and the example only switches LEDs
  fully on or off. LED 0 replaces the onboard LED (PC13).
- PB3 and PB4 are JTAG pins, so the overlay turns JTAG off (`swj-cfg = "jtag-disable"`).
  SWD on PA13/PA14 still works for flashing and debugging.
- The overlay disables adc1 (PA0), usart2 (PA2, PA3) and spi1 (PA4-PA7), which the board
  assigns to the LED pins.
- [boards/stm32_min_dev_stm32f103x8_blue.conf](boards/stm32_min_dev_stm32f103x8_blue.conf)
  builds with `-Oz` (`CONFIG_SIZE_OPTIMIZATIONS_AGGRESSIVE`), leaves the blackboard and
  subtrees out of the library, which tree.json does not use (see
  [Leaving out features](../../docs/60_porting.md#leaving-out-features)), and turns off
  the shell commands the example does not need (`devmem`, `kernel`, wildcards,
  `resize`). The image takes about 46 KB of flash (70%) and 10 KB of RAM.

## Other boards

Other boards work if their devicetree defines the aliases `sw0`..`sw2` and, for each LED
N from 0 to 4, `pwm-ledN` (a PWM channel) or `ledN` (a GPIO). PWM is used when both
exist. Add `boards/<board>.overlay` for them.

## What it does

- Hold button 0: LED 1 blinks fast.
- Hold button 1 (but not button 2): LEDs 2 and 3 are on.
- Otherwise: LED 0 blinks slowly.

[docs/50_tree_format.md](../../docs/50_tree_format.md#worked-example) walks through the tree.

## Shell

Test without wiring by simulating buttons:

```txt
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
same. See [Building a tree in code](../../docs/10_api.md#building-a-tree-in-code).

## Loading from a file instead

To edit trees without reflashing, enable a file system (for example LittleFS on the
storage partition) and replace `orchard_load_json()` with:

```c
static char buf[4096];

orchard_load_json_file(&tree, "/lfs1/tree.json", buf, sizeof(buf), &err);
```

The parent project's `app/basic` does this, adds a `bt reload` command, and uploads new
trees over MCUmgr (SMP).
