/*
 * SPDX-License-Identifier: MIT
 *
 * One description per node type: its JSON name, how many children it takes
 * and which keys it has. Used by the loaders and by the reports.
 */

#ifndef ORCHARD_NODE_TYPES_H_
#define ORCHARD_NODE_TYPES_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <orchard/orchard.h>

/* Keys of a node besides "type" and "children" */
#define KEY_NAME 0x01U     /* "name": leaves */
#define KEY_VALUE 0x02U    /* "arg" / "ms" / "n" / "value" (all the same field) */
#define KEY_KEY 0x04U      /* "key": blackboard entry */
#define KEY_OUT 0x08U      /* "out": blackboard entry */
#define KEY_OP 0x10U       /* "op" */
#define KEY_RESOURCE 0x20U /* "resource": demand entry */
#define KEY_THRESH 0x40U   /* "success" / "failure" */
#define KEY_OPERANDS 0x80U /* "a" / "b": math, math_condition */

#define ANY_CHILDREN 255U

/* Children of a parallel node, one bit each in its state */
#define PARALLEL_MAX_CHILDREN 32U

struct orchard_type_desc {
	const char *name;
	uint8_t type;         /* enum orchard_node_type */
	uint8_t min_children;
	uint8_t max_children; /* ANY_CHILDREN: no limit */
	uint8_t keys;         /* KEY_*, allowed */
	uint8_t required;     /* KEY_*, must be there */
	const char *children_msg; /* error for a wrong number of children */
	const char *missing_msg;  /* error for a missing required key */
};

extern const struct orchard_type_desc orchard_type_descs[];
extern const size_t orchard_num_type_descs;

/* Description of a node type, NULL if unknown */
const struct orchard_type_desc *orchard_type_desc(uint8_t type);

/* Whether a node of this type runs a leaf callback (action, condition, threaded) */
static inline int orchard_type_is_leaf(uint8_t type)
{
	return type == ORCHARD_LEAF || type == ORCHARD_THREADED;
}

/*
 * Set parameter `i` of the leaf `node` (from tree->pool): a literal, a
 * blackboard slot or a vector index, as `src` (ORCHARD_PARAM_*). Replaces an
 * earlier value. -1 if the leaf has no parameter `i` or the storage is full.
 */
int orchard_param_put(struct orchard_tree *tree, const struct orchard_node *node, size_t i,
		      int32_t value, uint8_t src);

/* A real number in fixed point with `q` fraction bits: rounded, saturated */
int32_t orchard_fixed_from_int(int32_t v, unsigned int q);
int32_t orchard_fixed_from_float(float f, unsigned int q);

/* Whether the node's "arg" / "ms" / "n" / "value" is a parameter vector index */
static inline bool orchard_arg_is_pvec(const struct orchard_node *node)
{
#if ORCHARD_PVEC
	/* The bit is part of the op on math nodes, which have no "arg" */
	return node->type != ORCHARD_MATH2 && node->type != ORCHARD_MATH1 &&
	       node->type != ORCHARD_MATH_CONDITION && (node->flags & ORCHARD_FLAG_ARG_PV) != 0U;
#else
	(void)node;
	return false;
#endif
}

/* Trace, stats and IDs (orchard_trace.c), called by the core */
#if ORCHARD_NODE_IDS
/* Give every node without an explicit "uid" its path ID */
void orchard_ids_fill(struct orchard_tree *tree);
#endif
#if ORCHARD_TRACE || ORCHARD_STATS
/* `node` was ticked: status `prev` before, `s` now */
void orchard_observe(struct orchard_tree *tree, const struct orchard_node *node, uint8_t prev,
		     enum orchard_status s);
/* `node` is halted while RUNNING */
void orchard_observe_halt(struct orchard_tree *tree, const struct orchard_node *node);
#endif
#if ORCHARD_TRACE || ORCHARD_STATS || ORCHARD_NODE_IDS
/* The tree is cleared: empty the ring, zero the counters and the IDs */
void orchard_observe_reset(struct orchard_tree *tree);
#endif

/* The stored value of parameter `i` of `node`, NULL if the tree left it to its default */
const struct orchard_param *orchard_param_get(const struct orchard_tree *tree,
					      const struct orchard_node *node, size_t i);

/* Parameter of `leaf` called `name` (`len` bytes): its index, -1 if none */
static inline int orchard_param_find(const struct orchard_leaf_def *leaf, const char *name,
				     size_t len)
{
	for (size_t i = 0; i < leaf->num_params && i < ORCHARD_PARAMS_MAX; i++) {
		const char *p = leaf->params[i].name;
		size_t k = 0;

		while (k < len && p[k] != '\0' && p[k] == name[k]) {
			k++;
		}
		if (k == len && p[k] == '\0') {
			return (int)i;
		}
	}
	return -1;
}

#if ORCHARD_MATH
/*
 * math and math_condition nodes (orchard_math.c). Operand 0 ("a") is in `arg`,
 * operand 1 ("b") in `ctx`; each is a literal or, with ORCHARD_FLAG_ARG_BB /
 * ORCHARD_FLAG_ARG2_BB, a blackboard slot. A math node computes in float once
 * one of its operands, its out or its op needs it (ORCHARD_FLAG_FLOAT): its
 * literals then hold float bits. The loaders and the builder set them with:
 */

/* Operand `which` (0, 1) of a math or math_condition node, as stored */
int32_t orchard_math_operand(const struct orchard_node *node, int which);

/* The op of a math node, ORCHARD_MATH_* */
unsigned int orchard_math_op(const struct orchard_node *node);

/* Name of a math op ("+", "sin"), NULL if `op` is none */
const char *orchard_math_op_name(unsigned int op);

/* The op called `name` (`len` bytes), -1 if none */
int orchard_math_op_find(const char *name, size_t len);

/* Set the op of a math node: its type (math or math1) and float mode. -1 if no such op. */
int orchard_math_set_op(struct orchard_node *node, unsigned int op);

/* Operand `which`: an int (or bool as 0 / 1) literal */
void orchard_math_set_int(struct orchard_node *node, int which, int32_t v);

/* Operand `which`: a float literal; the node computes in float. -1 on a math_condition. */
int orchard_math_set_float(struct orchard_node *node, int which, float v);

/*
 * Operand `which`: blackboard slot `slot` of type `type`; a float entry makes the node
 * compute in float. -1 for a float entry on a math_condition, which compares integers.
 */
int orchard_math_set_entry(struct orchard_node *node, int which, int slot, uint8_t type);

/* The out entry has type `type`: a float makes the node compute in float */
void orchard_math_out_type(struct orchard_node *node, uint8_t type);

/* Tick a math or math_condition node */
enum orchard_status orchard_math_tick(const struct orchard_tree *tree,
				      const struct orchard_node *node);
#endif

#endif /* ORCHARD_NODE_TYPES_H_ */
