/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Orchard core: tree, nodes, tick and halt.
 *
 * Orchard is a small behavior tree runtime for constrained targets.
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

/**
 * @def ORCHARD_TIME_64BIT
 * @brief 1 if the clock is 64-bit, 0 if it is 32-bit.
 *
 * On Zephyr it follows Kconfig (CONFIG_ORCHARD_TIME_64BIT or
 * CONFIG_ORCHARD_TIME_32BIT, 64-bit by default on 64-bit CPUs). With CMake, the
 * ORCHARD_TIME_64BIT option defines it for the library and everything linking
 * it. Otherwise define it to 0 or 1 in the same way for the library and the
 * application: the two must agree, as it changes orchard_time_t and the size
 * of struct orchard_node.
 */
#ifndef ORCHARD_TIME_64BIT
#if defined(CONFIG_ORCHARD_TIME_64BIT)
#define ORCHARD_TIME_64BIT 1
#else
#define ORCHARD_TIME_64BIT 0
#endif
#endif

/**
 * @brief Milliseconds of the clock passed to orchard_init().
 *
 * 32-bit: wraps around to 0 every 49.7 days (2^32 ms). Wait nodes compute
 * `now - start` in unsigned arithmetic, which gives the right elapsed time
 * across the wrap, as long as the clock wraps at exactly 2^32 and a running
 * wait is ticked at least once every 49.7 days. Comparing two values directly
 * (`now > saved`) is wrong across the wrap, so the values are no use as
 * timestamps.
 * 64-bit: does not wrap; costs 4 more bytes per node on 32-bit CPUs.
 */
#if ORCHARD_TIME_64BIT
typedef uint64_t orchard_time_t;
#else
typedef uint32_t orchard_time_t;
#endif

/** @brief Result of ticking a node. */
enum orchard_status {
	ORCHARD_SUCCESS, /**< The node finished and succeeded */
	ORCHARD_FAILURE, /**< The node finished and failed */
	ORCHARD_RUNNING, /**< The node needs more ticks */
	/** Only reported for nodes that never ran or were halted, leaves must not return it */
	ORCHARD_IDLE,
};

/** @brief Node types, see the tree format page for the JSON names. */
enum orchard_node_type {
	/** Ticks children in order until one fails, resumes the running one */
	ORCHARD_SEQUENCE,
	/** Ticks children in order until one succeeds, resumes the running one */
	ORCHARD_FALLBACK,
	/** Like SEQUENCE, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_SEQUENCE,
	/** Like FALLBACK, but re-checks earlier children on every tick */
	ORCHARD_REACTIVE_FALLBACK,
	/** Swaps SUCCESS and FAILURE of its only child */
	ORCHARD_INVERT,
	/** RUNNING for `ms` milliseconds, then SUCCESS */
	ORCHARD_WAIT,
	/** User callback (action or condition), resolved by name at load time */
	ORCHARD_LEAF,
};

/**
 * @brief Leaf callback.
 *
 * @param user  The `user` pointer given to orchard_init().
 * @param arg   The node's "arg" value from the tree file.
 * @param state Per-node scratch storage, zeroed whenever the node starts
 *              (first tick, after it finished, or after it was halted by a
 *              reactive parent).
 * @return ORCHARD_SUCCESS, ORCHARD_FAILURE or ORCHARD_RUNNING.
 */
typedef enum orchard_status (*orchard_leaf_fn)(void *user, int32_t arg, uint32_t *state);

/** @brief Entry of the table that maps leaf names in the tree file to callbacks. */
struct orchard_leaf_def {
	const char *name;   /**< Name used in the tree file's "name" key */
	orchard_leaf_fn fn; /**< Callback run when the leaf is ticked */
};

/**
 * @name Node flags
 * Bits of orchard_node::flags.
 * @{
 */
#define ORCHARD_FLAG_TICKED 0x01U    /**< ticked during the last orchard_tick() */
#define ORCHARD_FLAG_CONDITION 0x02U /**< leaf written as "condition" (else "action") */
/** @} */

/** @brief One node of a loaded tree, allocated from the tree's pool. */
struct orchard_node {
	struct orchard_node *child; /**< first child */
	struct orchard_node *next;  /**< next sibling */
	struct orchard_node *cur;   /**< composites: child that returned RUNNING */
	const struct orchard_leaf_def *leaf; /**< leaves: resolved callback */
	int32_t arg;    /**< leaf argument, or wait duration in ms */
	uint32_t state; /**< leaf scratch, or wait start time (its low 32 bits) */
#if ORCHARD_TIME_64BIT
	uint32_t state_hi; /**< wait start time, high 32 bits */
#endif
	uint8_t type;   /**< enum orchard_node_type */
	uint8_t status; /**< enum orchard_status of the last tick, ORCHARD_IDLE if none */
	uint8_t flags;  /**< ORCHARD_FLAG_* */
};

/** @brief A behavior tree and the resources it uses. Set up with orchard_init(). */
struct orchard_tree {
	struct orchard_node *pool; /**< node storage owned by the caller */
	size_t pool_size;          /**< number of nodes in `pool` */
	size_t used;               /**< nodes in use by the loaded tree */
	struct orchard_node *root; /**< root node, NULL if no tree is loaded */
	const struct orchard_leaf_def *leaves; /**< named leaf callbacks */
	size_t num_leaves;                     /**< entries in `leaves` */
	void *user; /**< passed to every leaf callback */
	orchard_time_t (*now_ms)(void); /**< monotonic clock used by wait nodes */
	uint32_t ticks; /**< orchard_tick() calls since the tree was loaded */
	uint32_t gen;   /**< incremented whenever the tree is replaced or cleared */
};

/**
 * @brief Prepare a tree for loading.
 *
 * @param tree       Tree to initialize.
 * @param pool       Storage for the tree's nodes.
 * @param pool_size  Number of nodes in `pool`.
 * @param leaves     Table of named callbacks used by action and condition nodes.
 * @param num_leaves Number of entries in `leaves`.
 * @param user       Passed to every leaf callback.
 * @param now_ms     Monotonic clock used by wait nodes, orchard_port_now_ms()
 *                   from orchard_port.h on supported platforms. A 32-bit clock
 *                   may wrap around (see orchard_time_t).
 */
void orchard_init(struct orchard_tree *tree, struct orchard_node *pool, size_t pool_size,
		  const struct orchard_leaf_def *leaves, size_t num_leaves, void *user,
		  orchard_time_t (*now_ms)(void));

/** @brief Drop the current tree, returning all nodes to the pool. */
void orchard_clear(struct orchard_tree *tree);

/**
 * @brief Tick the whole tree once.
 *
 * @return Status of the root node, ORCHARD_FAILURE if no tree is loaded.
 */
enum orchard_status orchard_tick(struct orchard_tree *tree);

/** @brief Stop a running tree: every node starts over on the next tick. */
void orchard_halt(struct orchard_tree *tree);

/** @brief Number of nodes in use. */
static inline size_t orchard_node_count(const struct orchard_tree *tree)
{
	return tree->used;
}

/** @brief Status of the node's last tick, ORCHARD_IDLE if it never ran or was halted. */
static inline enum orchard_status orchard_node_status(const struct orchard_node *node)
{
	return (enum orchard_status)node->status;
}

/** @brief Whether the node was ticked during the last orchard_tick(). */
static inline bool orchard_node_ticked(const struct orchard_node *node)
{
	return (node->flags & ORCHARD_FLAG_TICKED) != 0U;
}

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_H_ */
