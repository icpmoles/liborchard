/*
 * SPDX-License-Identifier: MIT
 *
 * Ztest suite for what the GoogleTest suite cannot reach: the Zephyr port
 * (kernel clock, file API without a file system) and the runtime ticking on
 * the Zephyr kernel, with the example tree compiled into the image.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <orchard/orchard.h>
#include <orchard/orchard_build.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_report.h>

#include "example_tree.h"

static const char tree_json[] = {
#include "tree.json.inc"
};

static int calls;

static enum orchard_status leaf_ok(void *user, int32_t arg, uint32_t *state)
{
	ARG_UNUSED(user);
	ARG_UNUSED(arg);
	ARG_UNUSED(state);
	calls++;
	return ORCHARD_SUCCESS;
}

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", leaf_ok), ORCHARD_LEAF("led_on", leaf_ok),       ORCHARD_LEAF("led_off", leaf_ok),
	ORCHARD_LEAF("led_toggle", leaf_ok), ORCHARD_LEAF("count", leaf_ok),
};

static struct orchard_node pool[32];
static struct orchard_tree tree;

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	calls = 0;
	orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL,
		     orchard_port_now_ms);
}

static int load(const char *json)
{
	struct orchard_json_error err = {0};
	int rc = orchard_load_json(&tree, json, strlen(json), &err);

	if (rc != 0) {
		TC_PRINT("%u:%u: %s\n", err.line, err.col, err.msg);
	}
	return rc;
}

/* orchard_port: port_zephyr.c */

ZTEST(orchard_port, test_now_ms_follows_kernel_uptime)
{
	orchard_time_t start = orchard_port_now_ms();
	orchard_time_t uptime = (orchard_time_t)k_uptime_get();

	zassert_within(start, uptime, 1, "clock is not the kernel uptime");
	k_msleep(100);
	zassert_within(orchard_port_now_ms() - start, 100, 10, "100 ms sleep not seen");
}

ZTEST(orchard_port, test_clock_width_follows_kconfig)
{
	zassert_equal(sizeof(orchard_time_t), IS_ENABLED(CONFIG_ORCHARD_TIME_64BIT) ? 8 : 4);
	zassert_equal(ORCHARD_TIME_64BIT, IS_ENABLED(CONFIG_ORCHARD_TIME_64BIT));
#ifndef ORCHARD_TEST_TIME_FORCED
	/* Unless the scenario picks a width, the default follows the CPU */
	zassert_equal(IS_ENABLED(CONFIG_ORCHARD_TIME_64BIT), IS_ENABLED(CONFIG_64BIT));
#endif
}

ZTEST(orchard_port, test_read_file_without_file_system)
{
	char buf[16];

	zassert_equal(orchard_port_read_file("/lfs1/tree.json", buf, sizeof(buf)), -ENOTSUP);
}

ZTEST(orchard_port, test_load_json_file_without_file_system)
{
	struct orchard_json_error err = {0};
	char buf[16];

	zassert_ok(load("{\"root\": {\"type\": \"action\", \"name\": \"count\"}}"));
	zassert_equal(orchard_load_json_file(&tree, "/lfs1/tree.json", buf, sizeof(buf), &err),
		      -ENOTSUP);
	zassert_str_equal(err.msg, "cannot read file");
	zassert_is_null(tree.root, "old tree still loaded");
	zassert_equal(orchard_tick(&tree), ORCHARD_FAILURE);
}

ZTEST_SUITE(orchard_port, NULL, NULL, before, NULL, NULL);

/* orchard_kernel: the runtime on the kernel */

ZTEST(orchard_kernel, test_wait_uses_the_kernel_clock)
{
	zassert_ok(load("{\"root\": {\"type\": \"sequence\", \"children\": ["
			"{\"type\": \"wait\", \"ms\": 100}, {\"type\": \"action\", \"name\": \"count\"}]}}"));

	uint32_t start = k_uptime_get_32();
	int ticks = 0;

	while (orchard_tick(&tree) == ORCHARD_RUNNING) {
		zassert_true(++ticks < 50, "wait never finished");
		k_msleep(10);
	}
	zassert_equal(calls, 1);
	zassert_within(k_uptime_get_32() - start, 105, 10, "wait took the wrong time");
}

struct describe_ctx {
	char out[1024];
	size_t len;
};

/* One token per node: depth, type, leaf name and arg */
static void describe_node(void *ctx, const struct orchard_node *node, size_t index,
			  unsigned int depth)
{
	struct describe_ctx *d = ctx;
	const char *leaf = orchard_node_leaf_name(node);

	ARG_UNUSED(index);
	d->len += snprintk(d->out + d->len, sizeof(d->out) - d->len, "%u:%s:%s:%d ", depth,
			   orchard_node_type_name(node), leaf ? leaf : "",
			   orchard_node_has_arg(node) ? (int)node->arg : 0);
	zassert_true(d->len < sizeof(d->out), "description too long");
}

ZTEST(orchard_kernel, test_example_tree_from_image_matches_c)
{
	static struct describe_ctx from_json, from_c;
	struct orchard_json_error err = {0};
	struct orchard_builder b;

	zassert_ok(orchard_load_json(&tree, tree_json, sizeof(tree_json), &err), "%u:%u: %s",
		   err.line, err.col, err.msg);
	zassert_equal(orchard_node_count(&tree), 22);
	orchard_visit(&tree, describe_node, &from_json);

	zassert_ok(example_tree_build(&b, &tree), "%s", b.err);
	orchard_visit(&tree, describe_node, &from_c);
	zassert_str_equal(from_c.out, from_json.out);
}

static void tick_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (int i = 0; i < 5; i++) {
		orchard_tick(&tree);
		k_msleep(1);
	}
}

/* Leaves run in the thread that ticks, as docs/10_api.md says */
ZTEST(orchard_kernel, test_tree_ticks_in_its_own_thread)
{
	static K_THREAD_STACK_DEFINE(stack, 2048);
	static struct k_thread thread;

	zassert_ok(load("{\"root\": {\"type\": \"action\", \"name\": \"count\"}}"));

	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), tick_thread, NULL, NULL,
			NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	zassert_ok(k_thread_join(&thread, K_SECONDS(1)));
	zassert_equal(calls, 5);
	zassert_equal(tree.ticks, 5);
}

ZTEST_SUITE(orchard_kernel, NULL, NULL, before, NULL, NULL);
