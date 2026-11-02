/*
 * SPDX-License-Identifier: MIT
 *
 * One description per node type: its JSON name, how many children it takes
 * and which keys it has. Used by the loaders and by the reports.
 */

#ifndef ORCHARD_NODE_TYPES_H_
#define ORCHARD_NODE_TYPES_H_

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

#endif /* ORCHARD_NODE_TYPES_H_ */
