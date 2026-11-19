/*
 * SPDX-License-Identifier: MIT
 *
 * Blackboard internals shared by the core, the loaders and the workers.
 */

#ifndef ORCHARD_BLACKBOARD_INTERNAL_H_
#define ORCHARD_BLACKBOARD_INTERNAL_H_

#include <orchard/orchard_blackboard.h>

/* Per-OS lock, in port_posix.c / port_zephyr.c / port_wasi.c; the key is for Zephyr's spinlock */
void orchard_port_bb_lock_init(struct orchard_blackboard *bb);
unsigned int orchard_port_bb_lock(struct orchard_blackboard *bb);
void orchard_port_bb_unlock(struct orchard_blackboard *bb, unsigned int key);

/* Typed copy of an entry, with the lock held for the copy only */
struct orchard_bb_typed {
	uint8_t type;
	union orchard_bb_value v;
};
struct orchard_bb_typed orchard_bb_load(struct orchard_blackboard *bb, int slot);
/* Store `val` in `slot`, converted to the entry's type */
void orchard_bb_store(struct orchard_blackboard *bb, int slot, struct orchard_bb_typed val);

/* The int32 a node uses for "arg" / "ms" / "value": literal, or its entry's value */
#if ORCHARD_BLACKBOARD
int32_t orchard_node_arg(const struct orchard_tree *tree, const struct orchard_node *node);
#else
static inline int32_t orchard_node_arg(const struct orchard_tree *tree,
				       const struct orchard_node *node)
{
	(void)tree;
	return node->arg;
}
#endif

/* Slot index of a node's "key" / "out", -1 for none */
static inline int orchard_node_slot(const struct orchard_node *node)
{
	return (int)node->slot - 1;
}

#endif /* ORCHARD_BLACKBOARD_INTERNAL_H_ */
