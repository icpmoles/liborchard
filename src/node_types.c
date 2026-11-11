/*
 * SPDX-License-Identifier: MIT
 */

#include "node_types.h"

#define ONE "decorator needs exactly one child"
#define NONE "this node has no children"

/* "action" and "condition" are the same type; the first one is the name reports use */
const struct orchard_type_desc orchard_type_descs[] = {
	{"sequence", ORCHARD_SEQUENCE, 1, ANY_CHILDREN, 0, 0, "composite node needs children", NULL},
	{"fallback", ORCHARD_FALLBACK, 1, ANY_CHILDREN, 0, 0, "composite node needs children", NULL},
	{"reactive_sequence", ORCHARD_REACTIVE_SEQUENCE, 1, ANY_CHILDREN, 0, 0,
	 "composite node needs children", NULL},
	{"reactive_fallback", ORCHARD_REACTIVE_FALLBACK, 1, ANY_CHILDREN, 0, 0,
	 "composite node needs children", NULL},
	{"parallel", ORCHARD_PARALLEL, 1, PARALLEL_MAX_CHILDREN, KEY_THRESH, 0,
	 "parallel needs 1 to 32 children", NULL},
	{"if_then_else", ORCHARD_IF_THEN_ELSE, 2, 3, 0, 0, "if_then_else needs 2 or 3 children",
	 NULL},
	{"while_do_else", ORCHARD_WHILE_DO_ELSE, 2, 3, 0, 0, "while_do_else needs 2 or 3 children",
	 NULL},
#if ORCHARD_BLACKBOARD
	{"switch", ORCHARD_SWITCH, 2, ANY_CHILDREN, KEY_KEY, KEY_KEY,
	 "switch needs at least 2 children", "switch needs a \"key\""},
#endif
	{"invert", ORCHARD_INVERT, 1, 1, 0, 0, "invert needs exactly one child", NULL},
	{"force_success", ORCHARD_FORCE_SUCCESS, 1, 1, 0, 0, ONE, NULL},
	{"force_failure", ORCHARD_FORCE_FAILURE, 1, 1, 0, 0, ONE, NULL},
	{"repeat", ORCHARD_REPEAT, 1, 1, KEY_VALUE, KEY_VALUE, ONE, "repeat and retry need \"n\""},
	{"retry", ORCHARD_RETRY, 1, 1, KEY_VALUE, KEY_VALUE, ONE, "repeat and retry need \"n\""},
	{"keep_running_until_failure", ORCHARD_KEEP_RUNNING, 1, 1, 0, 0, ONE, NULL},
	{"timeout", ORCHARD_TIMEOUT, 1, 1, KEY_VALUE, KEY_VALUE, ONE, "timeout and delay need \"ms\""},
	{"delay", ORCHARD_DELAY, 1, 1, KEY_VALUE, KEY_VALUE, ONE, "timeout and delay need \"ms\""},
	{"run_once", ORCHARD_RUN_ONCE, 1, 1, 0, 0, ONE, NULL},
#if ORCHARD_DEMAND
	{"scope", ORCHARD_SCOPE, 1, 1, KEY_RESOURCE, KEY_RESOURCE, ONE, "scope needs a \"resource\""},
#endif
	{"wait", ORCHARD_WAIT, 0, 0, KEY_VALUE, 0, NONE, NULL},
	{"action", ORCHARD_LEAF, 0, 0, KEY_NAME | KEY_VALUE | KEY_OUT, KEY_NAME, NONE, "leaf needs a \"name\""},
	{"condition", ORCHARD_LEAF, 0, 0, KEY_NAME | KEY_VALUE | KEY_OUT, KEY_NAME, NONE,
	 "leaf needs a \"name\""},
	{"threaded", ORCHARD_THREADED, 0, 0, KEY_NAME | KEY_VALUE | KEY_OUT, KEY_NAME, NONE,
	 "leaf needs a \"name\""},
#if ORCHARD_BLACKBOARD
	{"set", ORCHARD_SET, 0, 0, KEY_KEY | KEY_VALUE, KEY_KEY | KEY_VALUE, NONE, "set and check need a \"key\" and a \"value\""},
	{"check", ORCHARD_CHECK, 0, 0, KEY_KEY | KEY_VALUE | KEY_OP, KEY_KEY | KEY_VALUE, NONE,
	 "set and check need a \"key\" and a \"value\""},
#endif
#if ORCHARD_DEMAND
	{"renew", ORCHARD_RENEW, 0, 0, KEY_RESOURCE, KEY_RESOURCE, NONE, "renew needs a \"resource\""},
#endif
#if ORCHARD_MATH
	/* math1 is "math" with a one-operand op: the loaders pick the type from the op */
	{"math", ORCHARD_MATH2, 0, 0, KEY_OPERANDS | KEY_OP | KEY_OUT, KEY_OPERANDS | KEY_OUT, NONE,
	 "math needs \"a\" and an \"out\""},
	{"math", ORCHARD_MATH1, 0, 0, KEY_OPERANDS | KEY_OP | KEY_OUT, KEY_OPERANDS | KEY_OUT, NONE,
	 "math needs \"a\" and an \"out\""},
	{"math_condition", ORCHARD_MATH_CONDITION, 0, 0, KEY_OPERANDS | KEY_OP, KEY_OPERANDS, NONE,
	 "math_condition needs \"a\" and \"b\""},
#endif
	{"always_success", ORCHARD_ALWAYS_SUCCESS, 0, 0, 0, 0, NONE, NULL},
	{"always_failure", ORCHARD_ALWAYS_FAILURE, 0, 0, 0, 0, NONE, NULL},
};

const size_t orchard_num_type_descs = sizeof(orchard_type_descs) / sizeof(orchard_type_descs[0]);

const struct orchard_type_desc *orchard_type_desc(uint8_t type)
{
	for (size_t i = 0; i < orchard_num_type_descs; i++) {
		if (orchard_type_descs[i].type == type) {
			return &orchard_type_descs[i];
		}
	}
	return NULL;
}
