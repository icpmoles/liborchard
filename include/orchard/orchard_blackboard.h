/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Blackboard: typed values shared by the tree, its leaves and the application.
 *
 * The application declares the entries in a table it owns, with a name, a
 * type and an initial value. Nothing is allocated. Tree files refer to
 * entries as `"{name}"`, and the loader resolves each reference to a slot
 * index, so ticking never looks up a name:
 *
 * - `"arg": "{speed}"`, `"ms": "{period}"`: the node uses the entry's current
 *   value, read on every tick. Leaves see it as their usual `arg`, so any
 *   leaf can take its argument from the blackboard without changes. Two
 *   nodes of the same leaf can use different entries.
 * - `"out": "{result}"` on an action, condition or threaded leaf: the entry
 *   the leaf writes with orchard_bb_out_int() (or orchard_worker_out_int()).
 * - `set` node: `{"type": "set", "key": "{mode}", "value": 2}` writes the
 *   value, or another entry's (`"value": "{other}"`), and succeeds.
 * - `check` node: `{"type": "check", "key": "{temp}", "op": ">", "value": 40}`
 *   succeeds if the comparison holds. Ops: == (default), !=, <, <=, >, >=.
 * - `math` node: `{"type": "math", "op": "*", "a": "{speed}", "b": 0.5,
 *   "out": "{half}"}` computes into an entry (enum orchard_math_op), and
 *   `math_condition`: `{"type": "math_condition", "op": "<", "a": "{n}", "b": 10}`
 *   compares two integers (ORCHARD_MATH).
 *
 * Literal values in tree files are integers or true/false (and numbers with a
 * fraction in math's "a" and "b"). Entries are
 * converted between int, float and bool on access; pointer entries hold
 * handles for the application and cannot be used in tree files.
 *
 * Every access takes the blackboard's lock, so driver threads, threaded leaves
 * and (on Zephyr, which uses a spinlock) interrupt handlers may read and write
 * entries while the tree runs. Each access is atomic on its own; reading two
 * entries is not.
 *
 * @code{.c}
 * static struct orchard_bb_entry bb_entries[] = {
 *	ORCHARD_BB_INT("mode", 0),
 *	ORCHARD_BB_FLOAT("temp", 20.0f),
 *	ORCHARD_BB_BOOL("door_open", false),
 * };
 * static struct orchard_blackboard bb;
 *
 * orchard_bb_init(&bb, bb_entries, ARRAY_SIZE(bb_entries));
 * orchard_set_blackboard(&tree, &bb);     // before loading trees that use it
 *
 * int temp = orchard_bb_find(&bb, "temp");  // resolve once ...
 * orchard_bb_set_float(&bb, temp, 41.5f);   // ... then write by slot
 * @endcode
 */

#ifndef ORCHARD_ORCHARD_BLACKBOARD_H_
#define ORCHARD_ORCHARD_BLACKBOARD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>

#if defined(__ZEPHYR__)
#include <zephyr/kernel.h>
#else
#include <pthread.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most entries a blackboard can have (slots are stored in 8 bits). */
#define ORCHARD_BB_MAX_ENTRIES 254U

/** @brief Whether entries of this type hold a pointer (PTR, DEMAND) rather than a number. */
#define ORCHARD_BB_IS_HANDLE(type) ((type) >= ORCHARD_BB_TYPE_PTR)

/** @brief Type of a blackboard entry. */
enum orchard_bb_type {
	ORCHARD_BB_TYPE_INT,   /**< int32_t */
	ORCHARD_BB_TYPE_FLOAT, /**< float */
	ORCHARD_BB_TYPE_BOOL,  /**< bool */
	ORCHARD_BB_TYPE_PTR,   /**< void *, application handles; not usable in tree files */
	/** struct orchard_demand *, the "resource" of scope and renew nodes */
	ORCHARD_BB_TYPE_DEMAND,
};

/** @brief Value of a blackboard entry, the member given by its type. */
union orchard_bb_value {
	int32_t i;
	float f;
	bool b;
	void *p;
};

/** @brief One entry of the application's blackboard table. */
struct orchard_bb_entry {
	const char *name;             /**< name used as "{name}" in tree files */
	uint8_t type;                 /**< enum orchard_bb_type */
	union orchard_bb_value value; /**< initial value, then the current one */
};

/** @name Table entries (C, designated initializers)
 * @{ */
#define ORCHARD_BB_INT(name, v) {(name), ORCHARD_BB_TYPE_INT, {.i = (v)}}
#define ORCHARD_BB_FLOAT(name, v) {(name), ORCHARD_BB_TYPE_FLOAT, {.f = (v)}}
#define ORCHARD_BB_BOOL(name, v) {(name), ORCHARD_BB_TYPE_BOOL, {.b = (v)}}
#define ORCHARD_BB_PTR(name, v) {(name), ORCHARD_BB_TYPE_PTR, {.p = (v)}}
/** A demand (orchard_demand.h), for "resource": "{name}" */
#define ORCHARD_BB_DEMAND(name, d) {(name), ORCHARD_BB_TYPE_DEMAND, {.p = (d)}}
/** @} */

/** @brief A blackboard. Set up with orchard_bb_init(). */
struct orchard_blackboard {
	struct orchard_bb_entry *entries; /**< the application's table */
	size_t num_entries;               /**< entries in `entries` */
	/** Slot + 1 of the "out" entry of the leaf being ticked, 0 if none */
	uint8_t out;
#if defined(__ZEPHYR__)
	struct k_spinlock lock;
#else
	pthread_mutex_t lock;
#endif
};

/**
 * @brief Set up a blackboard over the application's table.
 *
 * The table holds the current values and must outlive the blackboard.
 *
 * @return 0, or -EINVAL with more than #ORCHARD_BB_MAX_ENTRIES entries.
 */
int orchard_bb_init(struct orchard_blackboard *bb, struct orchard_bb_entry *entries,
		    size_t num_entries);

/**
 * @brief Give the tree a blackboard, used by the trees loaded afterwards.
 *
 * Several trees may share one blackboard, as long as they are ticked from
 * the same thread (orchard_bb_out_int() relies on it).
 */
void orchard_set_blackboard(struct orchard_tree *tree, struct orchard_blackboard *bb);

/** @brief Slot of the entry called `name`, or -ENOENT. */
int orchard_bb_find(const struct orchard_blackboard *bb, const char *name);

/** @brief Name of the entry in `slot`. */
static inline const char *orchard_bb_name(const struct orchard_blackboard *bb, int slot)
{
	return bb->entries[slot].name;
}

/**
 * @name Read and write by slot
 * Values are converted to and from the entry's type; a pointer entry reads
 * as 0 and ignores numeric writes. `slot` must be valid (orchard_bb_find()).
 * @{
 */
int32_t orchard_bb_get_int(struct orchard_blackboard *bb, int slot);
float orchard_bb_get_float(struct orchard_blackboard *bb, int slot);
bool orchard_bb_get_bool(struct orchard_blackboard *bb, int slot);
void *orchard_bb_get_ptr(struct orchard_blackboard *bb, int slot);
void orchard_bb_set_int(struct orchard_blackboard *bb, int slot, int32_t v);
void orchard_bb_set_float(struct orchard_blackboard *bb, int slot, float v);
void orchard_bb_set_bool(struct orchard_blackboard *bb, int slot, bool v);
void orchard_bb_set_ptr(struct orchard_blackboard *bb, int slot, void *v);
/** @} */

/**
 * @name Output of the leaf being ticked
 * Write the entry bound to the node's "out". Only from a plain leaf, while
 * it runs in the ticking thread; threaded leaves use orchard_worker_out_int().
 * @return 0, or -ENOENT if the node has no "out".
 * @{
 */
int orchard_bb_out_int(struct orchard_blackboard *bb, int32_t v);
int orchard_bb_out_float(struct orchard_blackboard *bb, float v);
int orchard_bb_out_bool(struct orchard_blackboard *bb, bool v);
/** @} */

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_BLACKBOARD_H_ */
