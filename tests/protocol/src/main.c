/*
 * SPDX-License-Identifier: MIT
 *
 * app/basic's tables with stand-in leaves: a tree store in /lfs1/orchard,
 * /lfs1/tree.json as fallback, and the SMP group. run.py drives it.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>
#include <orchard/orchard_demand.h>
#include <orchard/orchard_mgmt.h>
#include <orchard/orchard_port.h>
#include <orchard/orchard_store.h>
#include <orchard/orchard_worker.h>

#include <app_catalog.h>

static enum orchard_status leaf_button(void *user, int32_t arg, uint32_t *state)
{
	ARG_UNUSED(user);
	ARG_UNUSED(arg);
	ARG_UNUSED(state);
	return ORCHARD_FAILURE;
}

static enum orchard_status leaf_ok(void *user, int32_t arg, uint32_t *state)
{
	ARG_UNUSED(user);
	ARG_UNUSED(arg);
	ARG_UNUSED(state);
	return ORCHARD_SUCCESS;
}

static enum orchard_status fade_run(void *user, int32_t arg, struct orchard_worker *w)
{
	int32_t level = 0;

	ARG_UNUSED(user);
	ARG_UNUSED(arg);
	while (orchard_worker_sleep(w, 20)) {
		level = (level + 5) % 100;
		orchard_worker_out_int(w, level);
	}
	return ORCHARD_FAILURE;
}

/* As many fades at once as app/basic */
ORCHARD_WORKERS_DEFINE(fade_workers, 4, 2048, 8);

static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", leaf_button),
	ORCHARD_LEAF("led_on", leaf_ok),
	ORCHARD_LEAF("led_off", leaf_ok),
	ORCHARD_LEAF("led_toggle", leaf_ok),
};

static const struct orchard_thread_def threaded[] = {
	{ORCHARD_LEAF("fade", NULL), fade_run, NULL, fade_workers, ARRAY_SIZE(fade_workers)},
};

static struct orchard_demand sampler;

static struct orchard_bb_entry entries[] = {
	ORCHARD_BB_BOOL("button0", false), ORCHARD_BB_BOOL("button1", false),
	ORCHARD_BB_BOOL("button2", false), ORCHARD_BB_INT("blink_ms", 100),
	ORCHARD_BB_INT("fade_level", 0),   ORCHARD_BB_INT("light", 0),
	ORCHARD_BB_DEMAND("sampler", &sampler),
};

static struct orchard_blackboard bb;
static struct orchard_node pool[ORCHARD_APP_POOL_NODES];
static char buf[ORCHARD_APP_BUFFER_SIZE];
static struct orchard_tree tree;
static K_MUTEX_DEFINE(lock);

static const struct orchard_store_config store = {
	.tree = &tree,
	.lock = &lock,
	.catalog = &orchard_app_catalog,
	.buf = buf,
	.buf_size = sizeof(buf),
	.dir = "/lfs1/orchard",
	.fallback = "/lfs1/tree.json",
};

int main(void)
{
	struct orchard_load_error err;

	orchard_demand_init(&sampler, 200);
	orchard_bb_init(&bb, entries, ARRAY_SIZE(entries));
	orchard_init(&tree, pool, ARRAY_SIZE(pool), leaves, ARRAY_SIZE(leaves), NULL,
		     orchard_port_now_ms);
	orchard_set_blackboard(&tree, &bb);
	if (orchard_init_leaves(&tree, threaded, ARRAY_SIZE(threaded)) != 0) {
		printk("test: threaded leaves failed\n");
	}
	if (orchard_catalog_check(&orchard_app_catalog, &tree, &err) != 0) {
		printk("test: catalog mismatch: %.*s: %s\n", (int)err.name_len,
		       err.name != NULL ? err.name : "", err.msg);
	}
	if (orchard_store_init(&store) != 0) {
		printk("test: store init failed\n");
	}
	orchard_mgmt_attach(&tree, &lock, orchard_store_reload);
	printk("test: ready\n");

	for (;;) {
		k_mutex_lock(&lock, K_FOREVER);
		orchard_store_poll();
		orchard_tick(&tree);
		k_mutex_unlock(&lock);
		k_msleep(ORCHARD_APP_TICK_MS);
	}
	return 0;
}
