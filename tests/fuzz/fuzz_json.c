/*
 * SPDX-License-Identifier: MIT
 *
 * libFuzzer target: loads the input with orchard_load_json() and, when it is a
 * valid tree, ticks it, halts it and prints it, so the tick and report code
 * see every tree shape the loader accepts. Built with -DORCHARD_BUILD_FUZZ=ON
 * and run by scripts/run-tests.sh fuzz.
 */

#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_report.h>

static orchard_time_t now_ms;

static orchard_time_t clock_ms(void)
{
	return now_ms;
}

/* Cycles through RUNNING, SUCCESS and FAILURE, so composites take every branch */
static enum orchard_status leaf(void *user, int32_t arg, uint32_t *state)
{
	(void)user;
	return (enum orchard_status)(((uint32_t)arg + (*state)++) % 3U);
}

/* The names in the example trees, so seeds load and mutations keep them */
static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", leaf), ORCHARD_LEAF("click", leaf), ORCHARD_LEAF("hold", leaf),  ORCHARD_LEAF("led_on", leaf),
	ORCHARD_LEAF("led_off", leaf), ORCHARD_LEAF("led_toggle", leaf), ORCHARD_LEAF("count", leaf), ORCHARD_LEAF("steps", leaf),
};

static struct orchard_node pool[64];

static void print_line(void *ctx, const char *line)
{
	(void)ctx;
	(void)line;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct orchard_tree tree;
	struct orchard_json_error err;

	orchard_init(&tree, pool, sizeof(pool) / sizeof(pool[0]), leaves,
		     sizeof(leaves) / sizeof(leaves[0]), NULL, clock_ms);
	if (orchard_load_json(&tree, (const char *)data, size, &err) != 0) {
		return 0;
	}

	/* Start close to the wrap, so waits cross it */
	now_ms = (orchard_time_t)-50;
	for (int i = 0; i < 32; i++) {
		orchard_tick(&tree);
		now_ms += 7;
	}
	orchard_print(&tree, print_line, NULL);
	orchard_halt(&tree);
	orchard_tick(&tree);
	return 0;
}
