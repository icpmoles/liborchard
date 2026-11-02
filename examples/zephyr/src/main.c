/*
 * SPDX-License-Identifier: MIT
 *
 * Zephyr example: buttons (sw0..sw2) and LEDs driven by the behavior tree in
 * tree.json, which is compiled into the image. Each LED is a PWM channel
 * (alias pwm-ledN) or, if the board has no such alias, a GPIO (alias ledN). With
 * CONFIG_EXAMPLE_TREE_CODE=y the same tree is built in C instead.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <zephyr/shell/shell.h>
#include <stdlib.h>
#include <string.h>

#include <orchard/orchard.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_port.h>

#define NUM_LED 5
#define NUM_BUTTON 3
#define TICK_MS 10

#ifdef CONFIG_EXAMPLE_TREE_CODE
#include "example_tree.h"
#else
/* Generated from tree.json by CMakeLists.txt */
static const char tree_json[] = {
#include "tree.json.inc"
};
#endif

/* The LEDs only go fully on or off, so a GPIO does as well as a PWM channel */
struct led {
	bool is_pwm;
	union {
		struct pwm_dt_spec pwm;
		struct gpio_dt_spec gpio;
	};
};

#define LED_IS_PWM(idx) DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(pwm_led##idx))

#define CHECK_LED(idx, _)                                                                  \
	BUILD_ASSERT(LED_IS_PWM(idx) || DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(led##idx)),       \
		     "Unsupported board: neither pwm-led" STRINGIFY(idx) " nor led" STRINGIFY(idx) \
		     " devicetree alias is defined")

LISTIFY(NUM_LED, CHECK_LED, (;));

#define LED_INIT(idx, _)                                                                   \
	COND_CODE_1(LED_IS_PWM(idx),                                                       \
		    ({.is_pwm = true, .pwm = PWM_DT_SPEC_GET(DT_ALIAS(pwm_led##idx))}),     \
		    ({.is_pwm = false, .gpio = GPIO_DT_SPEC_GET(DT_ALIAS(led##idx), gpios)}))

static const struct led leds[] = {LISTIFY(NUM_LED, LED_INIT, (, ))};

#define SETUP_BUTTON(idx, _)                                                               \
	BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(sw##idx)),                           \
		     "Unsupported board: sw" STRINGIFY(idx) " devicetree alias is not defined"); \
	static const struct gpio_dt_spec button##idx = GPIO_DT_SPEC_GET(DT_ALIAS(sw##idx), gpios)

LISTIFY(NUM_BUTTON, SETUP_BUTTON, (;));

#define BUTTON_REF(i, _) &button##i
static const struct gpio_dt_spec *const buttons[] = {LISTIFY(NUM_BUTTON, BUTTON_REF, (, ))};

/* Shell override per button: -1 reads the pin, 0/1 force released/pressed */
#define BUTTON_HW -1
static atomic_t button_override[NUM_BUTTON] = {
	[0 ... NUM_BUTTON - 1] = ATOMIC_INIT(BUTTON_HW),
};

/* Written by the tree thread only, read by the shell */
static bool led_state[NUM_LED];

static bool button_pressed(int32_t id)
{
	atomic_val_t ov = atomic_get(&button_override[id]);

	if (ov != BUTTON_HW) {
		return ov != 0;
	}
	return gpio_pin_get_dt(buttons[id]) > 0;
}

static int led_write(const struct led *led, bool on)
{
	if (led->is_pwm) {
		return pwm_set_pulse_dt(&led->pwm, on ? led->pwm.period : 0);
	}
	return gpio_pin_set_dt(&led->gpio, on);
}

static bool led_ready(const struct led *led)
{
	if (led->is_pwm) {
		return pwm_is_ready_dt(&led->pwm);
	}
	return gpio_is_ready_dt(&led->gpio) &&
	       gpio_pin_configure_dt(&led->gpio, GPIO_OUTPUT_INACTIVE) == 0;
}

static void led_set(int32_t id, bool on)
{
	if (led_state[id] == on) {
		return;
	}
	if (led_write(&leds[id], on) == 0) {
		led_state[id] = on;
	}
}

/* Leaves, referenced by name from tree.json */

static enum orchard_status leaf_button(void *user, int32_t arg, uint32_t *state)
{
	if (arg < 0 || arg >= NUM_BUTTON) {
		return ORCHARD_FAILURE;
	}
	return button_pressed(arg) ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static enum orchard_status leaf_led(int32_t arg, int value)
{
	if (arg < 0 || arg >= NUM_LED) {
		return ORCHARD_FAILURE;
	}
	led_set(arg, value < 0 ? !led_state[arg] : value != 0);
	return ORCHARD_SUCCESS;
}

static enum orchard_status leaf_led_on(void *user, int32_t arg, uint32_t *state)
{
	return leaf_led(arg, 1);
}

static enum orchard_status leaf_led_off(void *user, int32_t arg, uint32_t *state)
{
	return leaf_led(arg, 0);
}

static enum orchard_status leaf_led_toggle(void *user, int32_t arg, uint32_t *state)
{
	return leaf_led(arg, -1);
}

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", leaf_button),
	ORCHARD_LEAF("led_on", leaf_led_on),
	ORCHARD_LEAF("led_off", leaf_led_off),
	ORCHARD_LEAF("led_toggle", leaf_led_toggle),
};

static struct orchard_node pool[64];
static struct orchard_tree tree;

static int load_tree(void)
{
#ifdef CONFIG_EXAMPLE_TREE_CODE
	struct orchard_builder b;

	if (example_tree_build(&b, &tree) != 0) {
		printk("example_tree_build: %s%s%s\n", b.err, b.err_name != NULL ? ": " : "",
		       b.err_name != NULL ? b.err_name : "");
		return -1;
	}
	printk("Tree built in C, %zu/%zu nodes\n", orchard_node_count(&tree), ARRAY_SIZE(pool));
#else
	struct orchard_json_error err;

	if (orchard_load_json(&tree, tree_json, sizeof(tree_json), &err) != 0) {
		printk("tree.json:%u:%u: %s\n", err.line, err.col, err.msg);
		return -1;
	}
	printk("Tree loaded, %zu/%zu nodes\n", orchard_node_count(&tree), ARRAY_SIZE(pool));
#endif
	return 0;
}

int main(void)
{
	ARRAY_FOR_EACH(leds, i) {
		if (!led_ready(&leds[i])) {
			printk("LED %u not ready\n", i);
			return 0;
		}
		led_write(&leds[i], false);
	}
	ARRAY_FOR_EACH(buttons, i) {
		if (!gpio_is_ready_dt(buttons[i]) ||
		    gpio_pin_configure_dt(buttons[i], GPIO_INPUT) != 0) {
			printk("Button %u not available\n", i);
			return 0;
		}
	}

	orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL,
		     orchard_port_now_ms);
	if (load_tree() != 0) {
		return 0;
	}

	while (1) {
		orchard_tick(&tree);
		k_msleep(TICK_MS);
	}
	return 0;
}

/* bt button <n> [0|1|hw]: show or simulate a button */
static int cmd_bt_button(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	unsigned long id = strtoul(argv[1], &end, 0);

	if (*end != '\0' || id >= NUM_BUTTON) {
		shell_error(sh, "Button must be 0..%d", NUM_BUTTON - 1);
		return -EINVAL;
	}

	if (argc > 2) {
		if (strcmp(argv[2], "hw") == 0) {
			atomic_set(&button_override[id], BUTTON_HW);
		} else if (strcmp(argv[2], "0") == 0 || strcmp(argv[2], "1") == 0) {
			atomic_set(&button_override[id], argv[2][0] - '0');
		} else {
			shell_error(sh, "State must be 0, 1 or hw");
			return -EINVAL;
		}
	}

	shell_print(sh, "button%lu: %s (%s)", id, button_pressed(id) ? "pressed" : "released",
		    atomic_get(&button_override[id]) == BUTTON_HW ? "pin" : "simulated");
	return 0;
}

/* bt status: inputs and outputs */
static int cmd_bt_status(const struct shell *sh, size_t argc, char **argv)
{
	char in[NUM_BUTTON + 1] = {0};
	char out[NUM_LED + 1] = {0};

	ARRAY_FOR_EACH(buttons, i) {
		in[i] = button_pressed(i) ? '#' : '.';
	}
	ARRAY_FOR_EACH(leds, i) {
		out[i] = led_state[i] ? '*' : '.';
	}
	shell_print(sh, "buttons %s  leds %s", in, out);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_bt,
	SHELL_CMD_ARG(button, NULL, "Show or simulate a button: button <n> [0|1|hw]",
		      cmd_bt_button, 2, 1),
	SHELL_CMD_ARG(status, NULL, "Show buttons and LEDs", cmd_bt_status, 1, 0),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(bt, &sub_bt, "Behavior tree example", NULL);
