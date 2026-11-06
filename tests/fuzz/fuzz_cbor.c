/*
 * SPDX-License-Identifier: MIT
 *
 * libFuzzer target: loads the input as a tree body with orchard_load_cbor(),
 * resolving ids through the app/basic catalog of tests/data, and when it
 * loads, ticks and prints it. Seeds: the bodies of the .obt files in
 * tests/data (extract them with a CBOR tool: header item, then body_len bytes).
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <orchard/orchard.h>
#include <orchard/orchard_blackboard.h>
#include <orchard/orchard_cbor.h>
#include <orchard/orchard_report.h>

static orchard_time_t now_ms;

static orchard_time_t clock_ms(void)
{
	return now_ms;
}

static enum orchard_status leaf(void *user, int32_t arg, uint32_t *state)
{
	(void)user;
	return (enum orchard_status)(((uint32_t)arg + (*state)++) % 3U);
}

/* The plain leaves of the app/basic catalog; "fade" (threaded) does not resolve */
static const struct orchard_leaf_def leaves[] = {
	ORCHARD_LEAF("button", leaf),
	ORCHARD_LEAF("led_on", leaf),
	ORCHARD_LEAF("led_off", leaf),
	ORCHARD_LEAF("led_toggle", leaf),
};

static struct orchard_bb_entry entries[] = {
	ORCHARD_BB_BOOL("button0", false), ORCHARD_BB_BOOL("button1", false),
	ORCHARD_BB_BOOL("button2", false), ORCHARD_BB_INT("blink_ms", 100),
	ORCHARD_BB_INT("fade_level", 0),   ORCHARD_BB_INT("light", 0),
};

static struct orchard_node pool[64];
static struct orchard_blackboard bb;
static uint8_t catalog_doc[4096];
static struct orchard_catalog catalog;

static void print_line(void *ctx, const char *line)
{
	(void)ctx;
	(void)line;
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	FILE *f = fopen(ORCHARD_SOURCE_DIR "/tests/data/catalog-basic.cbor", "rb");

	(void)argc;
	(void)argv;
	if (f != NULL) {
		catalog.len = fread(catalog_doc, 1, sizeof(catalog_doc), f);
		catalog.doc = catalog_doc;
		fclose(f);
	}
	orchard_bb_init(&bb, entries, sizeof(entries) / sizeof(entries[0]));
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct orchard_tree tree;
	struct orchard_cbor_opts opts = {.catalog = &catalog};
	struct orchard_load_error err;

	orchard_init(&tree, pool, sizeof(pool) / sizeof(pool[0]), leaves,
		     sizeof(leaves) / sizeof(leaves[0]), NULL, clock_ms);
	orchard_set_blackboard(&tree, &bb);
	if (orchard_load_cbor(&tree, data, size, &opts, &err) != ORCHARD_RC_OK) {
		return 0;
	}
	now_ms = (orchard_time_t)-50;
	for (int i = 0; i < 32; i++) {
		orchard_tick(&tree);
		now_ms += 7;
	}
	orchard_print(&tree, print_line, NULL);
	orchard_clear(&tree);
	return 0;
}
