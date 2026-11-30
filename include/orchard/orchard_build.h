/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Build a tree in C instead of loading it from JSON.
 *
 * Nodes come from the tree's pool, as with the loader. The calls nest like the
 * tree itself:
 *
 * @code{.c}
 * struct orchard_builder b;
 *
 * orchard_build_begin(&b, &tree);
 * struct orchard_node *root = orchard_new_reactive_fallback(&b,
 *	orchard_new_reactive_sequence(&b,
 *		orchard_new_condition(&b, "button", 0),
 *		orchard_new_action(&b, "led_on", 1)),
 *	orchard_new_action(&b, "led_off", 1));
 *
 * if (orchard_build_end(&b, root) != 0) {
 *	printf("%s\n", b.err);
 * }
 * @endcode
 *
 * Errors are sticky: a failing call returns NULL and records the first error
 * in the builder, the calls that get the NULL as a child return NULL too, and
 * orchard_build_end() reports it. Only orchard_build_end() needs checking.
 */

#ifndef ORCHARD_ORCHARD_BUILD_H_
#define ORCHARD_ORCHARD_BUILD_H_

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief State of a tree being built. Set up with orchard_build_begin(). */
struct orchard_builder {
	struct orchard_tree *tree; /**< tree the nodes are added to */
	const char *err;           /**< first error, NULL if none */
	const char *err_name;      /**< leaf name for "unknown leaf name", else NULL */
};

/**
 * @brief Start building: clears the tree and returns all nodes to the pool.
 *
 * @param b    Builder to set up.
 * @param tree Tree set up with orchard_init(). Its leaf table resolves names.
 */
void orchard_build_begin(struct orchard_builder *b, struct orchard_tree *tree);

/**
 * @brief Finish building and make `root` the root of the tree.
 *
 * Fails if an earlier call failed, if `root` is NULL or a child of another
 * node, if a node was created but not added to the tree, or if a leaf's init
 * hook fails ("leaf init failed", `b->err_name` is the leaf). Runs the
 * leaves' init hooks.
 *
 * @return 0 on success. -1 on error: `b->err` says why, and the tree is empty.
 */
int orchard_build_end(struct orchard_builder *b, struct orchard_node *root);

/** @brief Terminates the child list of orchard_new_composite(). */
#define ORCHARD_END ((struct orchard_node *)NULL)

/**
 * @brief Composite node with children, in tick order.
 *
 * Usually called through orchard_new_sequence() and the other macros below,
 * which add the terminating #ORCHARD_END.
 *
 * After `type` come the children: one or more `struct orchard_node *`, then
 * #ORCHARD_END.
 *
 * @param b    Builder.
 * @param type ORCHARD_SEQUENCE, ORCHARD_FALLBACK, ORCHARD_REACTIVE_SEQUENCE,
 *             ORCHARD_REACTIVE_FALLBACK, ORCHARD_PARALLEL (see
 *             orchard_with_thresholds()), ORCHARD_IF_THEN_ELSE,
 *             ORCHARD_WHILE_DO_ELSE or ORCHARD_SWITCH (see orchard_with_key()).
 * @return The node, or NULL on error.
 */
struct orchard_node *orchard_new_composite(struct orchard_builder *b, int type, ...);

/** @brief `sequence` node with the given children. */
#define orchard_new_sequence(b, ...)                                                       \
	orchard_new_composite((b), ORCHARD_SEQUENCE, __VA_ARGS__, ORCHARD_END)
/** @brief `fallback` node with the given children. */
#define orchard_new_fallback(b, ...)                                                       \
	orchard_new_composite((b), ORCHARD_FALLBACK, __VA_ARGS__, ORCHARD_END)
/** @brief `reactive_sequence` node with the given children. */
#define orchard_new_reactive_sequence(b, ...)                                              \
	orchard_new_composite((b), ORCHARD_REACTIVE_SEQUENCE, __VA_ARGS__, ORCHARD_END)
/** @brief `reactive_fallback` node with the given children. */
#define orchard_new_reactive_fallback(b, ...)                                              \
	orchard_new_composite((b), ORCHARD_REACTIVE_FALLBACK, __VA_ARGS__, ORCHARD_END)

/** @brief `parallel` node with the given children, all must succeed by default. */
#define orchard_new_parallel(b, ...)                                                       \
	orchard_new_composite((b), ORCHARD_PARALLEL, __VA_ARGS__, ORCHARD_END)
/** @brief `if_then_else` node: condition, then, optional else. */
#define orchard_new_if_then_else(b, ...)                                                   \
	orchard_new_composite((b), ORCHARD_IF_THEN_ELSE, __VA_ARGS__, ORCHARD_END)
/** @brief `while_do_else` node: condition, do, optional else. */
#define orchard_new_while_do_else(b, ...)                                                  \
	orchard_new_composite((b), ORCHARD_WHILE_DO_ELSE, __VA_ARGS__, ORCHARD_END)
#if ORCHARD_BLACKBOARD
/** @brief `switch` node on the integer entry `key`. */
#define orchard_new_switch(b, key, ...)                                                    \
	orchard_with_key((b), orchard_new_composite((b), ORCHARD_SWITCH, __VA_ARGS__, ORCHARD_END), \
			 (key))
#endif

/**
 * @brief Decorator around `child`.
 *
 * @param type  ORCHARD_INVERT, ORCHARD_FORCE_SUCCESS, ORCHARD_FORCE_FAILURE,
 *              ORCHARD_KEEP_RUNNING, ORCHARD_RUN_ONCE, ORCHARD_REPEAT and
 *              ORCHARD_RETRY ("n" in `value`), ORCHARD_TIMEOUT and
 *              ORCHARD_DELAY ("ms" in `value`).
 * @param value "n" or "ms", else unused. Bind it with orchard_bind().
 * @return The node, or NULL on error.
 */
struct orchard_node *orchard_new_decorator(struct orchard_builder *b, int type, int32_t value,
					   struct orchard_node *child);

#if ORCHARD_BLACKBOARD
/** @brief The blackboard entry a switch node selects with. @return `node`, or NULL. */
struct orchard_node *orchard_with_key(struct orchard_builder *b, struct orchard_node *node,
				      const char *key);
#endif

/**
 * @brief Thresholds of a parallel node: SUCCESS once `success` children
 * succeeded, FAILURE once `failure` failed. Negative counts from the number
 * of children: -1 is "all". @return `node`, or NULL.
 */
struct orchard_node *orchard_with_thresholds(struct orchard_builder *b, struct orchard_node *node,
					     int16_t success, int16_t failure);

#if ORCHARD_DEMAND
/** @brief `scope` node holding the demand entry `resource` while `child` runs. */
struct orchard_node *orchard_new_scope(struct orchard_builder *b, const char *resource,
				       struct orchard_node *child);

/** @brief `renew` node for the demand entry `resource`. */
struct orchard_node *orchard_new_renew(struct orchard_builder *b, const char *resource);
#endif

/** @brief `always_success` or `always_failure` node. */
struct orchard_node *orchard_new_always(struct orchard_builder *b, bool success);

/** @brief `invert` node around `child`. @return The node, or NULL on error. */
struct orchard_node *orchard_new_invert(struct orchard_builder *b, struct orchard_node *child);

/** @brief `wait` node, RUNNING for `ms` (>= 0) milliseconds. @return The node, or NULL. */
struct orchard_node *orchard_new_wait(struct orchard_builder *b, int32_t ms);

/**
 * @brief `action` node calling the leaf registered as `name`.
 *
 * The name is looked up in the tree's leaf table now, not on every tick, and
 * the string is not kept.
 *
 * @return The node, or NULL on error ("unknown leaf name", pool exhausted).
 */
struct orchard_node *orchard_new_action(struct orchard_builder *b, const char *name,
					int32_t arg);

/** @brief `condition` node, like orchard_new_action(). @return The node, or NULL. */
struct orchard_node *orchard_new_condition(struct orchard_builder *b, const char *name,
					   int32_t arg);

/**
 * @brief `threaded` node running the threaded leaf registered as `name`.
 *
 * The name is looked up in the table given to orchard_init_leaves(), which
 * must have been called before.
 *
 * @return The node, or NULL on error ("unknown leaf name", "leaf is not threaded").
 */
struct orchard_node *orchard_new_threaded(struct orchard_builder *b, const char *name,
					  int32_t arg);

/**
 * @brief Set the leaf parameter `param` of a leaf node, like `"param": value`.
 *
 * Needs storage, orchard_set_params(). `value` is raw: for a fixed-point
 * parameter, ORCHARD_Q(). @return `node`, or NULL on error
 * ("leaf has no such parameter", "more leaf parameters than the parameter storage").
 */
struct orchard_node *orchard_with_param(struct orchard_builder *b, struct orchard_node *node,
					const char *param, int32_t value);

#if ORCHARD_PVEC
/**
 * @brief Take the node's arg (wait: ms; repeat: n; set, check: value) from
 * entry `index` of the parameter vector, like `"arg": "$p<index>"`.
 * @return `node`, or NULL on error.
 */
struct orchard_node *orchard_bind_pvec(struct orchard_builder *b, struct orchard_node *node,
				       size_t index);

/**
 * @brief Take the leaf parameter `param` from entry `index` of the parameter
 * vector, like `"param": "$p<index>"`. @return `node`, or NULL on error.
 */
struct orchard_node *orchard_bind_param_pvec(struct orchard_builder *b, struct orchard_node *node,
					     const char *param, size_t index);
#endif

#if ORCHARD_NODE_IDS
/**
 * @brief Give the node a stable ID, like `"uid": 17` (orchard_trace.h).
 * @return `node`, or NULL on error.
 */
struct orchard_node *orchard_with_uid(struct orchard_builder *b, struct orchard_node *node,
				      uint32_t uid);
#endif

#if ORCHARD_BLACKBOARD
/**
 * @name Blackboard (orchard_blackboard.h)
 * Entries are looked up in the tree's blackboard (orchard_set_blackboard())
 * now, by name.
 * @{
 */

/** @brief `set` node: writes `value` to the entry `key`. */
struct orchard_node *orchard_new_set(struct orchard_builder *b, const char *key, int32_t value);

/** @brief `check` node: SUCCESS if `key` `op` `value` holds. */
struct orchard_node *orchard_new_check(struct orchard_builder *b, const char *key,
				       enum orchard_check_op op, int32_t value);

/**
 * @brief Take the node's arg (wait: ms; set, check: value) from the entry
 * `name`, like `"arg": "{name}"`. @return `node`, or NULL on error.
 */
struct orchard_node *orchard_bind(struct orchard_builder *b, struct orchard_node *node,
				  const char *name);

/** @brief Bind a leaf's "out" to the entry `name`. @return `node`, or NULL on error. */
struct orchard_node *orchard_bind_out(struct orchard_builder *b, struct orchard_node *node,
				      const char *name);

/**
 * @brief Take the leaf parameter `param` from the entry `name`, like
 * `"param": "{name}"`. @return `node`, or NULL on error.
 */
struct orchard_node *orchard_bind_param(struct orchard_builder *b, struct orchard_node *node,
					const char *param, const char *name);
/** @} */
#endif

#if ORCHARD_MATH
/**
 * @name Math (enum orchard_math_op)
 * The operands start as int literals; orchard_bind_operand() and
 * orchard_with_float_operand() change them.
 * @{
 */

/**
 * @brief `math` node: writes `a` `op` `bv` to the entry `out`, or op(`a`) for a
 * one-operand op (`bv` is then ignored), like
 * `{"type": "math", "op": "*", "a": 3, "b": 4, "out": "{x}"}`.
 */
struct orchard_node *orchard_new_math(struct orchard_builder *b, enum orchard_math_op op,
				      const char *out, int32_t a, int32_t bv);

/** @brief `math_condition` node: SUCCESS if `a` `op` `bv` holds. */
struct orchard_node *orchard_new_math_condition(struct orchard_builder *b, enum orchard_check_op op,
						int32_t a, int32_t bv);

/**
 * @brief Take operand `which` (0: "a", 1: "b") from the entry `name`, like
 * `"a": "{name}"`. @return `node`, or NULL on error.
 */
struct orchard_node *orchard_bind_operand(struct orchard_builder *b, struct orchard_node *node,
					  int which, const char *name);

/**
 * @brief Operand `which` as a float literal, like `"b": 0.5`: the node computes in
 * float. Not for math_condition, which compares integers. @return `node`, or NULL.
 */
struct orchard_node *orchard_with_float_operand(struct orchard_builder *b,
						struct orchard_node *node, int which, float v);
/** @} */
#endif

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_BUILD_H_ */
