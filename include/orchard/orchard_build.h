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
 * node, or if a node was created but not added to the tree.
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
 * @param type ORCHARD_SEQUENCE, ORCHARD_FALLBACK, ORCHARD_REACTIVE_SEQUENCE or
 *             ORCHARD_REACTIVE_FALLBACK.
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

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_BUILD_H_ */
