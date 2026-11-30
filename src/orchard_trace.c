/*
 * SPDX-License-Identifier: MIT
 *
 * Stable node IDs, the trace ring and per-node statistics. The core calls
 * orchard_observe() after each node's tick and orchard_observe_halt() when a
 * running node is halted; everything else here runs outside the tick.
 */

#include <string.h>

#include <orchard/orchard_trace.h>

#include "node_types.h"

/* ISO C forbids an empty file, as this one is with all three left out */
typedef int orchard_trace_unused;

#if ORCHARD_NODE_IDS
/* FNV-1a, 32-bit: the index as two bytes, little-endian */
uint32_t orchard_path_id(uint32_t parent, uint16_t index)
{
	uint32_t h = parent;

	h = (h ^ (index & 0xFFU)) * 16777619U;
	h = (h ^ (uint32_t)(index >> 8)) * 16777619U;
	return h;
}

/* 0 means "no explicit uid" in the storage */
static uint32_t nonzero(uint32_t id)
{
	return (id == 0U) ? 1U : id;
}

void orchard_set_node_ids(struct orchard_tree *tree, uint32_t *ids, size_t n)
{
	tree->ids = ids;
	tree->ids_size = (ids != NULL) ? n : 0U;
	if (ids != NULL) {
		memset(ids, 0, n * sizeof(ids[0]));
	}
}

static void fill(struct orchard_tree *tree, const struct orchard_node *node, uint32_t id)
{
	size_t idx = (size_t)(node - tree->pool);
	uint16_t i = 0;

	if (idx < tree->ids_size && tree->ids[idx] == 0U) {
		tree->ids[idx] = nonzero(id);
	}
	for (const struct orchard_node *c = node->child; c != NULL; c = c->next, i++) {
		fill(tree, c, orchard_path_id(id, i));
	}
}

void orchard_ids_fill(struct orchard_tree *tree)
{
	if (tree->ids != NULL && tree->root != NULL) {
		fill(tree, tree->root, ORCHARD_ROOT_ID);
	}
}

/* Path ID of `target` under `node` (whose path ID is `id`), 0 if not there */
static uint32_t path_id_of(const struct orchard_node *node, const struct orchard_node *target,
			   uint32_t id)
{
	uint16_t i = 0;

	if (node == target) {
		return nonzero(id);
	}
	for (const struct orchard_node *c = node->child; c != NULL; c = c->next, i++) {
		uint32_t r = path_id_of(c, target, orchard_path_id(id, i));

		if (r != 0U) {
			return r;
		}
	}
	return 0;
}

uint32_t orchard_node_id(const struct orchard_tree *tree, const struct orchard_node *node)
{
	size_t idx;

	if (node == NULL || tree->root == NULL || node < tree->pool) {
		return 0;
	}
	idx = (size_t)(node - tree->pool);
	if (idx >= tree->used) {
		return 0;
	}
	if (idx < tree->ids_size && tree->ids[idx] != 0U) {
		return tree->ids[idx];
	}
	return path_id_of(tree->root, node, ORCHARD_ROOT_ID);
}

const struct orchard_node *orchard_node_by_id(const struct orchard_tree *tree, uint32_t id)
{
	for (size_t i = 0; id != 0U && i < tree->used; i++) {
		if (orchard_node_id(tree, &tree->pool[i]) == id) {
			return &tree->pool[i];
		}
	}
	return NULL;
}
#endif /* ORCHARD_NODE_IDS */

#if ORCHARD_TRACE
void orchard_set_trace(struct orchard_tree *tree, struct orchard_trace_rec *ring, size_t n,
		       enum orchard_trace_mode mode)
{
	tree->trace = (n != 0U) ? ring : NULL;
	tree->trace_size = (tree->trace != NULL) ? n : 0U;
	tree->trace_mode = (tree->trace != NULL) ? (uint8_t)mode : (uint8_t)ORCHARD_TRACE_OFF;
	tree->trace_head = 0;
	tree->trace_count = 0;
	tree->trace_dropped = 0;
}

static void trace_put(struct orchard_tree *tree, const struct orchard_node *node, uint8_t prev,
		      uint8_t status)
{
	struct orchard_trace_rec *r = &tree->trace[tree->trace_head];

	r->tick = tree->ticks;
	r->node = (uint16_t)(node - tree->pool);
	r->status = status;
	r->prev = prev;
	tree->trace_head = (tree->trace_head + 1U == tree->trace_size) ? 0U : tree->trace_head + 1U;
	if (tree->trace_count < tree->trace_size) {
		tree->trace_count++;
	} else {
		tree->trace_dropped++;
	}
}

size_t orchard_trace_read(struct orchard_tree *tree, struct orchard_trace_rec *out, size_t max)
{
	size_t n = 0;

	while (n < max && tree->trace_count > 0U) {
		size_t tail = (tree->trace_head + tree->trace_size - tree->trace_count) %
			      tree->trace_size;

		out[n++] = tree->trace[tail];
		tree->trace_count--;
	}
	return n;
}
#endif /* ORCHARD_TRACE */

#if ORCHARD_STATS
void orchard_set_stats(struct orchard_tree *tree, struct orchard_node_stats *stats, size_t n)
{
	tree->stats = stats;
	tree->stats_size = (stats != NULL) ? n : 0U;
	orchard_stats_reset(tree);
}

void orchard_stats_reset(struct orchard_tree *tree)
{
	if (tree->stats != NULL) {
		memset(tree->stats, 0, tree->stats_size * sizeof(tree->stats[0]));
	}
}

static struct orchard_node_stats *stats_of(const struct orchard_tree *tree,
					   const struct orchard_node *node)
{
	size_t idx = (size_t)(node - tree->pool);

	return (idx < tree->stats_size) ? &tree->stats[idx] : NULL;
}

const struct orchard_node_stats *orchard_stats_of(const struct orchard_tree *tree,
					      const struct orchard_node *node)
{
	if (node == NULL || node < tree->pool) {
		return NULL;
	}
	return stats_of(tree, node);
}
#endif /* ORCHARD_STATS */

#if ORCHARD_TRACE || ORCHARD_STATS
void orchard_observe(struct orchard_tree *tree, const struct orchard_node *node, uint8_t prev,
		     enum orchard_status s)
{
#if ORCHARD_STATS
	struct orchard_node_stats *st = stats_of(tree, node);

	if (st != NULL) {
		st->ticks++;
		if (s == ORCHARD_SUCCESS) {
			st->successes++;
		} else if (s == ORCHARD_FAILURE) {
			st->failures++;
		} else {
			st->running++;
		}
		if (prev == ORCHARD_RUNNING) {
			st->running_ms += (uint32_t)(tree->now - tree->last_now);
		}
	}
#endif
#if ORCHARD_TRACE
	if (tree->trace_mode == ORCHARD_TRACE_ALL ||
	    (tree->trace_mode == ORCHARD_TRACE_CHANGES && prev != (uint8_t)s)) {
		trace_put(tree, node, prev, (uint8_t)s);
	}
#endif
}

void orchard_observe_halt(struct orchard_tree *tree, const struct orchard_node *node)
{
#if ORCHARD_STATS
	struct orchard_node_stats *st = stats_of(tree, node);

	if (st != NULL) {
		st->halts++;
	}
#endif
#if ORCHARD_TRACE
	if (tree->trace_mode != ORCHARD_TRACE_OFF) {
		trace_put(tree, node, node->status, ORCHARD_IDLE);
	}
#endif
}
#endif

#if ORCHARD_TRACE || ORCHARD_STATS || ORCHARD_NODE_IDS
void orchard_observe_reset(struct orchard_tree *tree)
{
#if ORCHARD_NODE_IDS
	if (tree->ids != NULL) {
		memset(tree->ids, 0, tree->ids_size * sizeof(tree->ids[0]));
	}
#endif
#if ORCHARD_TRACE
	tree->trace_head = 0;
	tree->trace_count = 0;
	tree->trace_dropped = 0;
#endif
#if ORCHARD_STATS
	orchard_stats_reset(tree);
	tree->last_now = 0;
#endif
}
#endif
