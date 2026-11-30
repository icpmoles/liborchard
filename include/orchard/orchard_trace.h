/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Stable node IDs, the trace ring and per-node statistics.
 *
 * All three keep their data in storage the application gives the tree, so
 * struct orchard_node keeps its size and a build without them pays nothing
 * (#ORCHARD_TRACE, #ORCHARD_STATS).
 *
 * @code{.c}
 * static uint32_t ids[64];
 * static struct orchard_trace_rec ring[256];
 * static struct orchard_node_stats stats[64];
 *
 * orchard_init(&tree, pool, 64, leaves, n, NULL, orchard_port_now_ms);
 * orchard_set_node_ids(&tree, ids, 64);
 * orchard_set_trace(&tree, ring, 256, ORCHARD_TRACE_CHANGES);
 * orchard_set_stats(&tree, stats, 64);
 * // load, tick...
 * struct orchard_trace_rec r;
 * while (orchard_trace_read(&tree, &r, 1) == 1) {
 *	printf("%u %08x %d\n", r.tick, orchard_node_id(&tree, &tree.pool[r.node]), r.status);
 * }
 * @endcode
 */

#ifndef ORCHARD_ORCHARD_TRACE_H_
#define ORCHARD_ORCHARD_TRACE_H_

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

#if ORCHARD_NODE_IDS
/**
 * @name Stable node IDs
 *
 * A node's ID is the "uid" the tree file gives it (1 to 2^31 - 1, unique in
 * the tree), else derived from its path: FNV-1a (32-bit) of the child
 * indices from the root, each as two bytes, little-endian. The root's is the
 * FNV offset basis, 0x811c9dc5; a hash of 0 becomes 1. The same tree file
 * gives the same IDs on every target and in every tool, and editing one
 * branch leaves the IDs of the nodes before it, and of other branches, as
 * they were.
 * @{
 */

/**
 * @brief Give the tree storage for node IDs, one per pool node. Needed for
 * "uid" in tree files; without it, path IDs are computed when asked for.
 * Call before loading.
 */
void orchard_set_node_ids(struct orchard_tree *tree, uint32_t *ids, size_t n);

/** @brief ID of a node of the loaded tree, 0 if it is not in the tree. */
uint32_t orchard_node_id(const struct orchard_tree *tree, const struct orchard_node *node);

/** @brief The node with ID `id`, NULL if none. */
const struct orchard_node *orchard_node_by_id(const struct orchard_tree *tree, uint32_t id);

/** @brief Path ID of child `index` of the node whose ID is `parent` (see above). */
uint32_t orchard_path_id(uint32_t parent, uint16_t index);

/** @brief Path ID of the root. */
#define ORCHARD_ROOT_ID 0x811c9dc5U
/** @} */
#endif

#if ORCHARD_TRACE
/** @brief What the trace records, orchard_set_trace() */
enum orchard_trace_mode {
	ORCHARD_TRACE_OFF,     /**< nothing */
	ORCHARD_TRACE_CHANGES, /**< a node's status changed, including halts (to IDLE) */
	ORCHARD_TRACE_ALL,     /**< every tick of every node, and halts */
};

/** @brief One trace record: 8 bytes. */
struct orchard_trace_rec {
	uint32_t tick;  /**< orchard_tree::ticks when it happened, 1 for the first tick */
	uint16_t node;  /**< pool index; orchard_node_id() for the stable ID */
	uint8_t status; /**< new enum orchard_status, ORCHARD_IDLE for a halt */
	uint8_t prev;   /**< status before */
};

/**
 * @brief Give the tree a ring of `n` records. When it is full the oldest
 * record is overwritten (orchard_trace_dropped()). Loading or clearing a
 * tree empties it. NULL or #ORCHARD_TRACE_OFF stops tracing.
 */
void orchard_set_trace(struct orchard_tree *tree, struct orchard_trace_rec *ring, size_t n,
		       enum orchard_trace_mode mode);

/** @brief Take up to `max` records, oldest first. @return Records copied. */
size_t orchard_trace_read(struct orchard_tree *tree, struct orchard_trace_rec *out, size_t max);

/** @brief Records waiting to be read. */
static inline size_t orchard_trace_pending(const struct orchard_tree *tree)
{
	return tree->trace_count;
}

/** @brief Records lost because the ring was full, since the tree was loaded. */
static inline uint32_t orchard_trace_dropped(const struct orchard_tree *tree)
{
	return tree->trace_dropped;
}
#endif

#if ORCHARD_STATS
/** @brief Counters of one node, see orchard_set_stats(). */
struct orchard_node_stats {
	uint32_t ticks;      /**< times ticked */
	uint32_t successes;  /**< ticks that returned SUCCESS */
	uint32_t failures;   /**< ticks that returned FAILURE */
	uint32_t running;    /**< ticks that returned RUNNING */
	uint32_t halts;      /**< times halted while RUNNING */
	uint32_t running_ms; /**< time between a tick that left it RUNNING and its next tick */
};

/**
 * @brief Give the tree one counter set per pool node (`stats[i]` for
 * `pool[i]`). Loading or clearing a tree zeroes them; orchard_restart() does not.
 */
void orchard_set_stats(struct orchard_tree *tree, struct orchard_node_stats *stats, size_t n);

/** @brief Counters of `node`, NULL if there is no storage for it. */
const struct orchard_node_stats *orchard_stats_of(const struct orchard_tree *tree,
					      const struct orchard_node *node);

/** @brief Zero all counters. */
void orchard_stats_reset(struct orchard_tree *tree);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_TRACE_H_ */
