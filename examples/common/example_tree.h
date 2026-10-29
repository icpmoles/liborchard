/*
 * SPDX-License-Identifier: MIT
 *
 * The example tree (tree.json) built in C, shared by the POSIX and Zephyr
 * examples.
 */

#ifndef EXAMPLE_TREE_H_
#define EXAMPLE_TREE_H_

#include <orchard/orchard_build.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Replace the tree's contents with the example tree. Returns 0, or -1 with
 * b->err (and b->err_name for an unknown leaf) set.
 */
int example_tree_build(struct orchard_builder *b, struct orchard_tree *tree);

#ifdef __cplusplus
}
#endif

#endif /* EXAMPLE_TREE_H_ */
