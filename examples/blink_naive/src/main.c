/*
 * SPDX-License-Identifier: MIT
 *
 * The smallest Zephyr example: led0 blinks, driven by the tree in tree.json,
 * which is compiled into the image. Two leaves switch the LED, wait nodes do
 * the timing. prj.conf leaves the blackboard and subtrees out of the library.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/printk.h>

#include <orchard/orchard.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_port.h>

#define TICK_MS 10

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(led0)),
	     "Unsupported board: led0 devicetree alias is not defined");

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/* Generated from tree.json by CMakeLists.txt */
static const char tree_json[] = {
#include "tree.json.inc"
};

/* Leaves, referenced by name from tree.json */

static enum orchard_status leaf_led_on(void *user, int32_t arg, uint32_t *state)
{
	return gpio_pin_set_dt(&led, 1) == 0 ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static enum orchard_status leaf_led_off(void *user, int32_t arg, uint32_t *state)
{
	return gpio_pin_set_dt(&led, 0) == 0 ? ORCHARD_SUCCESS : ORCHARD_FAILURE;
}

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("led_on", leaf_led_on),
	ORCHARD_LEAF("led_off", leaf_led_off),
};

/* The tree has 5 nodes */
static struct orchard_node pool[8];
static struct orchard_tree tree;

int main(void)
{
	struct orchard_json_error err;

	if (!gpio_is_ready_dt(&led) || gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) != 0) {
		printk("led0 not available\n");
		return 0;
	}

	orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL,
		     orchard_port_now_ms);
	if (orchard_load_json(&tree, tree_json, sizeof(tree_json), &err) != 0) {
		printk("tree.json:%u:%u: %s\n", err.line, err.col, err.msg);
		return 0;
	}

	while (1) {
		orchard_tick(&tree);
		k_msleep(TICK_MS);
	}
	return 0;
}
