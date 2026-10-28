/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Inspect a loaded tree: walk its nodes, name them, and print the result of
 * the last tick. Reading a tree while another thread ticks or reloads it is
 * not safe, take the same lock as the ticking thread.
 */

#ifndef ORCHARD_ORCHARD_REPORT_H_
#define ORCHARD_ORCHARD_REPORT_H_

#include <orchard/orchard.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Called once per node, in pre-order (parent before children, children in
 * order). `index` counts nodes in that order from 0, `depth` is 0 for the
 * root.
 */
typedef void (*orchard_visit_fn)(void *ctx, const struct orchard_node *node, size_t index,
				 unsigned int depth);

void orchard_visit(const struct orchard_tree *tree, orchard_visit_fn fn, void *ctx);

/* "SUCCESS", "FAILURE", "RUNNING", "IDLE" */
const char *orchard_status_name(enum orchard_status status);

/*
 * Node type as written in the tree file: "sequence", ..., "wait",
 * "action" or "condition".
 */
const char *orchard_node_type_name(const struct orchard_node *node);

/* Leaf name for actions and conditions, NULL for other nodes */
const char *orchard_node_leaf_name(const struct orchard_node *node);

/* Whether "arg" means something for this node (leaves, and "ms" of a wait) */
bool orchard_node_has_arg(const struct orchard_node *node);

/*
 * Print the tree, one line per node, without the trailing newline:
 *
 *   * RUNNING reactive_fallback
 *   * FAILURE   reactive_sequence
 *   * FAILURE     condition button 0
 *     IDLE          sequence
 *
 * The first column is '*' for nodes ticked during the last tick. The status
 * of the other nodes is from the last time they ran.
 */
typedef void (*orchard_print_fn)(void *ctx, const char *line);

void orchard_print(const struct orchard_tree *tree, orchard_print_fn out, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* ORCHARD_ORCHARD_REPORT_H_ */
