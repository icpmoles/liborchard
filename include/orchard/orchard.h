/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Orchard: a small behavior tree runtime for constrained targets.
 *
 * The core (this header, orchard.c, orchard_json.c) is plain C99 with no OS
 * dependency and no dynamic allocation: nodes come from a pool the caller
 * owns. OS services (time, file loading) live in orchard_port.h.
 */

#ifndef ORCHARD_ORCHARD_H_
#define ORCHARD_ORCHARD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum orchard_status {
	ORCHARD_SUCCESS,
	ORCHARD_FAILURE,
	ORCHARD_RUNNING,
	/* Only reported for nodes that never ran or were halted, leaves must not return it */
	ORCHARD_IDLE,
};

enum orchard_node_type {
	/* Ticks children in order until one fails, resumes the running one */
	ORCHARD_SEQUENCE,
	/* Ticks children in order until one succeeds, resumes the running one */
	ORCHARD_FALLBACK,
	/* Like SEQUENCE, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_SEQUENCE,
	/* Like FALLBACK, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_FALLBACK,
	/* Swaps SUCCESS and FAILURE of its only child */
	ORCHARD_INVERT,
	/* RUNNING for `ms` milliseconds, then SUCCESS */
	ORCHARD_WAIT,
	/* User callback (action or condition), resolved by name at load time */
	ORCHARD_LEAF,
};

/*
 * Leaf callback. `arg` is the node's "arg" value from the tree file. `state`
 * is per-node scratch storage, zeroed whenever the node starts (first tick,
 * after it finished, or after it was halted by a reactive parent).
 */
typedef enum orchard_status (*orchard_leaf_fn)(void *user, int32_t arg, uint32_t *state);

struct orchard_leaf_def {
	const char *name;
	orchard_leaf_fn fn;
};

/* orchard_node.flags */
#define ORCHARD_FLAG_TICKED 0x01U    /* ticked during the last orchard_tick() */
#define ORCHARD_FLAG_CONDITION 0x02U /* leaf written as "condition" (else "action") */

struct orchard_node {
	struct orchard_node *child; /* first child */
	struct orchard_node *next;  /* next sibling */
	struct orchard_node *cur;   /* composites: child that returned RUNNING */
	const struct orchard_leaf_def *leaf;
	int32_t arg;    /* leaf argument, or wait duration in ms */
	uint32_t state; /* leaf scratch, or wait start time */
	uint8_t type;   /* enum orchard_node_type */
	uint8_t status; /* enum orchard_status of the last tick, ORCHARD_IDLE if none */
	uint8_t flags;  /* ORCHARD_FLAG_* */
};

struct orchard_tree {
	struct orchard_node *pool;
	size_t pool_size;
	size_t used;
	struct orchard_node *root;
	const struct orchard_leaf_def *leaves;
	size_t num_leaves;
	void *user; /* passed to every leaf callback */
	uint32_t (*now_ms)(void);
	uint32_t ticks; /* orchard_tick() calls since the tree was loaded */
	uint32_t gen;   /* incremented whenever the tree is replaced or cleared */
};

/*
 * Prepare `tree` to use `pool` for its nodes and `leaves` as the table of
 * named callbacks. `now_ms` is the monotonic clock used by wait nodes,
 * orchard_port_now_ms() from orchard_port.h on supported platforms.
 */
void orchard_init(struct orchard_tree *tree, struct orchard_node *pool, size_t pool_size,
		  const struct orchard_leaf_def *leaves, size_t num_leaves, void *user,
		  uint32_t (*now_ms)(void));

/* Drop the current tree, returning all nodes to the pool */
void orchard_clear(struct orchard_tree *tree);

/* Tick the whole tree once. Returns ORCHARD_FAILURE if no tree is loaded. */
enum orchard_status orchard_tick(struct orchard_tree *tree);

/* Stop a running tree: every node starts over on the next tick */
void orchard_halt(struct orchard_tree *tree);

/* Number of nodes in use */
static inline size_t orchard_node_count(const struct orchard_tree *tree)
{
	return tree->used;
}

/* Status of the node's last tick, ORCHARD_IDLE if it never ran or was halted */
static inline enum orchard_status orchard_node_status(const struct orchard_node *node)
{
	return (enum orchard_status)node->status;
}

/* Whether the node was ticked during the last orchard_tick() */
static inline bool orchard_node_ticked(const struct orchard_node *node)
{
	return (node->flags & ORCHARD_FLAG_TICKED) != 0U;
}

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_H_ */
