/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief Inspect a loaded tree: walk its nodes, name them, print the last tick.
 *
 * Reading a tree while another thread ticks or reloads it is not safe, take
 * the same lock as the ticking thread.
 */

#ifndef ORCHARD_ORCHARD_REPORT_H_
#define ORCHARD_ORCHARD_REPORT_H_

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Called by orchard_visit() once per node.
 *
 * Parameters:
 * - `ctx`: the `ctx` pointer given to orchard_visit().
 * - `node`: the node being visited.
 * - `index`: counts nodes in visiting order from 0.
 * - `depth`: 0 for the root.
 */
typedef void (*orchard_visit_fn)(void *ctx, const struct orchard_node *node, size_t index,
				 unsigned int depth);

/**
 * @brief Call `fn` for every node, in pre-order (parent before children,
 * children in order).
 */
void orchard_visit(const struct orchard_tree *tree, orchard_visit_fn fn, void *ctx);

/** @brief "SUCCESS", "FAILURE", "RUNNING", "IDLE". */
const char *orchard_status_name(enum orchard_status status);

/**
 * @brief Node type as written in the tree file: "sequence", ..., "wait",
 * "action", "condition" or "threaded".
 */
const char *orchard_node_type_name(const struct orchard_node *node);

/** @brief Leaf name for actions, conditions and threaded leaves, NULL for other nodes. */
const char *orchard_node_leaf_name(const struct orchard_node *node);

/**
 * @brief Name of the blackboard entry the node's arg is bound to ("{name}"),
 * NULL if the arg is a literal.
 */
const char *orchard_node_arg_ref(const struct orchard_tree *tree, const struct orchard_node *node);

/**
 * @brief Name of the entry in the node's "key" (set, check) or "out"
 * (leaves), NULL if none.
 */
const char *orchard_node_slot_ref(const struct orchard_tree *tree, const struct orchard_node *node);

/** @brief "==", "!=", ... of a check node. */
const char *orchard_check_op_name(const struct orchard_node *node);

/** @brief Whether "arg" means something for this node (leaves, "ms" of a wait, "value"). */
bool orchard_node_has_arg(const struct orchard_node *node);

/**
 * @brief The node as orchard_print() shows it, without status and indent:
 * "wait 100ms", "action led_on 1", "check {temp} > 40", "threaded fade 4 -> {level}",
 * "threaded fade 4 max=60 period={fade_ms}" (leaf parameters the tree set).
 *
 * @return Length written, truncated to fit `cap` (always NUL-terminated if cap > 0).
 */
size_t orchard_node_label(const struct orchard_tree *tree, const struct orchard_node *node,
			  char *buf, size_t cap);

/**
 * @brief Receives one line of orchard_print() output, without the trailing newline.
 */
typedef void (*orchard_print_fn)(void *ctx, const char *line);

/**
 * @brief Print the tree, one line per node.
 *
 * @code{.unparsed}
 *   * RUNNING reactive_fallback
 *   * FAILURE   reactive_sequence
 *   * FAILURE     condition button 0
 *     IDLE          sequence
 * @endcode
 *
 * The first column is '*' for nodes ticked during the last tick. The status
 * of the other nodes is from the last time they ran.
 */
void orchard_print(const struct orchard_tree *tree, orchard_print_fn out, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_REPORT_H_ */
